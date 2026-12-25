#include "tg_album.h"

#include "tg_file.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <set>
#include <thread>

namespace fs = std::filesystem;

namespace tg {

namespace {

bool digit(char c) { return c >= '0' && c <= '9'; }
char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

/* Kinds of file worth opening because they are in the folder. Films are not:
 * they open when asked for by name. */
bool isSong(const std::string &name)
{
    static const std::set<std::string> kinds = {
        "mp3", "m4a", "m4b", "mp4", "aac", "flac", "ogg", "oga", "opus", "wav", "aif", "aiff", "wma",
        "wv", "ape", "mpc", "tta", "spx", "mka", "au", "caf", "ac3", "dts", "amr", "dsf", "dff",
        "alac", "voc", "w64"};
    return !name.empty() && name[0] != '.' && kinds.count(fileExt(name));
}

/* CD1, cd 2, Disc 1, Disk-3, "Disc 1 - Live". */
bool isDisc(const std::string &name)
{
    std::string s;
    for (char c : name) s += lower(c);
    for (const char *w : {"cd", "disc", "disk"}) {
        const std::string word = w;
        if (s.compare(0, word.size(), word) != 0) continue;
        size_t i = word.size();
        while (i < s.size() && (s[i] == ' ' || s[i] == '-' || s[i] == '_' || s[i] == '.')) i++;
        if (i < s.size() && digit(s[i])) return true;
    }
    return false;
}

/* A whole number, or -1. */
int number(const std::string &s)
{
    if (s.empty() || s.size() > 6 || !std::all_of(s.begin(), s.end(), digit)) return -1;
    return std::atoi(s.c_str());
}

/* Twelve songs with the same picture in them have one picture, not twelve:
 * less memory, and the pointers being equal is how "the same" is known. */
void shareCovers(std::vector<Track> *songs)
{
    std::multimap<size_t, CoverPtr> seen;
    auto shared = [&](const CoverPtr &c) {
        if (!c) return c;
        const auto r = seen.equal_range(c->bytes.size());
        for (auto i = r.first; i != r.second; ++i)
            if (i->second == c || (!c->whole && i->second->bytes == c->bytes)) return i->second;
        if (!c->whole) seen.emplace(c->bytes.size(), c);
        return c;
    };
    for (Track &t : *songs) {
        const bool same = t.now.cover == t.disk.cover;
        t.disk.cover = shared(t.disk.cover);
        if (same) t.now.cover = t.disk.cover;
    }
}

} /* namespace */

bool naturalLess(const std::string &a, const std::string &b)
{
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (digit(a[i]) && digit(b[j])) {
            while (i < a.size() && a[i] == '0') i++;
            while (j < b.size() && b[j] == '0') j++;
            size_t x = i, y = j;
            while (x < a.size() && digit(a[x])) x++;
            while (y < b.size() && digit(b[y])) y++;
            if (x - i != y - j) return x - i < y - j;
            const int c = a.compare(i, x - i, b, j, y - j);
            if (c) return c < 0;
            i = x;
            j = y;
            continue;
        }
        const unsigned char p = (unsigned char)lower(a[i]), q = (unsigned char)lower(b[j]);
        if (p != q) return p < q;
        i++;
        j++;
    }
    if ((i < a.size()) != (j < b.size())) return j < b.size();
    return a < b;
}

std::vector<std::string> songsIn(const std::string &dir, std::string *err)
{
    std::vector<std::string> songs, discs, out;
    bool folders = false;
    auto look = [&](const std::string &d, bool top) {
        std::error_code ec;
        std::vector<std::string> found;
        fs::directory_iterator it(path(d), ec), end;
        if (ec) { if (top) *err = "cannot look in " + fileName(d) + ": " + ec.message(); return found; }
        for (; it != end; it.increment(ec)) {
            if (ec) break;
            std::error_code e2;
            const std::string p = utf8(it->path()), name = fileName(p);
            if (it->is_directory(e2)) {
                if (top && name[0] != '.') { folders = true; if (isDisc(name)) discs.push_back(p); }
            } else if (isSong(name) && it->is_regular_file(e2)) {
                found.push_back(p);
            }
        }
        std::sort(found.begin(), found.end(), naturalLess);
        return found;
    };
    err->clear();
    out = look(dir, true);
    std::sort(discs.begin(), discs.end(), naturalLess);
    for (const std::string &d : discs)
        for (const std::string &p : look(d, false)) out.push_back(p);
    if (out.empty() && err->empty()) {
        const std::string n = fileName(dir);
        *err = "There are no songs in " + (n.empty() ? dir : n) + "." +
               (folders ? " There are folders in it; open one of those." : "");
    }
    return out;
}

std::vector<Track> readTracks(const std::vector<std::string> &paths, Batch *b,
                              std::vector<std::string> *skipped)
{
    std::vector<Track> out;
    b->total = (int)paths.size();
    b->at = 0;
    /* Several at once, since most of it is working out the length. In handfuls,
     * so a big folder does not hold every copy of its pictures. */
    const size_t handful = 64;
    const unsigned hands = std::max(1u, std::min(8u, std::thread::hardware_concurrency()));
    for (size_t from = 0; from < paths.size() && !b->one.cancel; from += handful) {
        struct Got { Track t; std::string err; bool ok = false; };
        std::vector<Got> got(std::min(handful, paths.size() - from));
        std::atomic<size_t> next{0};
        auto work = [&] {
            for (size_t i; (i = next++) < got.size() && !b->one.cancel; b->at++) {
                Got &g = got[i];
                g.t.path = paths[from + i];
                try { g.ok = readTrack(g.t.path, &g.t.info, &g.t.disk, &g.err); }
                catch (const std::exception &e) { g.err = fileName(g.t.path) + ": " + e.what(); }
                g.t.now = g.t.disk;
            }
        };
        std::vector<std::thread> crew;
        for (unsigned k = 1; k < hands && k < got.size(); k++) crew.emplace_back(work);
        work();
        for (std::thread &t : crew) t.join();
        if (b->one.cancel) break;
        for (Got &g : got) {
            if (g.ok) out.push_back(std::move(g.t));
            else skipped->push_back(g.err);
        }
        shareCovers(&out);
    }

    /* By number, but only if that settles it: with two number ones, or a song
     * without one, the file names know better. */
    std::set<std::pair<int, int>> seen;
    auto at = [](const Track &t) {
        return std::make_pair(std::max(0, number(t.disk.f[F_DISC])), number(t.disk.f[F_TRACK]));
    };
    for (const Track &t : out)
        if (at(t).second < 1 || !seen.insert(at(t)).second) return out;
    std::stable_sort(out.begin(), out.end(), [&](const Track &x, const Track &y) { return at(x) < at(y); });
    return out;
}

void writeTracks(const std::vector<Track> &songs, std::vector<Item> *items, int format, int quality, Batch *b)
{
    b->total = (int)items->size();
    int n = 0;
    for (Item &it : *items) {
        b->at = n++;
        b->one.frac = 0;
        if (b->one.cancel) { it.err = "cancelled"; continue; }
        const Track &t = songs[it.song];
        if (format < 0) {
            it.dst = t.path;
            it.ok = saveTags(t.path, t.disk, t.now, &it.lost, &it.err);
        } else {
            if (it.dst.empty()) {
                const FormatInfo &f = formatInfo(format);
                const fs::path dir = path(fileDir(t.path)) / path(f.label);
                std::error_code ec;
                fs::create_directories(dir, ec);
                if (ec) { it.err = "cannot make the folder " + utf8(dir) + ": " + ec.message(); continue; }
                it.dst = freePath(utf8(dir / path(fileStem(t.path) + "." + f.ext)));
            }
            it.ok = convert(t.path, it.dst, format, quality, t.now, &b->one, &it.lost, &it.err);
        }
        if (!it.ok) continue;
        it.after.path = it.dst;
        it.ok = readTrack(it.dst, &it.after.info, &it.after.disk, &it.err);
        it.after.now = it.after.disk;
    }
}

/* ------------------------------------------------------------------ *
 * The album
 * ------------------------------------------------------------------ */

void Album::set(std::vector<Track> songs)
{
    m_songs = std::move(songs);
    m_on.assign(m_songs.size(), 1);
    m_undo.clear();
    m_redo.clear();
    m_what = 0;
    refresh();
}

void Album::saved(const std::vector<Item> &items)
{
    bool any = false;
    for (const Item &i : items)
        if (i.ok) { m_songs[i.song] = i.after; any = true; }
    if (!any) return;
    shareCovers(&m_songs);
    m_undo.clear();
    m_redo.clear();
    m_what = 0;
    refresh();
}

void Album::selectAll()
{
    m_on.assign(m_songs.size(), 1);
    m_what = 0;
    refresh();
}

void Album::select(int from, int to)
{
    if (from > to) std::swap(from, to);
    for (int i = 0; i < size(); i++) m_on[i] = i >= from && i <= to;
    m_what = 0;
    refresh();
}

void Album::toggle(int i)
{
    if (m_on[i] && m_count == 1) return;
    m_on[i] = !m_on[i];
    m_what = 0;
    refresh();
}

std::vector<int> Album::chosen() const
{
    std::vector<int> v;
    for (int i = 0; i < size(); i++)
        if (m_on[i]) v.push_back(i);
    return v;
}

void Album::change(const std::vector<int> &which, const std::function<void(Tags &, int)> &fn, int what, double when)
{
    if (which.empty()) return;
    if (!what || what != m_what || when - m_when > 1.5) {
        Step was;
        for (int i : which) was.emplace_back(i, m_songs[i].now);
        m_undo.push_back(std::move(was));
        /* Two hundred steps, or fewer when each is a whole shelf of songs. */
        size_t held = 0;
        for (const Step &s : m_undo) held += s.size();
        while (m_undo.size() > 1 && (m_undo.size() > 200 || held > 20000)) {
            held -= m_undo.front().size();
            m_undo.erase(m_undo.begin());
        }
    }
    m_redo.clear();
    m_what = what;
    m_when = when;
    int n = 0;
    for (int i : which) fn(m_songs[i].now, n++);
    refresh();
}

void Album::setField(int f, const std::string &v, int what, double when)
{
    change(chosen(), [&](Tags &t, int) { t.f[f] = v; }, what, when);
}

void Album::setCover(const CoverPtr &c)
{
    if (!m_coversDiffer && m_view.cover == c) return;
    change(chosen(), [&](Tags &t, int) { t.cover = c; });
}

void Album::number()
{
    const std::string n = std::to_string(m_count);
    change(chosen(), [&](Tags &t, int i) { t.f[F_TRACK] = std::to_string(i + 1); t.f[F_TRACKS] = n; });
}

void Album::revert()
{
    std::vector<int> v;
    for (int i = 0; i < size(); i++)
        if (m_songs[i].dirty()) v.push_back(i);
    change(v, [&](Tags &t, int i) { t = m_songs[v[i]].disk; });
}

int Album::step(std::vector<Step> &from, std::vector<Step> &to)
{
    if (from.empty()) return 0;
    Step s = std::move(from.back());
    from.pop_back();
    bool words = false, fields = false;
    m_on.assign(m_songs.size(), 0);
    for (auto &p : s) {
        Tags &now = m_songs[p.first].now;
        for (int f = 0; f < F_COUNT; f++)
            if (now.f[f] != p.second.f[f]) (f == F_LYRICS ? words : fields) = true;
        std::swap(now, p.second);
        m_on[p.first] = 1;
    }
    to.push_back(std::move(s));
    m_what = 0;
    refresh();
    return words ? -1 : fields;
}

void Album::refresh()
{
    m_view = Tags();
    m_count = m_dirty = 0;
    m_first = 0;
    m_coversDiffer = false;
    for (int f = 0; f < F_COUNT; f++) {
        m_various[f] = m_changed[f] = false;
        m_variety[f].clear();
    }
    for (int i = 0; i < size(); i++) {
        const Track &t = m_songs[i];
        if (t.dirty()) m_dirty++;
        if (!m_on[i]) continue;
        if (!m_count++) { m_first = i; m_view = t.now; }
        if (t.now.cover != m_view.cover) m_coversDiffer = true;
        for (int f = 0; f < F_COUNT; f++) {
            m_changed[f] |= t.now.f[f] != t.disk.f[f];
            m_various[f] |= t.now.f[f] != m_view.f[f];
        }
    }
    if (m_coversDiffer) m_view.cover = nullptr;
    for (int f = 0; f < F_COUNT; f++) {
        if (!m_various[f]) continue;
        m_view.f[f].clear();
        if (f == F_LYRICS) continue;
        std::vector<std::string> seen;
        for (int i = 0; i < size() && seen.size() < 8; i++) {
            const std::string &v = m_songs[i].now.f[f];
            if (m_on[i] && std::find(seen.begin(), seen.end(), v) == seen.end()) seen.push_back(v);
        }
        for (const std::string &v : seen) m_variety[f] += (m_variety[f].empty() ? "" : ", ") + (v.empty() ? "(none)" : v);
    }
}

} /* namespace tg */
