/*
 * BENCtagger - core tests
 *
 * On real files, made by `make testmedia`. The ones that matter most are the
 * ones about not doing damage: the sound is the same bytes afterwards, the
 * parts of a tag nobody edited are still there, and a failure leaves the
 * original alone.
 */

#include "tg_av.h"
#include "tg_convert.h"
#include "tg_file.h"
#include "tg_tags.h"

#include <fileref.h>
#include <id3v1tag.h>
#include <id3v2header.h>
#include <id3v2tag.h>
#include <mpegfile.h>
#include <tpropertymap.h>
#include <tvariant.h>
#include <unsynchronizedlyricsframe.h>

#include <chrono>
#include <cmath>
#include <cstdio>

using namespace tg;
namespace fs = std::filesystem;

static int g_pass = 0, g_fail = 0, g_skip = 0;
static std::string g_dir;

#define CHECK(ok, ...) do { if (ok) g_pass++; else { g_fail++; \
    printf("  FAIL %s:%d  ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static bool have(const std::string &f)
{
    if (fs::exists("media/" + f)) return true;
    printf("  skip %s\n", f.c_str());
    g_skip++;
    return false;
}

static std::string work(const std::string &f)
{
    const std::string to = g_dir + "/" + f;
    fs::copy_file("media/" + f, to, fs::copy_options::overwrite_existing);
    return to;
}

/* Every audio packet, hashed. */
static uint64_t soundHash(const std::string &p)
{
    AVFormatContext *c = nullptr;
    if (avformat_open_input(&c, p.c_str(), nullptr, nullptr) < 0) return 0;
    Av<AVFormatContext> f(c);
    avformat_find_stream_info(c, nullptr);
    const int as = av_find_best_stream(c, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    uint64_t h = 1469598103934665603ull;
    Av<AVPacket> k(av_packet_alloc());
    while (av_read_frame(c, k.get()) >= 0) {
        if (k->stream_index == as)
            for (int i = 0; i < k->size; i++) h = (h ^ k->data[i]) * 1099511628211ull;
        av_packet_unref(k.get());
    }
    return h;
}

static Tags full(const CoverPtr &cover)
{
    Tags t;
    t.f = {"Jóga; or not", "Björk; 坂本龍一", "Homogénic", "Various", "3", "12", "1", "2",
           "1997", "Electronic", "Björk", "Привет — “ok”",
           "[00:01.00] All these accidents\nthat happen\n\n  follow the dot\n坂本 — “ok”"};
    t.cover = cover;
    return t;
}

static bool near(const Picture &p, double fx, double fy, int r, int g, int b)
{
    const uint8_t *q = &p.rgba[((size_t)(p.h * fy) * p.w + (size_t)(p.w * fx)) * 4];
    return std::abs(q[0] - r) < 40 && std::abs(q[1] - g) < 40 && std::abs(q[2] - b) < 40;
}

static bool isQuad(const Picture &p)
{
    return near(p, .25, .25, 255, 0, 0) && near(p, .75, .25, 0, 255, 0) &&
           near(p, .25, .75, 0, 0, 255) && near(p, .75, .75, 255, 255, 255);
}

static Picture fileToPicture(const std::string &f, std::string *err)
{
    std::vector<uint8_t> b;
    Picture p;
    if (readFile(f, &b, err)) decodePicture(b, &p, err);
    return p;
}

static void testTagging()
{
    printf("tagging in place\n");
    std::string err;
    const CoverPtr cover = makeCoverFromFile("media/quad.jpg", &err);
    CHECK(cover && cover->mime == "image/jpeg" && cover->w == 400, "cover: %s", err.c_str());

    for (const char *f : {"t.mp3", "v24.mp3", "v1.mp3", "t.m4a", "alac.m4a", "t.aac", "t.flac",
                          "t.ogg", "t.opus", "t.wav", "t.aiff", "t.wv", "t.wma", "t.mka", "video.mp4"}) {
        if (!have(f)) continue;
        const std::string p = work(f);
        const uint64_t sound = soundHash(p);
        AudioInfo a;
        Tags was, now;
        CHECK(readTrack(p, &a, &was, &err), "%s: %s", f, err.c_str());
        CHECK(a.taggable, "%s: not taggable", f);
        CHECK(std::fabs(a.seconds - 3) < (std::string(f) == "t.aac" ? 1 : 0.3), "%s: %.2f s", f, a.seconds);

        std::vector<std::string> lost;
        const Tags want = full(cover);
        CHECK(saveTags(p, was, want, &lost, &err), "%s: %s", f, err.c_str());
        for (const auto &l : lost) CHECK(false, "%s: lost %s", f, l.c_str());
        CHECK(readTrack(p, &a, &now, &err), "%s: %s", f, err.c_str());
        for (int i = 0; i < F_COUNT; i++)
            CHECK(now.f[i] == want.f[i], "%s: %s is '%s'", f, fieldName(i), now.f[i].c_str());
        CHECK(now.cover && now.cover->bytes == cover->bytes, "%s: cover differs", f);
        CHECK(soundHash(p) == sound, "%s: the sound changed", f);

        /* One field on its own, then everything off again. */
        Tags one = now;
        one.f[F_TITLE] = "Other";
        CHECK(saveTags(p, now, one, &lost, &err), "%s: %s", f, err.c_str());
        readTrack(p, &a, &now, &err);
        CHECK(now.f[F_TITLE] == "Other" && now.f[F_ARTIST] == want.f[F_ARTIST] && now.cover,
              "%s: a one-field edit", f);
        CHECK(saveTags(p, now, Tags(), &lost, &err), "%s: %s", f, err.c_str());
        readTrack(p, &a, &now, &err);
        for (int i = 0; i < F_COUNT; i++)
            CHECK(now.f[i].empty(), "%s: %s still '%s'", f, fieldName(i), now.f[i].c_str());
        CHECK(!now.cover, "%s: cover still there", f);
        CHECK(soundHash(p) == sound, "%s: the sound changed", f);
    }
    for (const auto &e : fs::directory_iterator(g_dir))
        CHECK(e.path().filename().string()[0] != '.', "left behind %s", e.path().string().c_str());
}

static void testKept()
{
    printf("leaving the rest alone\n");
    std::string err;
    AudioInfo a;
    Tags was;
    if (have("t.flac")) {
        const std::string p = work("t.flac");
        {
            TagLib::FileRef r(p.c_str());
            TagLib::PropertyMap m;
            m["LYRICS"] = TagLib::StringList("la la");
            m["MOOD"] = TagLib::StringList("fine");
            m["TRACKNUMBER"] = TagLib::StringList("03");
            m["TOTALTRACKS"] = TagLib::StringList("09");
            r.setProperties(m);
            TagLib::VariantMap back, front;
            back["data"] = front["data"] = TagLib::ByteVector("\x89PNG\r\n\x1a\n", 8);
            back["pictureType"] = TagLib::String("Back Cover");
            front["pictureType"] = TagLib::String("Front Cover");
            r.setComplexProperties("PICTURE", {back, front});
            r.save();
        }
        CHECK(readTrack(p, &a, &was, &err), "%s", err.c_str());
        CHECK(was.f[F_TRACK] == "03" && was.f[F_TRACKS] == "09", "TOTALTRACKS not read");
        Tags t = was;
        t.f[F_TITLE] = "T";
        t.cover = makeCoverFromFile("media/quad.png", &err);
        CHECK(saveTags(p, was, t, nullptr, &err), "%s", err.c_str());
        TagLib::FileRef r(p.c_str());
        const TagLib::PropertyMap m = r.properties();
        CHECK(m["LYRICS"].front() == "la la" && m["MOOD"].front() == "fine", "other tags lost");
        CHECK(m.contains("TOTALTRACKS") && m["TRACKNUMBER"].front() == "03", "unedited track rewritten");
        const auto pics = r.complexProperties("PICTURE");
        CHECK(pics.size() == 2, "%u pictures", pics.size());
        bool back = false;
        for (const auto &x : pics)
            back |= x.value("pictureType").value<TagLib::String>() == "Back Cover";
        CHECK(back, "the back cover went");
    }

    auto version = [](const std::string &p) {
        TagLib::MPEG::File f(p.c_str());
        return f.hasID3v2Tag() ? (int)f.ID3v2Tag()->header()->majorVersion() : 0;
    };
    const struct { const char *f; int want; } vs[] = {{"t.mp3", 3}, {"v1.mp3", 3}, {"v24.mp3", 4}};
    for (const auto &v : vs) {
        const std::string p = work(v.f);
        readTrack(p, &a, &was, &err);
        Tags t = was;
        t.f[F_TITLE] = "New";
        saveTags(p, was, t, nullptr, &err);
        CHECK(version(p) == v.want, "%s: ID3v2.%d", v.f, version(p));
        TagLib::MPEG::File f(p.c_str());
        const bool one = std::string(v.f) == "v1.mp3";
        CHECK(f.hasID3v1Tag() == one, "%s: ID3v1 is %d", v.f, f.hasID3v1Tag());
        if (one) CHECK(f.ID3v1Tag()->title() == "New", "the ID3v1 tag was left behind");
    }

#if !defined(_WIN32)
    {
        const std::string p = work("t.mp3"), link = g_dir + "/link.mp3";
        fs::remove(link);
        fs::create_symlink("t.mp3", link);
        fs::permissions(p, fs::perms::owner_read | fs::perms::owner_write);
        readTrack(link, &a, &was, &err);
        Tags t = was;
        t.f[F_TITLE] = "Via";
        CHECK(saveTags(link, was, t, nullptr, &err), "%s", err.c_str());
        CHECK(fs::is_symlink(link), "the symlink became a file");
        readTrack(p, &a, &was, &err);
        CHECK(was.f[F_TITLE] == "Via", "the file behind the link was not written");
        CHECK((fs::status(p).permissions() & fs::perms::all) ==
              (fs::perms::owner_read | fs::perms::owner_write), "permissions changed");

        fs::permissions(p, fs::perms::owner_read);
        const uint64_t h = soundHash(p);
        CHECK(!saveTags(p, was, Tags(), nullptr, &err), "wrote to a read-only file");
        readTrack(p, &a, &was, &err);
        CHECK(was.f[F_TITLE] == "Via" && soundHash(p) == h, "a refused save changed the file");
        fs::permissions(p, fs::perms::owner_all);
        fs::remove(link);
    }
#endif
}

/* The words, wherever a file keeps them. */
static void testLyrics()
{
    printf("lyrics\n");
    std::string err;
    AudioInfo a;
    Tags was, now;
    using Uslt = TagLib::ID3v2::UnsynchronizedLyricsFrame;
    auto frames = [](const std::string &p) {
        TagLib::MPEG::File f(p.c_str());
        std::string s;
        for (const auto *x : f.ID3v2Tag(true)->frameList("USLT")) {
            const auto *u = dynamic_cast<const Uslt *>(x);
            s += std::string(u->language().data(), 3) + "/" + u->description().to8Bit(true) + "/" + u->text().to8Bit(true) + ";";
        }
        return s;
    };
    for (const char *f : {"t.mp3", "v24.mp3"}) {
        if (!have(f)) continue;
        const std::string p = work(f);
        {
            TagLib::MPEG::File m(p.c_str());
            const char *in[][3] = {{"eng", "", "one\r\ntwo\rthree"}, {"jpn", "", "さん"}, {"eng", "notes", "n"}};
            for (const auto &x : in) {
                auto *u = new Uslt(TagLib::String::UTF8);
                u->setLanguage(x[0]);
                u->setDescription(x[1]);
                u->setText(TagLib::String(x[2], TagLib::String::UTF8));
                m.ID3v2Tag(true)->addFrame(u);
            }
            m.save();
        }
        const std::string before = frames(p);
        readTrack(p, &a, &was, &err);
        CHECK(was.f[F_LYRICS] == "one\ntwo\nthree", "%s: read '%s'", f, was.f[F_LYRICS].c_str());
        Tags t = was;
        t.f[F_TITLE] = "New";
        CHECK(saveTags(p, was, t, nullptr, &err), "%s", err.c_str());
        CHECK(frames(p) == before, "%s: a new title changed the lyrics to %s", f, frames(p).c_str());
        was = t;
        t.f[F_LYRICS] = "four\nfive";
        CHECK(saveTags(p, was, t, nullptr, &err), "%s", err.c_str());
        CHECK(frames(p) == "eng//four\nfive;jpn//さん;eng/notes/n;", "%s: %s", f, frames(p).c_str());
        CHECK(convert(p, g_dir + "/again.mp3", FMT_MP3, Q_GOOD, t, nullptr, nullptr, &err), "%s", err.c_str());
        CHECK(frames(g_dir + "/again.mp3") == frames(p), "%s: converted: %s", f, frames(g_dir + "/again.mp3").c_str());
        std::vector<std::string> lost;
        was = t;
        t.f[F_LYRICS].clear();
        CHECK(saveTags(p, was, t, &lost, &err) && lost.empty() && frames(p).empty(), "%s: not cleared: %s", f, frames(p).c_str());
        t.f[F_LYRICS] = "fresh";
        was.f[F_LYRICS].clear();
        CHECK(saveTags(p, was, t, &lost, &err) && frames(p) == "eng//fresh;", "%s: %s", f, frames(p).c_str());
    }
    /* Under the other name: read there, written back there, and moved to the
     * usual one in a new file. */
    if (have("t.flac")) {
        const std::string p = work("t.flac"), mp3 = g_dir + "/other.mp3", m4a = g_dir + "/other.m4a";
        { TagLib::FileRef r(p.c_str()); TagLib::PropertyMap m; m["UNSYNCEDLYRICS"] = TagLib::StringList("la\nla"); r.setProperties(m); r.save(); }
        readTrack(p, &a, &was, &err);
        CHECK(was.f[F_LYRICS] == "la\nla", "UNSYNCEDLYRICS: '%s'", was.f[F_LYRICS].c_str());
        CHECK(convert(p, mp3, FMT_MP3, Q_GOOD, was, nullptr, nullptr, &err) && frames(mp3) == "eng//la\nla;", "to mp3: %s", frames(mp3).c_str());
        CHECK(convert(p, m4a, FMT_M4A, Q_GOOD, was, nullptr, nullptr, &err), "%s", err.c_str());
        { TagLib::FileRef r(m4a.c_str()); CHECK(r.properties()["LYRICS"].front() == "la\nla", "to m4a"); }
        Tags t = was;
        t.f[F_LYRICS] = "da";
        CHECK(saveTags(p, was, t, nullptr, &err), "%s", err.c_str());
        TagLib::FileRef r(p.c_str());
        const TagLib::PropertyMap m = r.properties();
        CHECK(m["UNSYNCEDLYRICS"].front() == "da" && !m.contains("LYRICS"), "written under another name");
    }
    /* A long one. */
    if (have("t.mp3")) {
        const std::string p = work("t.mp3");
        readTrack(p, &a, &was, &err);
        Tags t = was;
        for (int i = 0; i < 4000; i++) t.f[F_LYRICS] += "строка\n";
        CHECK(saveTags(p, was, t, nullptr, &err) && readTrack(p, &a, &now, &err), "%s", err.c_str());
        CHECK(now.f[F_LYRICS].size() + 1 == t.f[F_LYRICS].size(), "long lyrics: %d of %d", (int)now.f[F_LYRICS].size(), (int)t.f[F_LYRICS].size());
    }
}

/* The quad as a Targa, made here because the ones ImageMagick writes depend on
 * which ImageMagick. Palette or not, packed or not, either way up. */
static std::vector<uint8_t> targa(bool pal, bool rle, bool top)
{
    const int W = 400, H = 300;
    const uint8_t bgr[4][3] = {{0, 0, 255}, {0, 255, 0}, {255, 0, 0}, {255, 255, 255}};
    std::vector<uint8_t> b = {0, pal, (uint8_t)((pal ? 1 : 2) + (rle ? 8 : 0)), 0, 0,
                              (uint8_t)(pal ? 4 : 0), 0, (uint8_t)(pal ? 24 : 0), 0, 0, 0, 0,
                              W & 255, W >> 8, H & 255, H >> 8, (uint8_t)(pal ? 8 : 24),
                              (uint8_t)(top ? 0x20 : 0)};
    if (pal)
        for (const auto &c : bgr) b.insert(b.end(), c, c + 3);
    for (int row = 0; row < H; row++) {
        const int y = top ? row : H - 1 - row;
        for (int x = 0; x < W; x += rle ? 100 : 1) {
            const uint8_t i = (uint8_t)((y >= H / 2) * 2 + (x >= W / 2));
            if (rle) b.push_back(0x80 | 99);
            if (pal) b.push_back(i);
            else b.insert(b.end(), bgr[i], bgr[i] + 3);
        }
    }
    return b;
}

static void testPictures()
{
    printf("pictures\n");
    std::string err;
    for (const char *f : {"quad.png", "quad.jpg", "quad.webp", "quad.gif", "quad.bmp", "quad.tiff",
                          "quad.avif", "quad.heic", "quad.jxl", "quad.jp2", "cmyk.jpg", "big.heic",
                          "tiles.heic", "tilesrot.heic"}) {
        if (!have(f)) continue;
        if (std::string(f) == "quad.jxl" && !avcodec_find_decoder(AV_CODEC_ID_JPEGXL)) {
            printf("  skip quad.jxl: this build has no JPEG XL\n");
            g_skip++;
            continue;
        }
        err.clear();
        const Picture p = fileToPicture(std::string("media/") + f, &err);
        CHECK(p.w > 0, "%s: %s", f, err.c_str());
        if (p.w < 1) continue;
        CHECK(p.w * 3 == p.h * 4, "%s: %dx%d", f, p.w, p.h);
        CHECK(isQuad(p), "%s: wrong colours", f);
        const CoverPtr c = makeCoverFromFile(std::string("media/") + f, &err);
        CHECK(c && (c->mime == "image/jpeg" || c->mime == "image/png"), "%s: %s", f, err.c_str());
        if (!c) continue;
        CHECK(std::max(c->w, c->h) <= COVER_MAX_SIDE, "%s: cover is %dx%d", f, c->w, c->h);
        Picture back;
        CHECK(decodePicture(c->bytes, &back, &err) && back.w == c->w && isQuad(back),
              "%s: the cover made from it is wrong", f);
    }
    for (int v = 0; v < 8; v++) {
        const std::string f = g_dir + "/quad.tga";
        writeFile(f, targa(v & 1, v & 2, v & 4), &err);
        const CoverPtr c = makeCoverFromFile(f, &err);
        Picture p;
        CHECK(c && decodePicture(c->bytes, &p, &err) && p.w == 400 && p.h == 300 && isQuad(p),
              "targa %d: %s", v, err.c_str());
    }
    if (have("big.jpg")) {
        const CoverPtr c = makeCoverFromFile("media/big.jpg", &err);
        CHECK(c && c->w == 3000 && c->h == 2250, "big.jpg was not scaled");
    }
    if (have("alpha.webp")) {
        const CoverPtr c = makeCoverFromFile("media/alpha.webp", &err);
        CHECK(c && c->mime == "image/png", "transparency was thrown away");
    }
    /* Cropping: each quarter of the quad is one colour, so the square says
     * where it came from. JPEG and PNG, inside and hanging off the edge. */
    for (const char *f : {"quad.jpg", "quad.png"}) {
        const CoverPtr c = makeCoverFromFile(std::string("media/") + f, &err);
        if (!c) continue;
        const int side = c->h / 2;
        const struct { Square at; int r, g, b; } want[] = {
            {{0, 0, side}, 255, 0, 0}, {{c->w - side, 0, side}, 0, 255, 0},
            {{-50, c->h, side}, 0, 0, 255}, {{c->w * 9, c->h * 9, side}, 255, 255, 255}};
        CoverPtr k = c;
        for (const auto &w : want) {
            k = cropCover(k, w.at, &err);        /* each from the last one */
            Picture p;
            CHECK(k && k->w == side && k->h == side && k->mime == c->mime && k->whole == c &&
                  decodePicture(k->bytes, &p, &err) && p.w == side && near(p, .1, .1, w.r, w.g, w.b) &&
                  near(p, .9, .9, w.r, w.g, w.b), "%s cropped at %d,%d: %s", f, w.at.x, w.at.y, err.c_str());
            if (!k) break;
        }
        k = cropCover(c, {50, 0, 99999}, &err);
        CHECK(k && k->w == c->h && k->crop.x == 50, "%s: an oversized crop", f);
        CHECK(k && cropCover(k, {0, 0, 9999}, &err)->w == c->h, "%s: cropped again", f);
    }

    const CoverPtr s = makeCoverFromFile("media/star.svg", &err);
    CHECK(s && s->w == 1500 && s->mime == "image/png", "svg: %s", err.c_str());
    if (s && s->w == s->h) CHECK(cropCover(s, {0, 0, s->w}, &err) == s, "all of a square is the square");

    /* Every EXIF orientation. The files are the quad already turned the other
     * way, so each has to come out as the quad. */
    for (int o = 1; o <= 8; o++) {
        const std::string f = "turned" + std::to_string(o) + ".jpg";
        if (!have(f)) continue;
        std::vector<uint8_t> j;
        readFile("media/" + f, &j, &err);
        const uint8_t exif[] = {0xFF, 0xE1, 0, 34, 'E', 'x', 'i', 'f', 0, 0, 'M', 'M', 0, 42, 0, 0, 0, 8,
                                0, 1, 0x01, 0x12, 0, 3, 0, 0, 0, 1, 0, (uint8_t)o, 0, 0, 0, 0, 0, 0};
        j.insert(j.begin() + 2, exif, exif + sizeof exif);
        const CoverPtr c = makeCover(j, &err);
        Picture p;
        CHECK(c && decodePicture(c->bytes, &p, &err) && p.w == 400 && p.h == 300 && isQuad(p),
              "orientation %d", o);
    }

    CHECK(!makeCoverFromFile("Makefile", &err), "a Makefile is a picture now");
    CHECK(!makeCover({}, &err), "nothing is a picture now");
}

static void testConvert()
{
    printf("converting\n");
    std::string err;
    const CoverPtr cover = makeCoverFromFile("media/quad.jpg", &err);
    for (const char *f : {"t.mp3", "t.m4a", "t.aac", "t.flac", "hi.flac", "t.ogg", "t.opus", "t.wav",
                          "t.wma", "t.wv", "t.au", "t.ac3", "mono.wav", "six.wav", "video.mp4", "t.mka"}) {
        if (!have(f)) continue;
        const std::string src = std::string("media/") + f;
        AudioInfo from;
        Tags t;
        CHECK(readTrack(src, &from, &t, &err), "%s: %s", f, err.c_str());
        t = full(cover);
        for (int k = 0; k < FMT_COUNT; k++) {
            if (!formatAvailable(k)) { printf("  skip writing %s\n", formatInfo(k).label); g_skip++; continue; }
            const std::string dst = g_dir + "/out." + formatInfo(k).ext;
            Progress pr;
            std::vector<std::string> lost;
            CHECK(convert(src, dst, k, Q_GOOD, t, &pr, &lost, &err), "%s to %s: %s", f,
                  formatInfo(k).label, err.c_str());
            for (const auto &l : lost) CHECK(false, "%s to %s: lost %s", f, formatInfo(k).label, l.c_str());
            AudioInfo a;
            Tags got;
            CHECK(readTrack(dst, &a, &got, &err), "%s to %s: %s", f, formatInfo(k).label, err.c_str());
            /* A raw .aac does not say how long it is, and libav guesses. */
            CHECK(std::fabs(a.seconds - (std::string(f) == "t.aac" ? 3 : from.seconds)) < 0.15, "%s to %s: %.3f s, was %.3f", f,
                  formatInfo(k).label, a.seconds, from.seconds);
            CHECK(got.f == t.f, "%s to %s: tags differ", f, formatInfo(k).label);
            CHECK(got.cover && got.cover->bytes == cover->bytes, "%s to %s: cover", f, formatInfo(k).label);
            if (isCopy(from, k)) {
                CHECK(a.codec == from.codec, "%s to %s", f, formatInfo(k).label);
                /* An .aac frames its packets differently from an .m4a. */
                if (std::string(f) != "t.aac")
                    CHECK(soundHash(dst) == soundHash(src), "%s to %s: not a copy", f, formatInfo(k).label);
            }
            if (std::string(f) == "hi.flac" && formatInfo(k).lossless)
                CHECK(a.bits == 24 && a.rate == 96000, "%s: %d bit %d", formatInfo(k).label, a.bits, a.rate);
            if (std::string(f) == "mono.wav") CHECK(a.channels == 1, "%s: %d ch", formatInfo(k).label, a.channels);
            if (std::string(f) == "six.wav")
                CHECK(a.channels == (formatInfo(k).lossless ? 6 : 2), "%s: %d ch", formatInfo(k).label, a.channels);
        }
    }

    /* Tags that are only in the source come across too. */
    if (have("t.mp3")) {
        const std::string p = work("t.mp3");
        { TagLib::FileRef r(p.c_str()); TagLib::PropertyMap m; m["LYRICS"] = TagLib::StringList("la la"); r.setProperties(m); r.save(); }
        AudioInfo a; Tags t;
        readTrack(p, &a, &t, &err);
        CHECK(convert(p, g_dir + "/ly.flac", FMT_FLAC, Q_GOOD, t, nullptr, nullptr, &err), "%s", err.c_str());
        TagLib::FileRef r((g_dir + "/ly.flac").c_str());
        CHECK(r.properties()["LYRICS"].front() == "la la", "lyrics did not come across");

        /* Two artists: one string where a player would only show the first,
         * two values where they are understood, and back again. */
        t.f[F_ARTIST] = "One; Two";
        convert("media/t.wav", g_dir + "/two.mp3", FMT_MP3, Q_GOOD, t, nullptr, nullptr, &err);
        readTrack(g_dir + "/two.mp3", &a, &t, &err);
        convert(g_dir + "/two.mp3", g_dir + "/two.flac", FMT_FLAC, Q_GOOD, t, nullptr, nullptr, &err);
        readTrack(g_dir + "/two.flac", &a, &t, &err);
        convert(g_dir + "/two.flac", g_dir + "/three.mp3", FMT_MP3, Q_GOOD, t, nullptr, nullptr, &err);
        auto artists = [](const std::string &f) { TagLib::FileRef q(f.c_str()); return (int)q.properties()["ARTIST"].size(); };
        CHECK(artists(g_dir + "/two.mp3") == 1 && artists(g_dir + "/two.flac") == 2 &&
              artists(g_dir + "/three.mp3") == 1, "artists: %d %d %d", artists(g_dir + "/two.mp3"),
              artists(g_dir + "/two.flac"), artists(g_dir + "/three.mp3"));

        /* Cancelled: no file, no leftovers. */
        Progress pr;
        pr.cancel = true;
        CHECK(!convert(p, g_dir + "/no.wav", FMT_WAV, Q_GOOD, t, &pr, nullptr, &err), "cancel ignored");
        CHECK(!fs::exists(g_dir + "/no.wav"), "a cancelled file exists");
        /* Onto itself. */
        CHECK(convert(p, p, FMT_MP3, Q_GOOD, t, nullptr, nullptr, &err), "onto itself: %s", err.c_str());
        CHECK(readTrack(p, &a, &t, &err) && a.seconds > 2.8, "onto itself: %s", err.c_str());
    }
    for (const auto &e : fs::directory_iterator(g_dir))
        CHECK(e.path().filename().string()[0] != '.', "left behind %s", e.path().string().c_str());

    AudioInfo a; Tags t;
    CHECK(!readTrack("media/quad.png", &a, &t, &err), "a picture is a song now");
    CHECK(!readTrack("Makefile", &a, &t, &err) && !readTrack("nope.mp3", &a, &t, &err) &&
          !readTrack("media", &a, &t, &err), "opened something that is not a song");
}

static void testNames()
{
    printf("names\n");
    CHECK(path(withExt("/a/b.c/Mr. X.mp3", "flac")) == path("/a/b.c/Mr. X.flac"), "%s", withExt("/a/b.c/Mr. X.mp3", "flac").c_str());
    CHECK(fileExt("/x/Song.FLAC") == "flac", "ext");
    const std::string p = work("t.mp3");
    CHECK(fileName(freePath(p)) == "t (2).mp3", "%s", freePath(p).c_str());
}

int main()
{
    av_log_set_level(AV_LOG_FATAL);
    if (!fs::exists("media/t.wav")) { printf("no test files - run: make testmedia\n"); return 1; }
    g_dir = (fs::temp_directory_path() / ("benctagger-test-" + std::to_string((long long)
             std::chrono::steady_clock::now().time_since_epoch().count()))).string();
    fs::create_directories(g_dir);
    testNames();
    testTagging();
    testKept();
    testLyrics();
    testPictures();
    testConvert();
    fs::remove_all(g_dir);
    printf("%d passed, %d failed, %d skipped\n", g_pass, g_fail, g_skip);
    return g_fail != 0;
}
