#include "tg_tags.h"

#include "tg_av.h"
#include "tg_file.h"

#include <aifffile.h>
#include <apetag.h>
#include <asffile.h>
#include <fileref.h>
#include <flacfile.h>
#include <id3v1tag.h>
#include <id3v2header.h>
#include <id3v2tag.h>
#include <itfile.h>
#include <modfile.h>
#include <mpegfile.h>
#include <oggflacfile.h>
#include <opusfile.h>
#include <s3mfile.h>
#include <shortenfile.h>
#include <speexfile.h>
#include <tpropertymap.h>
#include <tvariant.h>
#include <unsynchronizedlyricsframe.h>
#include <vorbisfile.h>
#include <wavfile.h>
#include <xmfile.h>

#include <algorithm>
#include <cmath>

namespace fs = std::filesystem;

namespace tg {

namespace {

/* TagLib's name for each field. The two totals have no key of their own: they
 * are half of "3/12" in some formats and a separate tag in others. Lyrics go
 * by several names; see lyricsKey. */
const char *KEY[F_COUNT] = {"TITLE", "ARTIST", "ALBUM", "ALBUMARTIST", "TRACKNUMBER", nullptr,
                            "DISCNUMBER", nullptr, "DATE", "GENRE", "COMPOSER", "COMMENT", nullptr};

/* Fields that may hold several values. They are shown with "; " between them
 * and split there again; a title with a semicolon in it is one title. */
bool isList(int f) { return f == F_ARTIST || f == F_ALBUMARTIST || f == F_GENRE || f == F_COMPOSER; }

TagLib::String ts(const std::string &s) { return TagLib::String(s, TagLib::String::UTF8); }

std::string trim(const std::string &s)
{
    const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

TagLib::FileRef openRef(const std::string &p, bool props)
{
    const fs::path q = path(p);
    return TagLib::FileRef(q.c_str(), props);
}

/* Ogg and FLAC keep totals under names of their own. */
bool isVorbis(TagLib::File *f)
{
    return dynamic_cast<TagLib::FLAC::File *>(f) || dynamic_cast<TagLib::Ogg::Vorbis::File *>(f) ||
           dynamic_cast<TagLib::Ogg::Opus::File *>(f) || dynamic_cast<TagLib::Ogg::FLAC::File *>(f) ||
           dynamic_cast<TagLib::Ogg::Speex::File *>(f);
}

/* ID3 comes in versions, and the newest is not the most widely read. A file
 * that already has 2.4 keeps it; anything else gets 2.3, which everything
 * understands. 0 for files that do not use ID3v2. */
int id3Version(TagLib::File *file, TagLib::ID3v2::Tag **tag = nullptr)
{
    using namespace TagLib;
    ID3v2::Tag *t = nullptr;
    bool had = false;
    if (auto *f = dynamic_cast<MPEG::File *>(file)) { t = f->ID3v2Tag(); had = f->hasID3v2Tag(); }
    else if (auto *f = dynamic_cast<RIFF::WAV::File *>(file)) { t = f->ID3v2Tag(); had = f->hasID3v2Tag(); }
    else if (auto *f = dynamic_cast<RIFF::AIFF::File *>(file)) { t = f->tag(); had = f->hasID3v2Tag(); }
    else return 0;
    if (tag) *tag = t;
    return had && t && t->header() && t->header()->majorVersion() >= 4 ? 4 : 3;
}

/* Where a second value goes, and whether there can be a second value.
 *
 * ID3v2.3 has no agreed way to hold two artists. Put them in anyway and most
 * players show the first and say nothing about the other, so there they are
 * written as the one string that was typed. WMA has room for one artist. */
struct Shape {
    bool vorbis;                    /* totals in tags of their own           */
    bool joined;                    /* every list as one string              */
    bool oneArtist;
};
Shape shapeOf(TagLib::File *f)
{
    return {isVorbis(f), id3Version(f) == 3, dynamic_cast<TagLib::ASF::File *>(f) != nullptr};
}

/* Tracker modules have a title and nowhere to put anything else, and Shorten
 * can only be read. Those are for converting, not for tagging. */
bool writable(TagLib::File *f)
{
    return f && f->isValid() && !dynamic_cast<TagLib::Mod::File *>(f) &&
           !dynamic_cast<TagLib::S3M::File *>(f) && !dynamic_cast<TagLib::IT::File *>(f) &&
           !dynamic_cast<TagLib::XM::File *>(f) && !dynamic_cast<TagLib::Shorten::File *>(f);
}

void splitTotal(const std::string &s, std::string *n, std::string *total)
{
    const size_t at = s.find('/');
    *n = trim(s.substr(0, at));
    if (at != std::string::npos) *total = trim(s.substr(at + 1));
}

std::string first(const TagLib::PropertyMap &m, const char *key)
{
    const auto it = m.find(key);
    return it == m.end() || it->second.isEmpty() ? "" : it->second.front().to8Bit(true);
}

/* ------------------------------------------------------------------ *
 * Lyrics
 * ------------------------------------------------------------------ */

/* Files come with all three kinds of line ending. */
std::string unixLines(const std::string &s)
{
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '\r') o += s[i];
        else if (i + 1 == s.size() || s[i + 1] != '\n') o += '\n';
    }
    return o;
}

bool isLyricsKey(const TagLib::String &k)
{
    return k == "LYRICS" || k == "UNSYNCEDLYRICS" || k == "UNSYNCED LYRICS" || k.startsWith("LYRICS:");
}

/* The name the lyrics are under: everybody's first, then the one foobar2000
 * and MusicBee use, then ID3's "LYRICS:whatever they were described as". */
TagLib::String lyricsKey(const TagLib::PropertyMap &m)
{
    for (const char *k : {"LYRICS", "UNSYNCEDLYRICS", "UNSYNCED LYRICS"})
        if (!trim(first(m, k)).empty()) return k;
    for (const auto &p : m)
        if (isLyricsKey(p.first) && !p.second.isEmpty()) return p.first;
    return "LYRICS";
}

void eraseLyrics(TagLib::PropertyMap *m)
{
    std::vector<TagLib::String> gone;
    for (const auto &p : *m)
        if (isLyricsKey(p.first)) gone.push_back(p.first);
    for (const auto &k : gone) m->erase(k);
}

/* ID3 can hold lyrics once per language, and TagLib's property map cannot: it
 * turns two of them into something no player looks for, on an edit to the
 * title. So in ID3 they go round the map, frame by frame. */
struct Lyric { TagLib::ByteVector lang; TagLib::String desc, text; };

std::vector<Lyric> id3Lyrics(TagLib::File *f)
{
    std::vector<Lyric> out;
    TagLib::ID3v2::Tag *t = nullptr;
    id3Version(f, &t);
    if (!t) return out;
    for (const auto *fr : t->frameList("USLT"))
        if (auto *u = dynamic_cast<const TagLib::ID3v2::UnsynchronizedLyricsFrame *>(fr))
            out.push_back({u->language(), u->description(), u->text()});
    return out;
}

/* The one that is shown: the first with words in it. */
int shownLyric(const std::vector<Lyric> &l)
{
    for (size_t i = 0; i < l.size(); i++)
        if (!trim(l[i].text.to8Bit(true)).empty()) return (int)i;
    return -1;
}

/* Everything about lyrics that a save does, in place of r.setProperties(m). */
void setProperties(TagLib::FileRef &r, TagLib::PropertyMap m, std::vector<Lyric> had,
                   const std::string &before, const std::string &after)
{
    const std::string text = trim(after);
    const bool edited = before != after;
    if (edited && text.empty()) { eraseLyrics(&m); had.clear(); }

    if (!id3Version(r.file())) {
        if (edited && !text.empty()) m.replace(lyricsKey(m), TagLib::StringList(ts(text)));
        r.setProperties(m);
        return;
    }
    if (edited && !text.empty()) {
        const int at = shownLyric(had);
        /* A language is compulsory, and nobody was asked for one. "eng" is what
         * other taggers write, and some players show nothing else. */
        if (at < 0) had.push_back({"eng", TagLib::String(), ts(text)});
        else had[at].text = ts(text);
    }
    if (!had.empty()) eraseLyrics(&m);
    r.setProperties(m);
    TagLib::ID3v2::Tag *t = nullptr;
    id3Version(r.file(), &t);
    if (!t || had.empty()) return;
    t->removeFrames("USLT");
    for (const Lyric &l : had) {
        auto *u = new TagLib::ID3v2::UnsynchronizedLyricsFrame(TagLib::String::UTF8);
        u->setLanguage(l.lang);
        u->setDescription(l.desc);
        u->setText(l.text);
        t->addFrame(u);
    }
}

void fromProperties(const TagLib::PropertyMap &m, Tags *t)
{
    t->f[F_LYRICS] = unixLines(first(m, lyricsKey(m).toCString(true)));
    for (int i = 0; i < F_COUNT; i++) {
        if (!KEY[i]) continue;
        const auto it = m.find(KEY[i]);
        if (it == m.end() || it->second.isEmpty()) continue;
        t->f[i] = isList(i) ? it->second.toString("; ").to8Bit(true)
                            : it->second.front().to8Bit(true);
    }
    for (int i : {F_TRACK, F_DISC}) {
        const std::string whole = t->f[i];
        splitTotal(whole, &t->f[i], &t->f[i + 1]);
    }
    for (const char *k : {"TRACKTOTAL", "TOTALTRACKS"})
        if (t->f[F_TRACKS].empty()) t->f[F_TRACKS] = trim(first(m, k));
    for (const char *k : {"DISCTOTAL", "TOTALDISCS"})
        if (t->f[F_DISCS].empty()) t->f[F_DISCS] = trim(first(m, k));
}

void setOrErase(TagLib::PropertyMap *m, const char *key, const std::string &v)
{
    if (v.empty()) m->erase(key);
    else m->replace(key, TagLib::StringList(ts(v)));
}

/* Only the fields that changed. A value nobody edited is left alone, however
 * oddly it was written, because rewriting it is how information gets lost. */
void applyFields(TagLib::PropertyMap *m, const Tags &before, const Tags &after, Shape shape)
{
    for (int i = 0; i < F_COUNT; i++) {
        if (!KEY[i] || i == F_TRACK || i == F_DISC || before.f[i] == after.f[i]) continue;
        if (!isList(i) || shape.joined || (shape.oneArtist && i == F_ARTIST)) { setOrErase(m, KEY[i], trim(after.f[i])); continue; }
        TagLib::StringList l;
        size_t at = 0;
        const std::string &s = after.f[i];
        while (at <= s.size()) {
            size_t end = s.find(';', at);
            if (end == std::string::npos) end = s.size();
            const std::string one = trim(s.substr(at, end - at));
            if (!one.empty()) l.append(ts(one));
            at = end + 1;
        }
        if (l.isEmpty()) m->erase(KEY[i]);
        else m->replace(KEY[i], l);
    }
    for (int i : {F_TRACK, F_DISC}) {
        if (before.f[i] == after.f[i] && before.f[i + 1] == after.f[i + 1]) continue;
        const std::string n = trim(after.f[i]), total = trim(after.f[i + 1]);
        const char *a = i == F_TRACK ? "TRACKTOTAL" : "DISCTOTAL";
        const char *b = i == F_TRACK ? "TOTALTRACKS" : "TOTALDISCS";
        m->erase(a);
        m->erase(b);
        if (shape.vorbis) {
            setOrErase(m, KEY[i], n);
            setOrErase(m, a, total);
        } else {
            setOrErase(m, KEY[i], total.empty() ? n : (n.empty() ? "0" : n) + "/" + total);
        }
    }
}

using Pictures = TagLib::List<TagLib::VariantMap>;

/* Which of a file's pictures is the cover: the one that says so, or failing
 * that the first. -1 for none. */
int coverIndex(const Pictures &l)
{
    int i = 0;
    for (const auto &p : l) {
        if (p.value("pictureType").value<TagLib::String>() == "Front Cover") return i;
        i++;
    }
    return l.isEmpty() ? -1 : 0;
}

/* The other pictures - back covers, booklets - stay where they are. */
Pictures withCover(const Pictures &had, const CoverPtr &cover)
{
    Pictures out;
    TagLib::VariantMap mine;
    if (cover) {
        mine["data"] = TagLib::ByteVector((const char *)cover->bytes.data(),
                                          (unsigned)cover->bytes.size());
        mine["mimeType"] = ts(cover->mime);
        mine["pictureType"] = TagLib::String("Front Cover");
        mine["description"] = TagLib::String();
        mine["width"] = cover->w;
        mine["height"] = cover->h;
        out.append(mine);
    }
    const int skip = coverIndex(had);
    int i = 0;
    for (const auto &p : had)
        if (i++ != skip) out.append(p);
    return out;
}

/* An old ID3v1 or APE tag is kept in step but never added. */
bool saveRef(TagLib::FileRef &r)
{
    using namespace TagLib;
    const ID3v2::Version v = id3Version(r.file()) == 4 ? ID3v2::v4 : ID3v2::v3;
    if (auto *f = dynamic_cast<MPEG::File *>(r.file())) {
        int kinds = MPEG::File::ID3v2;
        if (f->hasID3v1Tag()) kinds |= MPEG::File::ID3v1;
        if (f->hasAPETag()) {
            kinds |= MPEG::File::APE;
            if (f->ID3v2Tag()) f->APETag()->setProperties(f->ID3v2Tag()->properties());
        }
        return f->save(kinds, TagLib::File::StripNone, v, TagLib::File::DoNotDuplicate);
    }
    if (auto *f = dynamic_cast<RIFF::WAV::File *>(r.file()))
        return f->save(RIFF::WAV::File::AllTags, TagLib::File::StripNone, v);
    if (auto *f = dynamic_cast<RIFF::AIFF::File *>(r.file()))
        return f->save(v);
    return r.save();
}

/* A date in ID3v2.3 is a year and a day-month, so "2003-05" comes back as
 * "2003". That and the like are what this list is for. */
void compare(const Tags &want, const Tags &got, std::vector<std::string> *lost)
{
    if (!lost) return;
    for (int i = 0; i < F_COUNT; i++) {
        std::string a = trim(want.f[i]), b = trim(got.f[i]);
        if (isList(i)) {   /* "a;b" and "a; b" are the same list */
            for (std::string *s : {&a, &b}) {
                std::string o;
                for (size_t k = 0; k < s->size(); k++)
                    if (!((*s)[k] == ' ' && k && (*s)[k - 1] == ';')) o += (*s)[k];
                while (!o.empty() && o.back() == ';') o.pop_back();
                *s = o;
            }
        }
        if (a != b && !((i == F_TRACK || i == F_DISC) && a.empty() && b == "0"))
            lost->push_back(fieldName(i));
    }
    if (!want.cover != !got.cover) lost->push_back("cover art");
}

std::string codecLabel(const AVCodecParameters *p)
{
    switch (p->codec_id) {
    case AV_CODEC_ID_MP3: return "MP3";
    case AV_CODEC_ID_AAC: return "AAC";
    case AV_CODEC_ID_ALAC: return "Apple Lossless";
    case AV_CODEC_ID_FLAC: return "FLAC";
    case AV_CODEC_ID_VORBIS: return "Vorbis";
    case AV_CODEC_ID_OPUS: return "Opus";
    case AV_CODEC_ID_WAVPACK: return "WavPack";
    case AV_CODEC_ID_APE: return "Monkey's Audio";
    default: break;
    }
    const std::string n = avcodec_get_name(p->codec_id);
    if (n.compare(0, 4, "pcm_") == 0) return "PCM";
    if (n.compare(0, 4, "dsd_") == 0) return "DSD";
    if (n.compare(0, 3, "wma") == 0) return "WMA";
    return n;
}

/* For containers TagLib has never heard of. Good enough to carry a title and
 * a cover across a conversion. */
void tagsFromAv(const AVFormatContext *fmt, const AVStream *audio, Tags *t)
{
    static const struct { const char *key; int f; } map[] = {
        {"title", F_TITLE}, {"artist", F_ARTIST}, {"album", F_ALBUM},
        {"album_artist", F_ALBUMARTIST}, {"track", F_TRACK}, {"disc", F_DISC},
        {"date", F_DATE}, {"genre", F_GENRE}, {"composer", F_COMPOSER}, {"comment", F_COMMENT},
        {"lyrics", F_LYRICS}};
    for (const AVDictionary *d : {(const AVDictionary *)fmt->metadata,
                                  (const AVDictionary *)audio->metadata})
        for (const auto &m : map)
            if (const AVDictionaryEntry *e = av_dict_get(d, m.key, nullptr, 0))
                if (t->f[m.f].empty()) t->f[m.f] = trim(e->value);
    for (int i : {F_TRACK, F_DISC}) {
        const std::string whole = t->f[i];
        splitTotal(whole, &t->f[i], &t->f[i + 1]);
    }
    for (unsigned i = 0; i < fmt->nb_streams && !t->cover; i++) {
        const AVStream *s = fmt->streams[i];
        if (!(s->disposition & AV_DISPOSITION_ATTACHED_PIC) || !s->attached_pic.size) continue;
        t->cover = existingCover({s->attached_pic.data, s->attached_pic.data + s->attached_pic.size}, "");
    }
}

void fromFile(const TagLib::FileRef &r, Tags *t)
{
    fromProperties(r.properties(), t);
    const std::vector<Lyric> l = id3Lyrics(r.file());
    const int shown = shownLyric(l);
    if (shown >= 0) t->f[F_LYRICS] = unixLines(l[shown].text.to8Bit(true));
    const Pictures pics = r.complexProperties("PICTURE");
    const int at = coverIndex(pics);
    if (at >= 0) {
        const TagLib::VariantMap m = pics[at];
        const TagLib::ByteVector b = m.value("data").value<TagLib::ByteVector>();
        t->cover = existingCover({(const uint8_t *)b.data(), (const uint8_t *)b.data() + b.size()},
                                 m.value("mimeType").value<TagLib::String>().to8Bit(true));
    }
}

/* Opens the file, so it must not already be open here: TagLib asks for write
 * access, and Windows will not let the same file be opened twice that way. */
bool readBack(const std::string &p, Tags *t)
{
    TagLib::FileRef r = openRef(p, false);
    if (r.isNull() || !r.file()->isValid()) return false;
    fromFile(r, t);
    return true;
}

} /* namespace */

const char *fieldName(int f)
{
    static const char *n[F_COUNT] = {"title", "artist", "album", "album artist", "track", "track total",
                                     "disc", "disc total", "date", "genre", "composer", "comment", "lyrics"};
    return f >= 0 && f < F_COUNT ? n[f] : "";
}

bool readTrack(const std::string &p, AudioInfo *info, Tags *tags, std::string *err)
{
    *info = AudioInfo();
    *tags = Tags();

    std::error_code ec;
    if (!fs::is_regular_file(path(p), ec)) {
        *err = fileName(p) + (fs::is_directory(path(p), ec) ? " is a folder" : " is not there");
        return false;
    }

    AVFormatContext *c = nullptr;
    int rc = avformat_open_input(&c, p.c_str(), nullptr, nullptr);
    if (rc < 0) { *err = "cannot open " + fileName(p) + ": " + avError(rc); return false; }
    Av<AVFormatContext> fmt(c);
    avformat_find_stream_info(c, nullptr);
    const int as = av_find_best_stream(c, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (as < 0) { *err = "there is no sound in " + fileName(p); return false; }

    const AVStream *st = c->streams[as];
    const AVCodecParameters *par = st->codecpar;
    info->codec = avcodec_get_name(par->codec_id);
    info->codecLabel = codecLabel(par);
    info->rate = par->sample_rate;
    info->channels = par->ch_layout.nb_channels;
    const AVCodecDescriptor *d = avcodec_descriptor_get(par->codec_id);
    info->lossless = d && (d->props & AV_CODEC_PROP_LOSSLESS) &&
                     !((d->props & AV_CODEC_PROP_LOSSY) && par->codec_id != AV_CODEC_ID_WAVPACK);
    if (info->lossless)
        info->bits = par->bits_per_raw_sample ? par->bits_per_raw_sample
                                              : av_get_bits_per_sample(par->codec_id);
    info->kbps = (int)((par->bit_rate ? par->bit_rate : c->bit_rate) / 1000);
    if (st->duration != AV_NOPTS_VALUE) info->seconds = st->duration * av_q2d(st->time_base);
    else if (c->duration != AV_NOPTS_VALUE) info->seconds = (double)c->duration / AV_TIME_BASE;

    TagLib::FileRef r = openRef(p, false);
    if (!r.isNull() && r.file()->isValid()) {
        info->taggable = writable(r.file());
        fromFile(r, tags);
    } else {
        tagsFromAv(c, st, tags);
    }
    return true;
}

bool saveTags(const std::string &p, const Tags &before, const Tags &after,
              std::vector<std::string> *lost, std::string *err)
{
    std::error_code ec;
    TempFile tmp(tempBeside(p));
    fs::copy_file(path(p), path(tmp.path), ec);
    if (ec) { *err = "cannot make a copy to work on: " + ec.message(); return false; }

    {
        TagLib::FileRef r = openRef(tmp.path, false);
        if (r.isNull() || !writable(r.file())) { *err = "tags cannot be written to that kind of file"; return false; }
        if (r.file()->readOnly()) { *err = fileName(p) + " is read-only"; return false; }

        TagLib::PropertyMap m = r.properties();
        applyFields(&m, before, after, shapeOf(r.file()));
        setProperties(r, m, id3Lyrics(r.file()), before.f[F_LYRICS], after.f[F_LYRICS]);
        if (before.cover != after.cover)
            r.setComplexProperties("PICTURE", withCover(r.complexProperties("PICTURE"), after.cover));
        if (!saveRef(r)) { *err = "the tags would not write - is the disk full?"; return false; }
    }

    Tags got;
    if (!readBack(tmp.path, &got)) {
        *err = "the result did not read back, so " + fileName(p) + " was left alone";
        return false;
    }
    compare(after, got, lost);
    if (!replaceFile(tmp.path, p, err)) return false;
    tmp.keep = true;
    return true;
}

bool tagNewFile(const std::string &p, const std::string &source, const Tags &after,
                std::vector<std::string> *lost, std::string *err)
{
    TagLib::PropertyMap m;
    Pictures pics;
    std::vector<Lyric> lyrics;
    Tags before;
    {
        TagLib::FileRef s = openRef(source, false);
        if (!s.isNull() && s.file()->isValid()) {
            m = s.properties();
            pics = s.complexProperties("PICTURE");
            lyrics = id3Lyrics(s.file());
            /* Said by the encoder about the old file, and no longer true. */
            for (const char *k : {"ENCODER", "ENCODEDBY", "ENCODING", "ENCODERSETTINGS", "LENGTH"})
                m.erase(k);
        }
    }
    {
        TagLib::FileRef r = openRef(p, false);
        if (r.isNull() || !writable(r.file())) { *err = "the new file cannot hold tags"; return false; }
        /* Totals and lists have to be moved into the shape the new format uses,
         * so those are rewritten whether or not anyone edited them. */
        fromProperties(m, &before);
        for (int i : {F_TRACK, F_DISC})
            if (!after.f[i].empty() || !after.f[i + 1].empty()) before.f[i] = "\x01";
        for (int i = 0; i < F_COUNT; i++)
            if (isList(i) && after.f[i].find(';') != std::string::npos) before.f[i] = "\x01";
        applyFields(&m, before, after, shapeOf(r.file()));
        /* Under their usual name, whatever they were called before. */
        eraseLyrics(&m);
        setProperties(r, m, lyrics, "\x01", after.f[F_LYRICS]);
        const Pictures want = withCover(pics, after.cover);
        if (!want.isEmpty()) r.setComplexProperties("PICTURE", want);
        if (!saveRef(r)) { *err = "the tags would not write - is the disk full?"; return false; }
    }
    Tags got;
    if (!readBack(p, &got)) { *err = "the new file did not read back"; return false; }
    compare(after, got, lost);
    return true;
}

} /* namespace tg */
