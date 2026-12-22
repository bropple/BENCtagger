#include "tg_image.h"

#include "tg_av.h"
#include "tg_file.h"

#include "../../vendor/nanosvg/nanosvg.h"
#include "../../vendor/nanosvg/nanosvgrast.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace tg {

namespace {

/* ------------------------------------------------------------------ *
 * Reading from memory
 * ------------------------------------------------------------------ */

struct MemReader {
    const std::vector<uint8_t> *b;
    int64_t at = 0;
};

int memRead(void *op, uint8_t *buf, int n)
{
    MemReader *r = (MemReader *)op;
    const int64_t left = (int64_t)r->b->size() - r->at;
    if (left <= 0) return AVERROR_EOF;
    if (n > left) n = (int)left;
    memcpy(buf, r->b->data() + r->at, (size_t)n);
    r->at += n;
    return n;
}

int64_t memSeek(void *op, int64_t off, int whence)
{
    MemReader *r = (MemReader *)op;
    const int64_t size = (int64_t)r->b->size();
    if (whence & AVSEEK_SIZE) return size;
    whence &= ~AVSEEK_FORCE;
    if (whence == SEEK_CUR) off += r->at;
    else if (whence == SEEK_END) off += size;
    if (off < 0 || off > size) return AVERROR(EINVAL);
    return r->at = off;
}

struct MemInput {
    MemReader reader;
    AVIOContext *io = nullptr;
    Av<AVFormatContext> fmt;

    ~MemInput()
    {
        fmt.reset();
        if (io) { av_freep(&io->buffer); avio_context_free(&io); }
    }

    int open(const std::vector<uint8_t> &bytes)
    {
        reader.b = &bytes;
        const int cap = 1 << 16;
        uint8_t *buf = (uint8_t *)av_malloc(cap);
        io = avio_alloc_context(buf, cap, 0, &reader, memRead, nullptr, memSeek);
        AVFormatContext *c = avformat_alloc_context();
        c->pb = io;
        c->flags |= AVFMT_FLAG_CUSTOM_IO;
        int rc = avformat_open_input(&c, nullptr, nullptr, nullptr);
        if (rc < 0) return rc;   /* it freed the context */
        fmt.reset(c);
        return avformat_find_stream_info(c, nullptr);
    }
};

/* ------------------------------------------------------------------ *
 * Frames to RGBA
 * ------------------------------------------------------------------ */

bool toRgba(const AVFrame *f, Picture *out, std::string *err)
{
    const AVPixelFormat fmt = (AVPixelFormat)f->format;
    Av<SwsContext> sws(sws_getContext(f->width, f->height, fmt, f->width, f->height,
                                      AV_PIX_FMT_RGBA, SWS_BICUBIC | SWS_FULL_CHR_H_INT |
                                      SWS_ACCURATE_RND, nullptr, nullptr, nullptr));
    if (!sws) { *err = "cannot convert that kind of picture"; return false; }

    /* swscale assumes broadcast range and BT.601 unless told, and a full
     * range photograph read as broadcast range comes out with its contrast
     * turned up. */
    const int *in = sws_getCoefficients(
        f->colorspace == AVCOL_SPC_UNSPECIFIED ? SWS_CS_DEFAULT : (int)f->colorspace);
    const int full = f->color_range == AVCOL_RANGE_JPEG || fmt == AV_PIX_FMT_YUVJ420P ||
                     fmt == AV_PIX_FMT_YUVJ422P || fmt == AV_PIX_FMT_YUVJ444P ||
                     fmt == AV_PIX_FMT_YUVJ440P;
    sws_setColorspaceDetails(sws.get(), in, full, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0,
                             1 << 16, 1 << 16);

    out->w = f->width;
    out->h = f->height;
    out->rgba.resize((size_t)out->w * out->h * 4);
    uint8_t *dst[4] = {out->rgba.data(), nullptr, nullptr, nullptr};
    int stride[4] = {out->w * 4, 0, 0, 0};
    if (sws_scale(sws.get(), f->data, f->linesize, 0, f->height, dst, stride) <= 0) {
        *err = "cannot convert that picture";
        return false;
    }
    return true;
}

bool decodePacket(const AVCodecParameters *par, const AVPacket *pkt, AVFrame *frame,
                  std::string *err)
{
    const AVCodec *dec = avcodec_find_decoder(par->codec_id);
    if (!dec) {
        *err = std::string("this build cannot decode ") + avcodec_get_name(par->codec_id);
        return false;
    }
    Av<AVCodecContext> c(avcodec_alloc_context3(dec));
    avcodec_parameters_to_context(c.get(), par);
    c->thread_count = 1;
    int rc = avcodec_open2(c.get(), dec, nullptr);
    if (rc >= 0) rc = avcodec_send_packet(c.get(), pkt);
    if (rc >= 0) {
        rc = avcodec_receive_frame(c.get(), frame);
        if (rc == AVERROR(EAGAIN)) {
            avcodec_send_packet(c.get(), nullptr);
            rc = avcodec_receive_frame(c.get(), frame);
        }
    }
    if (rc < 0) { *err = "cannot decode the picture: " + avError(rc); return false; }
    return true;
}

/* ------------------------------------------------------------------ *
 * Which way up
 * ------------------------------------------------------------------ */

const int32_t *displayMatrix(const AVPacketSideData *sd, int n)
{
    for (int i = 0; i < n; i++)
        if (sd[i].type == AV_PKT_DATA_DISPLAYMATRIX && sd[i].size >= 9 * sizeof(int32_t))
            return (const int32_t *)sd[i].data;
    return nullptr;
}

/* The matrix is applied as it is written rather than turned into an angle
 * first, so the mirrored orientations come out right as well. A picture is
 * only ever turned in quarters, so the signs are all that matter. */
void applyMatrix(Picture *p, const int32_t *m)
{
    auto sgn = [](int32_t v) { return v > (1 << 14) ? 1 : v < -(1 << 14) ? -1 : 0; };
    const int a = sgn(m[0]), b = sgn(m[1]), c = sgn(m[3]), d = sgn(m[4]);
    const bool straight = a && d && !b && !c, swapped = b && c && !a && !d;
    if (!straight && !swapped) return;
    if (straight && a > 0 && d > 0) return;

    const int W = straight ? p->w : p->h, H = straight ? p->h : p->w;
    std::vector<uint8_t> out((size_t)W * H * 4);
    for (int y = 0; y < p->h; y++)
        for (int x = 0; x < p->w; x++) {
            int X = a * x + c * y, Y = b * x + d * y;
            if (a + c < 0) X += W - 1;
            if (b + d < 0) Y += H - 1;
            memcpy(&out[((size_t)Y * W + X) * 4], &p->rgba[((size_t)y * p->w + x) * 4], 4);
        }
    p->w = W;
    p->h = H;
    p->rgba.swap(out);
    p->turned = true;
}

/* ------------------------------------------------------------------ *
 * Decoding
 * ------------------------------------------------------------------ */

bool looksLikeSvg(const std::vector<uint8_t> &b)
{
    size_t i = 0;
    if (b.size() > 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) i = 3;
    while (i < b.size() && (b[i] == ' ' || b[i] == '\n' || b[i] == '\r' || b[i] == '\t')) i++;
    if (i >= b.size() || b[i] != '<') return false;
    const std::string head((const char *)b.data(), std::min<size_t>(b.size(), 4096));
    return head.find("<svg") != std::string::npos;
}

bool decodeSvg(const std::vector<uint8_t> &bytes, Picture *out, std::string *err)
{
    std::string text((const char *)bytes.data(), bytes.size());   /* it is parsed in place */
    NSVGimage *img = nsvgParse(&text[0], "px", 96.0f);
    if (!img || img->width < 1 || img->height < 1 || !img->shapes) {
        if (img) nsvgDelete(img);
        *err = "cannot read that SVG";
        return false;
    }
    /* A drawing has no pixels of its own, so it gets a cover's worth. */
    const float scale = 1500.0f / std::max(img->width, img->height);
    out->w = std::max(1, (int)std::lround(img->width * scale));
    out->h = std::max(1, (int)std::lround(img->height * scale));
    out->rgba.assign((size_t)out->w * out->h * 4, 0);
    NSVGrasterizer *r = nsvgCreateRasterizer();
    nsvgRasterize(r, img, 0, 0, scale, out->rgba.data(), out->w, out->h, out->w * 4);
    nsvgDeleteRasterizer(r);
    nsvgDelete(img);
    return true;
}

#if LIBAVFORMAT_VERSION_INT >= AV_VERSION_INT(61, 1, 100)
#define TG_HAVE_TILES 1

/* libavformat 63 moved a group's streams and its side data. The macro exists
 * from the version that added the new places, whatever its value. */
#ifdef FF_API_STREAM_GROUP_ENTRIES
unsigned groupCount(const AVStreamGroup *g) { return g->nb_entries; }
const AVStream *groupStream(const AVStreamGroup *g, unsigned i) { return g->entries[i]->stream; }
const int32_t *groupMatrix(const AVStreamGroup *g)
{
    return displayMatrix(g->coded_side_data, g->nb_coded_side_data);
}
#else
unsigned groupCount(const AVStreamGroup *g) { return g->nb_streams; }
const AVStream *groupStream(const AVStreamGroup *g, unsigned i) { return g->streams[i]; }
const int32_t *groupMatrix(const AVStreamGroup *g)
{
#if LIBAVFORMAT_VERSION_INT >= AV_VERSION_INT(61, 9, 100)
    return displayMatrix(g->params.tile_grid->coded_side_data,
                         g->params.tile_grid->nb_coded_side_data);
#else
    (void)g;
    return nullptr;
#endif
}
#endif

/* A HEIC from a phone is not one picture. It is forty-odd small ones and a
 * plan for laying them side by side, and taking "the best stream" gets you a
 * 512 pixel square of the top left corner. */
bool decodeTiles(AVFormatContext *fmt, const AVStreamGroup *g, Picture *out, std::string *err)
{
    const AVStreamGroupTileGrid *t = g->params.tile_grid;
    if (t->coded_width < 1 || t->coded_height < 1 ||
        (int64_t)t->coded_width * t->coded_height > 400000000) {
        *err = "that picture's size makes no sense";
        return false;
    }

    std::map<int, Av<AVPacket>> packets;
    for (Av<AVPacket> p(av_packet_alloc()); av_read_frame(fmt, p.get()) >= 0;
         p.reset(av_packet_alloc())) {
        const int idx = p->stream_index;
        if (!packets.count(idx)) packets[idx] = std::move(p);
    }

    Picture canvas;
    canvas.w = t->coded_width;
    canvas.h = t->coded_height;
    canvas.rgba.assign((size_t)canvas.w * canvas.h * 4, 0);
    for (size_t i = 3; i < canvas.rgba.size(); i += 4) canvas.rgba[i] = 255;

    for (unsigned i = 0; i < t->nb_tiles; i++) {
        if (t->offsets[i].idx >= groupCount(g)) continue;
        const AVStream *st = groupStream(g, t->offsets[i].idx);
        const auto pk = packets.find(st->index);
        if (pk == packets.end()) { *err = "part of that picture is missing"; return false; }
        Av<AVFrame> f(av_frame_alloc());
        Picture tile;
        if (!decodePacket(st->codecpar, pk->second.get(), f.get(), err) ||
            !toRgba(f.get(), &tile, err))
            return false;
        const int ox = t->offsets[i].horizontal, oy = t->offsets[i].vertical;
        if (ox < 0 || oy < 0 || ox >= canvas.w) continue;
        const int w = std::min(tile.w, canvas.w - ox);
        for (int y = 0; y < tile.h && oy + y < canvas.h; y++)
            memcpy(&canvas.rgba[((size_t)(oy + y) * canvas.w + ox) * 4],
                   &tile.rgba[(size_t)y * tile.w * 4], (size_t)w * 4);
    }

    /* The tiles overhang; the picture is the part inside this rectangle. */
    const int cx = std::max(0, t->horizontal_offset), cy = std::max(0, t->vertical_offset);
    out->w = std::min(t->width, canvas.w - cx);
    out->h = std::min(t->height, canvas.h - cy);
    if (out->w < 1 || out->h < 1) { *err = "that picture's size makes no sense"; return false; }
    out->rgba.resize((size_t)out->w * out->h * 4);
    for (int y = 0; y < out->h; y++)
        memcpy(&out->rgba[(size_t)y * out->w * 4],
               &canvas.rgba[((size_t)(cy + y) * canvas.w + cx) * 4], (size_t)out->w * 4);

    if (const int32_t *m = groupMatrix(g)) applyMatrix(out, m);
    return true;
}
#endif

void noteAlpha(Picture *p)
{
    p->alpha = false;
    for (size_t i = 3; i < p->rgba.size(); i += 4)
        if (p->rgba[i] != 255) { p->alpha = true; return; }
}

/* ------------------------------------------------------------------ *
 * Encoding
 * ------------------------------------------------------------------ */

bool encode(const Picture &p, int w, int h, bool png, std::vector<uint8_t> *out,
            std::string *err)
{
    const AVCodec *enc = avcodec_find_encoder(png ? AV_CODEC_ID_PNG : AV_CODEC_ID_MJPEG);
    if (!enc) { *err = "this build cannot write pictures"; return false; }
    const AVPixelFormat fmt = !png ? AV_PIX_FMT_YUV420P
                            : p.alpha ? AV_PIX_FMT_RGBA : AV_PIX_FMT_RGB24;

    Av<AVFrame> f(av_frame_alloc());
    f->width = w;
    f->height = h;
    f->format = fmt;
    if (!png) { f->color_range = AVCOL_RANGE_JPEG; f->colorspace = AVCOL_SPC_BT470BG; }
    if (av_frame_get_buffer(f.get(), 0) < 0) { *err = "out of memory"; return false; }

    Av<SwsContext> sws(sws_getContext(p.w, p.h, AV_PIX_FMT_RGBA, w, h, fmt,
                                      SWS_LANCZOS | SWS_FULL_CHR_H_INT | SWS_ACCURATE_RND,
                                      nullptr, nullptr, nullptr));
    if (!sws) { *err = "cannot convert that picture"; return false; }
    if (!png)
        sws_setColorspaceDetails(sws.get(), sws_getCoefficients(SWS_CS_DEFAULT), 1,
                                 sws_getCoefficients(SWS_CS_ITU601), 1, 0, 1 << 16, 1 << 16);
    const uint8_t *src[4] = {p.rgba.data(), nullptr, nullptr, nullptr};
    const int stride[4] = {p.w * 4, 0, 0, 0};
    sws_scale(sws.get(), src, stride, 0, p.h, f->data, f->linesize);

    Av<AVCodecContext> c(avcodec_alloc_context3(enc));
    c->width = w;
    c->height = h;
    c->pix_fmt = fmt;
    c->time_base = AVRational{1, 1};
    c->thread_count = 1;
    if (!png) {
        c->color_range = AVCOL_RANGE_JPEG;
        c->colorspace = AVCOL_SPC_BT470BG;
        c->strict_std_compliance = FF_COMPLIANCE_UNOFFICIAL;
        c->flags |= AV_CODEC_FLAG_QSCALE;
        c->global_quality = FF_QP2LAMBDA * 2;
        f->quality = c->global_quality;
    }
    int rc = avcodec_open2(c.get(), enc, nullptr);
    if (rc >= 0) rc = avcodec_send_frame(c.get(), f.get());
    if (rc >= 0) rc = avcodec_send_frame(c.get(), nullptr);
    Av<AVPacket> pkt(av_packet_alloc());
    if (rc >= 0) rc = avcodec_receive_packet(c.get(), pkt.get());
    if (rc < 0) { *err = "cannot write the picture: " + avError(rc); return false; }
    out->assign(pkt->data, pkt->data + pkt->size);
    return true;
}

std::string kind(const std::vector<uint8_t> &b)
{
    if (looksLikeSvg(b)) return "SVG";
    const std::string m = sniffMime(b);
    if (m == "image/jpeg") return "JPEG";
    if (m == "image/png") return "PNG";
    if (m == "image/gif") return "GIF";
    if (m == "image/webp") return "WebP";
    if (m == "image/bmp") return "BMP";
    if (b.size() > 12 && !memcmp(b.data() + 4, "ftyp", 4))
        return !memcmp(b.data() + 8, "avif", 4) ? "AVIF" : "HEIC";
    return "picture";
}

} /* namespace */

std::string sniffMime(const std::vector<uint8_t> &b)
{
    auto is = [&](size_t at, const char *s, size_t n) {
        return b.size() >= at + n && !memcmp(b.data() + at, s, n);
    };
    if (is(0, "\xFF\xD8\xFF", 3)) return "image/jpeg";
    if (is(0, "\x89PNG\r\n\x1a\n", 8)) return "image/png";
    if (is(0, "GIF8", 4)) return "image/gif";
    if (is(0, "RIFF", 4) && is(8, "WEBP", 4)) return "image/webp";
    if (is(0, "BM", 2)) return "image/bmp";
    return "";
}

bool decodePicture(const std::vector<uint8_t> &bytes, Picture *out, std::string *err)
{
    *out = Picture();
    if (looksLikeSvg(bytes)) {
        if (!decodeSvg(bytes, out, err)) return false;
        noteAlpha(out);
        return true;
    }

    MemInput in;
    if (bytes.empty() || in.open(bytes) < 0) { *err = "that is not a picture"; return false; }
    AVFormatContext *fmt = in.fmt.get();

#ifdef TG_HAVE_TILES
    const AVStreamGroup *grid = nullptr;
    for (unsigned i = 0; i < fmt->nb_stream_groups; i++) {
        const AVStreamGroup *g = fmt->stream_groups[i];
        if (g->type != AV_STREAM_GROUP_PARAMS_TILE_GRID) continue;
        if (!grid || (int64_t)g->params.tile_grid->width * g->params.tile_grid->height >
                         (int64_t)grid->params.tile_grid->width * grid->params.tile_grid->height)
            grid = g;
    }
    if (grid) {
        if (!decodeTiles(fmt, grid, out, err)) return false;
        noteAlpha(out);
        return true;
    }
#endif

    const int vs = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (vs < 0) { *err = "there is no picture in that"; return false; }
    const AVStream *st = fmt->streams[vs];

    /* Fed packet after packet until a frame comes out: an animation gives its
     * first one, and a decoder that wants a second packet gets it. */
    const AVCodec *dec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!dec) {
        *err = std::string("this build cannot decode ") + avcodec_get_name(st->codecpar->codec_id);
        return false;
    }
    Av<AVCodecContext> c(avcodec_alloc_context3(dec));
    avcodec_parameters_to_context(c.get(), st->codecpar);
    c->thread_count = 1;
    int rc = avcodec_open2(c.get(), dec, nullptr);
    if (rc < 0) { *err = "cannot decode that picture: " + avError(rc); return false; }

    Av<AVFrame> f(av_frame_alloc());
    Av<AVPacket> p(av_packet_alloc());
    bool got = false, ended = false;
    int last = 0;
    while (!got && !ended) {
        rc = av_read_frame(fmt, p.get());
        ended = rc < 0;
        if (!ended && p->stream_index != vs) { av_packet_unref(p.get()); continue; }
        rc = avcodec_send_packet(c.get(), ended ? nullptr : p.get());
        if (rc < 0) last = rc;
        av_packet_unref(p.get());
        rc = avcodec_receive_frame(c.get(), f.get());
        got = rc >= 0;
        if (!got && rc != AVERROR(EAGAIN) && rc != AVERROR_EOF) last = rc;
    }
    if (!got) {
        *err = "cannot decode that picture" + (last ? ": " + avError(last) : std::string());
        return false;
    }
    if (!toRgba(f.get(), out, err)) return false;

    const AVFrameSideData *sd = av_frame_get_side_data(f.get(), AV_FRAME_DATA_DISPLAYMATRIX);
    if (sd && sd->size >= 9 * sizeof(int32_t)) {
        applyMatrix(out, (const int32_t *)sd->data);
    } else if (const int32_t *m = displayMatrix(st->codecpar->coded_side_data,
                                                st->codecpar->nb_coded_side_data)) {
        applyMatrix(out, m);
    }
    noteAlpha(out);
    return true;
}

static CoverPtr coverFrom(const Picture &p, const std::vector<uint8_t> &bytes, std::string *err)
{
    auto c = std::make_shared<Cover>();
    const std::string mime = sniffMime(bytes);
    const int side = std::max(p.w, p.h);
    const bool native = mime == "image/jpeg" || mime == "image/png";

    /* A picture that says "turn me" is converted even though it is a JPEG,
     * because players show the pixels and not the instruction. */
    if (native && side <= COVER_MAX_SIDE && !p.turned && bytes.size() < (12u << 20)) {
        c->bytes = bytes;
        c->mime = mime;
        c->w = p.w;
        c->h = p.h;
        return c;
    }

    int w = p.w, h = p.h;
    if (side > COVER_MAX_SIDE) {
        w = std::max(1, (int)std::lround((double)p.w * COVER_MAX_SIDE / side));
        h = std::max(1, (int)std::lround((double)p.h * COVER_MAX_SIDE / side));
    }
    const bool png = p.alpha;
    if (!encode(p, w, h, png, &c->bytes, err)) return nullptr;
    c->mime = png ? "image/png" : "image/jpeg";
    c->w = w;
    c->h = h;

    const std::string from = kind(bytes), to = png ? "PNG" : "JPEG";
    if (from != to) c->note = from + " converted to " + to;
    if (w != p.w)
        c->note += (c->note.empty() ? "" : ", ") + std::string("scaled to ") +
                   std::to_string(w) + "x" + std::to_string(h);
    if (p.turned) c->note += std::string(c->note.empty() ? "" : ", ") + "turned upright";
    return c;
}

CoverPtr makeCover(const std::vector<uint8_t> &bytes, std::string *err)
{
    Picture p;
    return decodePicture(bytes, &p, err) ? coverFrom(p, bytes, err) : nullptr;
}

/* Targa has no signature, so its name is the only thing that says what it is
 * and it cannot be recognised from the bytes the way everything else is. */
static bool decodeTarga(const std::vector<uint8_t> &bytes, Picture *out, std::string *err)
{
    Av<AVPacket> pkt(av_packet_alloc());
    if (bytes.empty() || av_new_packet(pkt.get(), (int)bytes.size()) < 0) return false;
    memcpy(pkt->data, bytes.data(), bytes.size());
    AVCodecParameters *par = avcodec_parameters_alloc();
    par->codec_type = AVMEDIA_TYPE_VIDEO;
    par->codec_id = AV_CODEC_ID_TARGA;
    Av<AVFrame> f(av_frame_alloc());
    const bool ok = decodePacket(par, pkt.get(), f.get(), err) && toRgba(f.get(), out, err);
    avcodec_parameters_free(&par);
    if (ok) noteAlpha(out);
    return ok;
}

CoverPtr makeCoverFromFile(const std::string &file, std::string *err)
{
    std::vector<uint8_t> b;
    if (!readFile(file, &b, err)) return nullptr;
    CoverPtr c;
    Picture tga;
    if (fileExt(file) == "tga") c = decodeTarga(b, &tga, err) ? coverFrom(tga, b, err) : nullptr;
    else c = makeCover(b, err);
    if (!c) *err = fileName(file) + ": " + *err;
    return c;
}

CoverPtr cropCover(const CoverPtr &from, Square s, std::string *err)
{
    if (!from) { *err = "there is no picture"; return nullptr; }
    const CoverPtr whole = from->whole ? from->whole : from;
    Picture p;
    if (!decodePicture(whole->bytes, &p, err)) return nullptr;
    s.side = std::max(1, std::min(s.side, std::min(p.w, p.h)));
    s.x = std::max(0, std::min(s.x, p.w - s.side));
    s.y = std::max(0, std::min(s.y, p.h - s.side));
    if (s.side == p.w && s.side == p.h) return whole;

    Picture q;
    q.w = q.h = s.side;
    q.rgba.resize((size_t)s.side * s.side * 4);
    for (int y = 0; y < s.side; y++)
        memcpy(&q.rgba[(size_t)y * s.side * 4], &p.rgba[((size_t)(s.y + y) * p.w + s.x) * 4], (size_t)s.side * 4);
    noteAlpha(&q);

    /* A PNG stays one: it is usually a drawing, and JPEG is unkind to those. */
    const bool png = q.alpha || whole->mime == "image/png";
    const int side = std::min(s.side, (int)COVER_MAX_SIDE);
    auto c = std::make_shared<Cover>();
    if (!encode(q, side, side, png, &c->bytes, err)) return nullptr;
    c->mime = png ? "image/png" : "image/jpeg";
    c->w = c->h = side;
    c->whole = whole;
    c->crop = s;
    return c;
}

CoverPtr existingCover(std::vector<uint8_t> bytes, const std::string &mime)
{
    if (bytes.empty()) return nullptr;
    auto c = std::make_shared<Cover>();
    c->mime = sniffMime(bytes);
    if (c->mime.empty()) c->mime = mime;
    Picture p;
    std::string ignored;
    if (decodePicture(bytes, &p, &ignored)) { c->w = p.w; c->h = p.h; }
    c->bytes = std::move(bytes);
    return c;
}

} /* namespace tg */
