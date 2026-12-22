#include "tg_convert.h"

#include "tg_av.h"
#include "tg_file.h"

#include <algorithm>
#include <cstring>

namespace tg {

namespace {

const FormatInfo FORMATS[FMT_COUNT] = {
    {"MP3", "mp3", false, "mp3", "plays on everything ever made"},
    {"M4A", "m4a", false, "aac", "AAC: phones, Apple things, cars"},
    {"OGG", "ogg", false, "vorbis", "Vorbis: games, and players that like it"},
    {"OPUS", "opus", false, "opus", "the most sound for the fewest bytes"},
    {"FLAC", "flac", true, "flac", "nothing lost, about half the size of WAV"},
    {"WAV", "wav", true, "pcm", "nothing lost, nothing saved, opens anywhere"},
};

const char *ENCODER[FMT_COUNT] = {"libmp3lame", "aac", "libvorbis", "libopus", "flac", "pcm_s16le"};
const char *MUXER[FMT_COUNT] = {"mp3", "ipod", "ogg", "opus", "flac", "wav"};

/* kbps for stereo. LAME and Vorbis are told a quality instead and land near
 * these numbers. */
const int KBPS[FMT_COUNT][Q_COUNT] = {{130, 190, 245}, {128, 192, 256}, {128, 192, 256},
                                      {96, 128, 192}, {0, 0, 0}, {0, 0, 0}};
const int LAME_V[Q_COUNT] = {5, 2, 0};
const int VORBIS_Q[Q_COUNT] = {4, 6, 8};

template <class T>
std::vector<T> supported(const AVCodec *enc, AVCodecConfig what)
{
    std::vector<T> v;
    const void *list = nullptr;
    int n = 0;
    if (avcodec_get_supported_config(nullptr, enc, what, 0, &list, &n) >= 0 && list)
        v.assign((const T *)list, (const T *)list + n);
    return v;
}

/* The nearest rate the encoder takes, preferring one that loses nothing. */
int pickRate(const AVCodec *enc, int want)
{
    /* DSD arrives at 352.8 kHz and up, nearly all of it noise by design. */
    if (want > 192000) want = want % 44100 == 0 ? 88200 : 96000;
    std::vector<int> r = supported<int>(enc, AV_CODEC_CONFIG_SAMPLE_RATE);
    if (r.empty()) return want;
    std::sort(r.begin(), r.end());
    for (int x : r)
        if (x >= want) return x;
    return r.back();
}

struct Out {
    AVFormatContext *fmt = nullptr;
    ~Out()
    {
        if (!fmt) return;
        if (fmt->pb) avio_closep(&fmt->pb);
        avformat_free_context(fmt);
    }
};

struct Job {
    AVFormatContext *in = nullptr;
    int as = -1;
    double total = 0;
    Progress *prog = nullptr;
    std::string *err = nullptr;

    bool fail(const std::string &what, int rc)
    {
        *err = what + (rc < 0 ? ": " + avError(rc) : "");
        return false;
    }

    /* True to carry on. */
    bool tick(const AVPacket *p)
    {
        if (!prog) return true;
        const AVStream *s = in->streams[as];
        if (total > 0 && p->pts != AV_NOPTS_VALUE) {
            const int64_t t0 = s->start_time == AV_NOPTS_VALUE ? 0 : s->start_time;
            const double f = (p->pts - t0) * av_q2d(s->time_base) / total;
            prog->frac = (float)std::min(0.99, std::max(0.0, f));
        }
        if (prog->cancel) { *err = "cancelled"; return false; }
        return true;
    }
};

void copyChapters(const AVFormatContext *in, AVFormatContext *out)
{
    if (!in->nb_chapters) return;
    out->chapters = (AVChapter **)av_calloc(in->nb_chapters, sizeof *out->chapters);
    if (!out->chapters) return;
    for (unsigned i = 0; i < in->nb_chapters; i++) {
        AVChapter *c = (AVChapter *)av_mallocz(sizeof *c);
        if (!c) return;
        *c = *in->chapters[i];
        c->metadata = nullptr;
        av_dict_copy(&c->metadata, in->chapters[i]->metadata, 0);
        out->chapters[out->nb_chapters++] = c;
    }
}

bool openOut(Job &j, Out *o, const std::string &path, int format)
{
    int rc = avformat_alloc_output_context2(&o->fmt, nullptr, MUXER[format], path.c_str());
    if (rc < 0) return j.fail("this build cannot write that format", rc);
    rc = avio_open(&o->fmt->pb, path.c_str(), AVIO_FLAG_WRITE);
    if (rc < 0) return j.fail("cannot write there", rc);
    if (format == FMT_M4A) copyChapters(j.in, o->fmt);
    return true;
}

/* TagLib writes the tags afterwards, so the muxer is asked not to start one. */
AVDictionary *muxOptions(int format)
{
    AVDictionary *d = nullptr;
    if (format == FMT_MP3) av_dict_set(&d, "id3v2_version", "0", 0);
    if (format == FMT_M4A) av_dict_set(&d, "movflags", "+faststart", 0);
    if (format == FMT_WAV) av_dict_set(&d, "rf64", "auto", 0);
    return d;
}

bool writeHeader(Job &j, Out &o, int format)
{
    AVDictionary *d = muxOptions(format);
    const int rc = avformat_write_header(o.fmt, &d);
    av_dict_free(&d);
    return rc >= 0 || j.fail("cannot start the file", rc);
}

bool copyStream(Job &j, const std::string &dst, int format)
{
    Out o;
    if (!openOut(j, &o, dst, format)) return false;
    const AVStream *is = j.in->streams[j.as];
    AVStream *os = avformat_new_stream(o.fmt, nullptr);
    avcodec_parameters_copy(os->codecpar, is->codecpar);
    os->codecpar->codec_tag = 0;
    os->time_base = is->time_base;
    if (!writeHeader(j, o, format)) return false;

    Av<AVPacket> p(av_packet_alloc());
    int rc;
    while ((rc = av_read_frame(j.in, p.get())) >= 0) {
        if (p->stream_index != j.as) { av_packet_unref(p.get()); continue; }
        if (!j.tick(p.get())) return false;
        p->stream_index = 0;
        p->pos = -1;
        av_packet_rescale_ts(p.get(), is->time_base, os->time_base);
        rc = av_interleaved_write_frame(o.fmt, p.get());
        if (rc < 0) return j.fail("cannot write the file", rc);
    }
    if (rc != AVERROR_EOF) return j.fail("the source stopped partway", rc);
    rc = av_write_trailer(o.fmt);
    if (rc >= 0) rc = avio_closep(&o.fmt->pb);
    return rc >= 0 || j.fail("cannot finish the file", rc);
}

struct Encoder {
    Job &j;
    Out &o;
    Av<AVCodecContext> c;
    Av<SwrContext> swr;
    Av<AVAudioFifo> fifo;
    int64_t pts = 0;
    AVChannelLayout inLayout{};
    int inRate = 0, inFmt = -1;

    Encoder(Job &jj, Out &oo) : j(jj), o(oo) {}
    ~Encoder() { av_channel_layout_uninit(&inLayout); }

    bool send(AVFrame *f)
    {
        int rc = avcodec_send_frame(c.get(), f);
        if (rc < 0 && rc != AVERROR_EOF) return j.fail("the encoder refused", rc);
        Av<AVPacket> p(av_packet_alloc());
        while ((rc = avcodec_receive_packet(c.get(), p.get())) >= 0) {
            p->stream_index = 0;
            av_packet_rescale_ts(p.get(), c->time_base, o.fmt->streams[0]->time_base);
            rc = av_interleaved_write_frame(o.fmt, p.get());
            if (rc < 0) return j.fail("cannot write the file", rc);
        }
        return rc == AVERROR(EAGAIN) || rc == AVERROR_EOF || j.fail("cannot encode", rc);
    }

    /* Out of the fifo in the size the encoder asked for; whatever is left
     * goes in the last one. */
    bool drain(bool all)
    {
        const int want = c->frame_size > 0 ? c->frame_size : 4096;
        while (av_audio_fifo_size(fifo.get()) >= want ||
               (all && av_audio_fifo_size(fifo.get()) > 0)) {
            Av<AVFrame> f(av_frame_alloc());
            f->nb_samples = std::min(want, av_audio_fifo_size(fifo.get()));
            f->format = c->sample_fmt;
            f->sample_rate = c->sample_rate;
            av_channel_layout_copy(&f->ch_layout, &c->ch_layout);
            if (av_frame_get_buffer(f.get(), 0) < 0) return j.fail("out of memory", 0);
            av_audio_fifo_read(fifo.get(), (void **)f->extended_data, f->nb_samples);
            f->pts = pts;
            pts += f->nb_samples;
            if (!send(f.get())) return false;
        }
        return true;
    }

    bool resample(const AVFrame *f)
    {
        const int have = f ? f->nb_samples : 0;
        const int cap = swr_get_out_samples(swr.get(), have);
        if (cap <= 0) return true;
        Av<AVFrame> t(av_frame_alloc());
        t->nb_samples = cap;
        t->format = c->sample_fmt;
        av_channel_layout_copy(&t->ch_layout, &c->ch_layout);
        if (av_frame_get_buffer(t.get(), 0) < 0) return j.fail("out of memory", 0);
        const int n = swr_convert(swr.get(), t->extended_data, cap,
                                  f ? (const uint8_t **)f->extended_data : nullptr, have);
        if (n < 0) return j.fail("cannot resample", n);
        if (n > 0 && av_audio_fifo_write(fifo.get(), (void **)t->extended_data, n) < n)
            return j.fail("out of memory", 0);
        return drain(false);
    }

    /* The resampler is built from the frames rather than from the header, and
     * rebuilt if they change: a header can be wrong, and a stream is allowed
     * to switch from mono to stereo halfway through. */
    bool feed(const AVFrame *f)
    {
        AVChannelLayout l{};
        if (f->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
            av_channel_layout_default(&l, f->ch_layout.nb_channels);
        else
            av_channel_layout_copy(&l, &f->ch_layout);

        bool ok = true;
        if (!swr || inRate != f->sample_rate || inFmt != f->format ||
            av_channel_layout_compare(&inLayout, &l)) {
            if (swr) ok = resample(nullptr);
            SwrContext *s = nullptr;
            int rc = swr_alloc_set_opts2(&s, &c->ch_layout, c->sample_fmt, c->sample_rate, &l,
                                         (AVSampleFormat)f->format, f->sample_rate, 0, nullptr);
            swr.reset(s);
            if (rc >= 0) rc = swr_init(s);
            if (rc < 0) ok = j.fail("cannot convert that kind of sound", rc);
            av_channel_layout_uninit(&inLayout);
            av_channel_layout_copy(&inLayout, &l);
            inRate = f->sample_rate;
            inFmt = f->format;
        }
        av_channel_layout_uninit(&l);
        return ok && resample(f);
    }
};

bool transcode(Job &j, const std::string &dst, int format, int quality)
{
    const AVStream *is = j.in->streams[j.as];
    const AVCodec *dec = avcodec_find_decoder(is->codecpar->codec_id);
    if (!dec) return j.fail(std::string("this build cannot decode ") +
                            avcodec_get_name(is->codecpar->codec_id), 0);
    Av<AVCodecContext> d(avcodec_alloc_context3(dec));
    avcodec_parameters_to_context(d.get(), is->codecpar);
    d->pkt_timebase = is->time_base;
    int rc = avcodec_open2(d.get(), dec, nullptr);
    if (rc < 0) return j.fail("cannot decode that", rc);

    /* More than sixteen bits is only worth keeping where there was more to
     * begin with: a lossy source decoded to 24 is a bigger file of the same. */
    const AVCodecDescriptor *desc = avcodec_descriptor_get(is->codecpar->codec_id);
    const bool srcLossless = desc && (desc->props & AV_CODEC_PROP_LOSSLESS);
    const int bits = std::max(is->codecpar->bits_per_raw_sample,
                              av_get_bits_per_sample(is->codecpar->codec_id));
    const AVSampleFormat packed = av_get_packed_sample_fmt(d->sample_fmt);
    const bool deep = srcLossless && (bits > 16 || (bits == 0 && packed != AV_SAMPLE_FMT_S16 &&
                                                    packed != AV_SAMPLE_FMT_U8));

    const AVCodec *enc = avcodec_find_encoder_by_name(
        format == FMT_WAV && deep ? "pcm_s24le" : ENCODER[format]);
    if (!enc) return j.fail(std::string("this build cannot write ") + FORMATS[format].label, 0);

    Out o;
    Encoder e(j, o);
    e.c.reset(avcodec_alloc_context3(enc));
    AVCodecContext *c = e.c.get();

    std::vector<AVSampleFormat> fmts = supported<AVSampleFormat>(enc, AV_CODEC_CONFIG_SAMPLE_FORMAT);
    c->sample_fmt = fmts.empty() ? AV_SAMPLE_FMT_S16 : fmts[0];
    const AVSampleFormat want = format == FMT_FLAC ? (deep ? AV_SAMPLE_FMT_S32 : AV_SAMPLE_FMT_S16)
                                                   : AV_SAMPLE_FMT_FLTP;
    if (std::find(fmts.begin(), fmts.end(), want) != fmts.end()) c->sample_fmt = want;
    if (format == FMT_FLAC && deep) c->bits_per_raw_sample = 24;
    c->sample_rate = pickRate(enc, is->codecpar->sample_rate);
    c->time_base = AVRational{1, c->sample_rate};

    /* Mono stays mono. More than two channels survive where the format is a
     * plain container for them; the rest are for headphones, and get stereo. */
    const int ch = is->codecpar->ch_layout.nb_channels;
    const bool wide = ch > 2 && ch <= 8 && (format == FMT_FLAC || format == FMT_WAV);
    av_channel_layout_default(&c->ch_layout, ch == 1 ? 1 : wide ? ch : 2);

    if (!FORMATS[format].lossless) {
        if (format == FMT_MP3 || format == FMT_OGG) {
            c->flags |= AV_CODEC_FLAG_QSCALE;
            c->global_quality = FF_QP2LAMBDA * (format == FMT_MP3 ? LAME_V[quality] : VORBIS_Q[quality]);
        } else {
            c->bit_rate = KBPS[format][quality] * 1000 / (ch == 1 ? 2 : 1);
        }
    }

    if (!openOut(j, &o, dst, format)) return false;
    if (o.fmt->oformat->flags & AVFMT_GLOBALHEADER) c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    rc = avcodec_open2(c, enc, nullptr);
    if (rc < 0) return j.fail(std::string("cannot start the ") + FORMATS[format].label + " encoder", rc);

    AVStream *os = avformat_new_stream(o.fmt, nullptr);
    os->time_base = c->time_base;
    avcodec_parameters_from_context(os->codecpar, c);
    if (!writeHeader(j, o, format)) return false;

    e.fifo.reset(av_audio_fifo_alloc(c->sample_fmt, c->ch_layout.nb_channels, 8192));
    if (!e.fifo) return j.fail("out of memory", 0);

    Av<AVPacket> p(av_packet_alloc());
    Av<AVFrame> f(av_frame_alloc());
    int64_t frames = 0;
    int badPacket = 0;
    bool eof = false;
    while (!eof) {
        rc = av_read_frame(j.in, p.get());
        if (rc < 0 && rc != AVERROR_EOF) return j.fail("the source stopped partway", rc);
        eof = rc < 0;
        if (!eof && p->stream_index != j.as) { av_packet_unref(p.get()); continue; }
        if (!eof && !j.tick(p.get())) return false;
        /* One damaged packet is a click in an old rip, not a reason to refuse
         * the song. */
        rc = avcodec_send_packet(d.get(), eof ? nullptr : p.get());
        if (rc < 0 && rc != AVERROR_EOF) badPacket = rc;
        av_packet_unref(p.get());
        while ((rc = avcodec_receive_frame(d.get(), f.get())) >= 0) {
            frames++;
            if (!e.feed(f.get())) return false;
            av_frame_unref(f.get());
        }
        if (rc != AVERROR(EAGAIN) && rc != AVERROR_EOF) badPacket = rc;
    }
    if (!frames) return j.fail("nothing in that would decode", badPacket);
    if (!e.resample(nullptr) || !e.drain(true) || !e.send(nullptr)) return false;

    rc = av_write_trailer(o.fmt);
    if (rc >= 0) rc = avio_closep(&o.fmt->pb);
    return rc >= 0 || j.fail("cannot finish the file", rc);
}

} /* namespace */

const FormatInfo &formatInfo(int f) { return FORMATS[f]; }

bool formatAvailable(int f)
{
    return avcodec_find_encoder_by_name(ENCODER[f]) && av_guess_format(MUXER[f], nullptr, nullptr);
}

std::string qualityLabel(int f, int q)
{
    return KBPS[f][q] ? "~" + std::to_string(KBPS[f][q]) + " kbps" : "";
}

bool isCopy(const AudioInfo &a, int f)
{
    return f != FMT_WAV && a.codec == FORMATS[f].codec;
}

bool convert(const std::string &src, const std::string &dst, int format, int quality,
             const Tags &tags, Progress *prog, std::vector<std::string> *lost, std::string *err)
{
    TempFile tmp(tempBeside(withExt(dst, FORMATS[format].ext)));
    {
        AVFormatContext *c = nullptr;
        const int rc = avformat_open_input(&c, src.c_str(), nullptr, nullptr);
        if (rc < 0) { *err = "cannot open " + fileName(src) + ": " + avError(rc); return false; }
        Av<AVFormatContext> in(c);
        avformat_find_stream_info(c, nullptr);

        Job j;
        j.in = c;
        j.as = av_find_best_stream(c, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
        j.prog = prog;
        j.err = err;
        if (j.as < 0) { *err = "there is no sound in " + fileName(src); return false; }
        if (c->duration != AV_NOPTS_VALUE) j.total = (double)c->duration / AV_TIME_BASE;

        AudioInfo a;
        a.codec = avcodec_get_name(c->streams[j.as]->codecpar->codec_id);
        if (!(isCopy(a, format) ? copyStream(j, tmp.path, format)
                                : transcode(j, tmp.path, format, quality)))
            return false;
    }
    if (!tagNewFile(tmp.path, src, tags, lost, err)) return false;
    if (!replaceFile(tmp.path, dst, err)) return false;
    tmp.keep = true;
    if (prog) prog->frac = 1;
    return true;
}

} /* namespace tg */
