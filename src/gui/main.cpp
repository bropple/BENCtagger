/*
 * BENCtagger - the window
 *
 *   +--------------------------------------------------+
 *   | toolbar                              name   SAVE |
 *   +----------------+---------------------------------+
 *   | cover art      | title                           |
 *   |                | artist, album ...               |
 *   | facts          | comment            (or: lyrics) |
 *   +----------------+---------------------------------+
 *   | save as: AS IS  MP3  M4A  ...            S. Tarr |
 *   +--------------------------------------------------+
 *   | status                                           |
 *   +--------------------------------------------------+
 *
 * With a folder open the left side is the list of songs, and the cover small
 * under it. Whatever is typed goes on the songs that are selected, which to
 * begin with is all of them. Nothing is written until SAVE.
 */

#include "tg_album.h"
#include "tg_convert.h"
#include "tg_embed.h"
#include "tg_file.h"
#include "tg_filedlg.h"
#include "tg_gui.h"
#include "tg_tags.h"
#include "tg_version.h"

extern "C" {
#include <libavutil/log.h>
}

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace tg;

namespace {

enum { TOOLBAR_H = 38, STATUS_H = 22, LEFT_W = 300, SAVE_H = 96, WIN_W = 900, WIN_H = 620 };

const char *AUDIO_EXTS =
    "mp3 m4a m4b mp4 aac flac ogg oga opus wav aif aiff wma wv ape mpc tta spx mka webm "
    "au caf ac3 dts amr dsf dff alac mov mkv 3gp voc w64";
const char *IMAGE_EXTS = "jpg jpeg png webp heic heif avif gif bmp tif tiff svg jxl tga jp2 ico psd";

/* ------------------------------------------------------------------ *
 * How long starting took. See benco-desktop-app-conventions, section 2:
 * printed as each phase is reached, so a start that hangs says where.
 * ------------------------------------------------------------------ */

using Clock = std::chrono::steady_clock;
Clock::time_point g_t0;
bool g_timing = false;
FILE *g_log = nullptr;

void emit(const char *fmt, ...)
{
    if (!g_timing) return;
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - g_t0).count();
    for (FILE *f : {stdout, g_log})
        if (f) { fprintf(f, "  %8.1f ms  %s\n", ms, b); fflush(f); }
}

void traceHook(int level, const char *text, va_list args)
{
    char b[512];
    vsnprintf(b, sizeof b, text, args);
    if (g_timing) emit("raylib: %s", b);
    else if (level >= LOG_WARNING) fprintf(stderr, "raylib: %s\n", b);
}

/* ------------------------------------------------------------------ *
 * State
 * ------------------------------------------------------------------ */

/* Reading a folder, saving and converting happen on a thread of their own. It
 * gets copies of everything and the window reads nothing but the progress
 * until `done`. */
enum Kind { J_READ, J_SAVE, J_CONVERT };
struct Job {
    std::thread th;
    Batch b;
    std::atomic<bool> done{false};
    Kind kind = J_READ;
    std::vector<std::string> paths, skipped;    /* reading */
    std::string name, picture;
    std::vector<Track> songs;
    std::vector<Item> items;                    /* writing */
    std::string label;
};

enum Modal { M_NONE, M_CONFIRM, M_ABOUT, M_CROP };
enum Mood { MOOD_LEVEL, MOOD_HAPPY, MOOD_SORRY, MOOD_BUSY };

struct App {
    tg_ui ui;
    Album al;
    std::string name;               /* the folder's, when there is one       */
    int anchor = 0;                 /* where shift-click selects from        */
    float listScroll = 0;
    bool listShow = false;          /* bring the selected song into view     */
    bool lyrics = false;            /* the lyrics are up, not the fields      */
    float lyricsScroll = 0;

    int format = -1;                /* -1 is the file itself                 */
    int quality = Q_GOOD;

    Texture2D tex{};
    CoverPtr shown;

    /* The crop window: the uncropped picture, and the square being chosen,
     * by its middle, in that picture's pixels. */
    Texture2D cropTex{};
    CoverPtr cropOf;
    double cropX = 0, cropY = 0, cropSide = 0;
    bool cropDrag = false;

    std::string status;
    double statusAt = -100;
    bool bad = false;
    Mood mood = MOOD_LEVEL;

    Modal modal = M_NONE;
    std::vector<std::string> pending;   /* open this once the question is settled */
    bool quitAfter = false, quit = false;
    int page = 0;
    float scroll = 0;
    std::vector<std::string> pageLines;
    int pageBuilt = -1;

    std::unique_ptr<Job> job;

    bool open() const { return !al.empty(); }
    bool many() const { return al.size() > 1; }
    bool dirty() const { return al.dirtyCount() > 0; }
    /* The one being edited, or the first of them. */
    const Track &song() const { return al.songs()[al.firstSelected()]; }
};

std::string fmtStr(const char *f, ...)
{
    char b[1024];
    va_list ap;
    va_start(ap, f);
    vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    return b;
}

void say(App &a, const std::string &s, Mood m = MOOD_LEVEL)
{
    a.status = s;
    a.statusAt = GetTime();
    a.bad = m == MOOD_SORRY;
    a.mood = m;
}

/* ------------------------------------------------------------------ *
 * Actions
 * ------------------------------------------------------------------ */

/* As much of the start of `s` as fits. */
std::string fit(const App &a, int size, const std::string &s, float w)
{
    if (tg_measure(&a.ui, size, s.c_str(), 0) <= w) return s;
    size_t n = s.size();
    std::string t;
    do {
        if (n) n--;
        while (n && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
        t = s.substr(0, n) + "...";
    } while (n && tg_measure(&a.ui, size, t.c_str(), 0) > w);
    return t;
}

std::string songs(int n) { return fmtStr("%d song%s", n, n == 1 ? "" : "s"); }

/* Everything that depends on which songs are open. */
void opened(App &a, std::vector<Track> tracks, const std::string &name)
{
    a.al.set(std::move(tracks));
    a.name = name;
    a.anchor = 0;
    a.listScroll = a.lyricsScroll = 0;
    a.ui.focus = 0;
    a.format = -1;
    const auto &v = a.al.songs();
    if (std::none_of(v.begin(), v.end(), [](const Track &t) { return t.info.taggable; })) {
        /* Nowhere to put a tag, so the useful thing is a file that has one. */
        const AudioInfo &info = v[0].info;
        a.format = info.lossless ? FMT_FLAC : FMT_M4A;
        for (int f = 0; f < FMT_COUNT; f++)
            if (isCopy(info, f)) a.format = f;
        while (a.format > 0 && !formatAvailable(a.format)) a.format--;
    }
    SetWindowTitle(((a.many() ? name : fileName(v[0].path)) + " - " TG_NAME).c_str());
}

void coverFrom(App &a, const std::string &file)
{
    std::string err;
    const CoverPtr c = makeCoverFromFile(file, &err);
    if (!c) { say(a, err, MOOD_SORRY); return; }
    a.al.setCover(c);
    std::string s = "cover from " + fileName(file);
    if (a.al.count() > 1) s += " on " + songs(a.al.count());
    if (!c->note.empty()) s += ": " + c->note;
    if (c->w != c->h) s += ". It is not square; click it to crop.";
    say(a, s);
}

bool hasExt(const std::string &p, const char *list)
{
    const std::string e = " " + fileExt(p) + " ";
    return (" " + std::string(list) + " ").find(e) != std::string::npos && e != "  ";
}

/* Songs, folders of them, and a picture to go on whatever they come to. */
void load(App &a, const std::vector<std::string> &files)
{
    std::vector<std::string> paths;
    std::string picture, name, err;
    for (const std::string &f : files) {
        std::error_code ec;
        if (std::filesystem::is_directory(path(f), ec)) {
            const std::vector<std::string> in = songsIn(f, &err);
            paths.insert(paths.end(), in.begin(), in.end());
            const std::string full = utf8(std::filesystem::absolute(path(f), ec).lexically_normal());
            name = fileName(full).empty() ? fileName(fileDir(full)) : fileName(full);
        } else if (hasExt(f, IMAGE_EXTS)) {
            picture = f;
        } else {
            paths.push_back(f);
        }
    }
    if (paths.empty()) { say(a, err, MOOD_SORRY); return; }

    if (paths.size() == 1) {
        Track t;
        t.path = paths[0];
        if (!readTrack(t.path, &t.info, &t.disk, &err)) { say(a, err, MOOD_SORRY); return; }
        t.now = t.disk;
        const bool can = t.info.taggable;
        opened(a, {t}, "");
        say(a, can ? "opened " + fileName(t.path)
                   : fileName(t.path) + " cannot hold tags. Convert it and the new file will.");
        if (!picture.empty()) coverFrom(a, picture);
        return;
    }
    if (name.empty()) {
        std::sort(paths.begin(), paths.end(), naturalLess);
        name = fileName(fileDir(paths[0]));
    }
    a.job = std::make_unique<Job>();
    Job *p = a.job.get();
    p->paths = paths;
    p->name = name;
    p->picture = picture;
    p->label = "Reading " + name;
    p->b.total = (int)paths.size();
    a.ui.focus = 0;
    p->th = std::thread([p] {
        try { p->songs = readTracks(p->paths, &p->b, &p->skipped); }
        catch (const std::exception &e) { p->songs.clear(); p->skipped.push_back(e.what()); }
        p->done = true;
    });
}

void requestOpen(App &a, const std::vector<std::string> &files)
{
    if (a.job) { say(a, "Still working. One moment."); return; }
    if (a.dirty()) { a.pending = files; a.quitAfter = false; a.modal = M_CONFIRM; a.ui.focus = 0; return; }
    load(a, files);
}

void dropped(App &a, const std::vector<std::string> &files)
{
    const bool pictures = std::all_of(files.begin(), files.end(), [](const std::string &f) { return hasExt(f, IMAGE_EXTS) && !DirectoryExists(f.c_str()); });
    if (files.empty()) return;
    if (!pictures) requestOpen(a, files);
    else if (!a.open()) say(a, "That is a picture. It needs a song to go on.", MOOD_SORRY);
    else if (!a.job) coverFrom(a, files.back());
}

std::string songDir(const App &a) { return a.open() ? fileDir(a.song().path) : ""; }

void openDialog(App &a, bool folder)
{
    char out[4096] = {0};
    const std::string dir = songDir(a);
    const char *from = dir.empty() ? "." : dir.c_str();
    const int rc = folder ? tg_folder_dialog(GetWindowHandle(), "Open a folder of songs", from, out, sizeof out)
                          : tg_open_dialog(GetWindowHandle(), "Open a song", from, "Audio", AUDIO_EXTS, 0, out, sizeof out);
    if (rc == TG_DLG_OK) requestOpen(a, {out});
    else if (rc == TG_DLG_UNAVAILABLE) say(a, "No file dialog here (install zenity or kdialog). Drop it on the window.", MOOD_SORRY);
}

void coverDialog(App &a)
{
    char out[4096] = {0};
    const std::string dir = songDir(a);
    const int rc = tg_open_dialog(GetWindowHandle(), "Choose a picture", dir.empty() ? "." : dir.c_str(),
                                  "Pictures", IMAGE_EXTS, 0, out, sizeof out);
    if (rc == TG_DLG_OK) coverFrom(a, out);
    else if (rc == TG_DLG_UNAVAILABLE) say(a, "No file dialog here (install zenity or kdialog). Drop the picture on the window.", MOOD_SORRY);
}

void exportCover(App &a)
{
    const CoverPtr c = a.al.view().cover;
    const char *ext = c->mime == "image/png" ? "png" : "jpg";
    const std::string stem = a.al.count() > 1 ? "cover" : fileStem(a.song().path);
    const std::string want = freePath(utf8(path(songDir(a)) / path(stem + "." + ext)));
    char out[4096] = {0};
    const int rc = tg_save_dialog(GetWindowHandle(), "Save the picture", want.c_str(), "Picture", ext, out, sizeof out);
    if (rc == TG_DLG_CANCELLED) return;
    std::string to = rc == TG_DLG_OK ? out : want, err;
    if (fileExt(to).empty()) to = freePath(to + "." + ext);
    if (writeFile(to, c->bytes, &err)) say(a, "saved " + fileName(to), MOOD_HAPPY);
    else say(a, err, MOOD_SORRY);
}

/* Saving is for every song that changed, selected or not; converting is for
 * the selected ones. */
std::vector<Item> toWrite(const App &a)
{
    std::vector<Item> v;
    for (int i = 0; i < a.al.size(); i++) {
        const Track &t = a.al.songs()[i];
        if (a.format >= 0 ? !a.al.selected(i) : !(t.info.taggable && t.dirty())) continue;
        v.emplace_back();
        v.back().song = i;
    }
    return v;
}

bool canSave(const App &a) { return a.open() && !a.job && !toWrite(a).empty(); }

/* Returns whether a job was started. */
bool save(App &a)
{
    if (!canSave(a)) {
        if (!a.open() || a.job) return false;
        if (a.dirty()) say(a, "These cannot hold tags. Convert them and the new files will.", MOOD_SORRY);
        else say(a, "Nothing has changed.");
        return false;
    }
    auto j = std::make_unique<Job>();
    j->kind = a.format >= 0 ? J_CONVERT : J_SAVE;
    j->items = toWrite(a);
    j->songs = a.al.songs();
    std::string what = j->items.size() > 1 ? songs((int)j->items.size()) : fileName(j->songs[j->items[0].song].path);
    if (j->kind == J_CONVERT) {
        const FormatInfo &f = formatInfo(a.format);
        if (!a.many()) {
            const std::string want = freePath(withExt(a.song().path, f.ext));
            char out[4096] = {0};
            const int rc = tg_save_dialog(GetWindowHandle(), "Save the new file", want.c_str(), f.label,
                                          f.ext, out, sizeof out);
            if (rc == TG_DLG_CANCELLED) return false;
            std::string &dst = j->items[0].dst;
            dst = rc == TG_DLG_OK ? out : want;
            /* The dialog only asked about replacing the name that was typed. */
            if (fileExt(dst) != f.ext) dst = freePath(dst + "." + f.ext);
        }
        j->label = "Converting " + what + " to " + f.label;
    } else {
        j->label = "Saving " + what;
    }
    j->b.total = (int)j->items.size();

    Job *p = j.get();
    const int format = a.format, quality = a.quality;
    j->th = std::thread([p, format, quality] {
        try {
            writeTracks(p->songs, &p->items, format, quality, &p->b);
        } catch (const std::exception &e) {
            for (Item &i : p->items)
                if (!i.ok && i.err.empty()) i.err = std::string("that went wrong: ") + e.what();
        }
        p->done = true;
    });
    a.job = std::move(j);
    a.ui.focus = 0;
    return true;
}

void finishReading(App &a, Job &j)
{
    if (j.b.one.cancel) { say(a, "cancelled"); return; }
    if (j.songs.empty()) { say(a, j.skipped.empty() ? "nothing to open" : j.skipped[0], MOOD_SORRY); return; }
    int deaf = 0;
    for (const Track &t : j.songs) deaf += !t.info.taggable;
    const int n = (int)j.songs.size();
    opened(a, std::move(j.songs), j.name);
    if (!j.picture.empty()) coverFrom(a, j.picture);
    else if (!j.skipped.empty())
        say(a, "opened " + songs(n) + fmtStr(". %d would not open: ", (int)j.skipped.size()) + j.skipped[0], MOOD_SORRY);
    else if (deaf)
        say(a, "opened " + songs(n) + fmtStr(". %d cannot hold tags; convert to give them some.", deaf));
    else
        say(a, "opened " + songs(n) + ". What you type goes on the selected ones.");
}

void finishJob(App &a)
{
    if (!a.job || !a.job->done) return;
    a.job->th.join();
    const std::unique_ptr<Job> j = std::move(a.job);
    if (j->kind == J_READ) { finishReading(a, *j); return; }

    int ok = 0, bad = 0;
    std::string err;
    std::vector<std::string> lost;
    for (const Item &i : j->items) {
        if (i.ok) ok++;
        else if (!bad++ || err == "cancelled") err = i.err;
        for (const std::string &l : i.lost)
            if (i.ok && std::find(lost.begin(), lost.end(), l) == lost.end()) lost.push_back(l);
    }
    const bool many = j->items.size() > 1, converting = j->kind == J_CONVERT;
    if (!converting) {
        a.al.saved(j->items);
    } else if (!bad) {
        std::vector<Track> made;
        for (Item &i : j->items) made.push_back(std::move(i.after));
        opened(a, std::move(made), a.name);
    }
    if (bad) {
        a.pending.clear();
        a.quitAfter = false;
        if (many) err = fmtStr("%d of %d done. ", ok, ok + bad) + err;
        say(a, err, j->b.one.cancel ? MOOD_LEVEL : MOOD_SORRY);
        return;
    }
    const std::string &dst = j->items[0].dst;
    std::string s = converting ? "converted to " : "saved ";
    s += !many ? fileName(dst) : converting ? fileName(fileDir(dst)) + ". These are the new ones, in a folder of that name." : songs(ok);
    if (!lost.empty()) {
        s += ". This format did not keep as given: ";
        for (size_t i = 0; i < lost.size(); i++) s += (i ? ", " : "") + lost[i];
    }
    say(a, s, MOOD_HAPPY);
    /* Not if some are still unsaved, being of a kind that cannot be. */
    const bool left = a.dirty();
    if (left && (a.quitAfter || !a.pending.empty())) say(a, fmtStr("%d cannot hold tags, so they are not saved. Convert them.", a.al.dirtyCount()), MOOD_SORRY);
    else if (a.quitAfter) a.quit = true;
    else if (!a.pending.empty()) load(a, a.pending);
    a.pending.clear();
    a.quitAfter = false;
}

/* Undo and redo, showing whichever side it happened on. */
void step(App &a, bool back)
{
    if (a.job || !(back ? a.al.canUndo() : a.al.canRedo())) return;
    const int what = back ? a.al.undo() : a.al.redo();
    if (what && (what < 0) != a.lyrics) { a.lyrics = what < 0; a.ui.focus = 0; }
    a.listShow = true;
}

/* ------------------------------------------------------------------ *
 * S. Tarr
 * ------------------------------------------------------------------ */

/* Still, except while something is being written, when the turn is how you
 * can tell that it is. The stripe is the expression: short is a wince. */
void tarr(Vector2 c, float r, Mood m)
{
    tg_star(c, r, m == MOOD_BUSY ? (float)std::fmod(GetTime() * 40.0, 360.0) * DEG2RAD : 0.0f);
    if (m == MOOD_SORRY) {
        DrawRectangleRec({c.x - r * 0.3685f, c.y + r * 0.042f, r * 0.737f, r * 0.168f}, TG_VISOR);
        DrawRectangleRec({c.x - r * 0.2f, c.y + r * 0.042f, r * 0.4f, r * 0.168f}, TG_ALERT);
    } else if (m == MOOD_HAPPY) {
        DrawRectangleRec({c.x + r * 0.30f, c.y - r * 0.02f, r * 0.14f, r * 0.10f}, Color{255, 255, 255, 200});
    }
}

/* ------------------------------------------------------------------ *
 * Panes
 * ------------------------------------------------------------------ */

void toolbar(App &a, float W)
{
    DrawRectangle(0, 0, (int)W, TOOLBAR_H, TG_PANEL);
    tg_divider(0, TOOLBAR_H - 1, W);
    const bool idle = !a.job;
    float x = 6;
    auto icon = [&](int id, tg_icon i, bool on, const char *tip) {
        const int hit = tg_icon_button(&a.ui, id, {x, 5, 28, 28}, i, on, 0, tip);
        x += 30;
        return hit;
    };
    for (int i = 0; i < 2; i++) {
        const Rectangle b = {x, 5, i ? 84.0f : 64.0f, 28};
        if (tg_button(&a.ui, i ? 7 : 1, b, i ? "FOLDER" : "SONG", idle)) openDialog(a, i);
        if (idle && !tg_ui_blocked(&a.ui) && CheckCollisionPointRec(GetMousePosition(), b))
            tg_tip(&a.ui, "%s", i ? "open a folder of songs and edit them together (Ctrl+Shift+O), or drop one on the window"
                                  : "open a song (Ctrl+O), or drop one on the window");
        x += b.width + 4;
    }
    x += 6;
    if (icon(2, TG_I_UNDO, idle && a.al.canUndo(), "undo (Ctrl+Z)")) step(a, true);
    if (icon(3, TG_I_REDO, idle && a.al.canRedo(), "redo (Ctrl+Shift+Z)")) step(a, false);
    if (icon(4, TG_I_X, idle && a.dirty(), a.many() ? "put every song back to what is in its file"
                                                    : "put everything back to what is in the file")) {
        a.al.revert();
        a.ui.focus = 0;
    }

    if (tg_icon_button(&a.ui, 5, {W - 34, 5, 28, 28}, TG_I_INFO, 1, 0, "about " TG_NAME)) {
        a.modal = M_ABOUT;
        a.ui.focus = 0;
        a.pageBuilt = -1;
    }
    const int n = a.open() && !a.job ? (int)toWrite(a).size() : 0;
    const bool on = n > 0;
    const std::string count = a.many() && on ? fmtStr(" %d", n) : "",
                      label = (a.format >= 0 ? "CONVERT" : "SAVE") + count;
    const float bw = a.many() ? 124 : 98;
    const Rectangle r = {W - 40 - bw, 5, bw, 28};
    if (on ? tg_button_lit(&a.ui, 6, r, label.c_str(), 1) : tg_button(&a.ui, 6, r, label.c_str(), 0)) save(a);
    if (on && CheckCollisionPointRec(GetMousePosition(), r))
        tg_tip(&a.ui, "%s", a.format >= 0
            ? (a.many() ? fmtStr("make new files of the selected songs, in a folder called %s; the ones you opened are not touched", formatInfo(a.format).label).c_str()
                        : "make a new file with these tags; the one you opened is not touched")
            : (a.many() ? "write the songs that changed (Ctrl+S)" : "write these tags into the file (Ctrl+S)"));

    if (a.open()) {
        const float left = x + 14, right = r.x - 14;
        const std::string n = (a.dirty() ? "* " : "") + (a.many() ? a.name : fileName(a.song().path));
        tg_text_clip(&a.ui, TG_F_SMALL, n.c_str(),
                     std::max(left, right - tg_measure(&a.ui, TG_F_SMALL, n.c_str(), 0)), 11, right - left, TG_TEXT);
    }
}

Texture2D coverTexture(const CoverPtr &c)
{
    Picture p;
    std::string err;
    if (!c || !decodePicture(c->bytes, &p, &err)) return Texture2D{};
    /* Mipmaps, because a 3000 pixel cover drawn at 280 is otherwise mostly
     * the pixels that got skipped. */
    Image im = {MemAlloc((unsigned)p.rgba.size()), p.w, p.h, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
    memcpy(im.data, p.rgba.data(), p.rgba.size());
    Texture2D t = LoadTextureFromImage(im);
    UnloadImage(im);
    GenTextureMipmaps(&t);
    SetTextureFilter(t, TEXTURE_FILTER_TRILINEAR);
    SetTextureWrap(t, TEXTURE_WRAP_CLAMP);   /* or the top edge bleeds into the bottom */
    return t;
}

void refreshCover(App &a)
{
    if (a.shown == a.al.view().cover) return;
    if (a.tex.id) UnloadTexture(a.tex);
    a.shown = a.al.view().cover;
    a.tex = coverTexture(a.shown);
}

void openCrop(App &a)
{
    const CoverPtr c = a.al.view().cover, whole = c && c->whole ? c->whole : c;
    if (!whole) return;
    if (a.cropTex.id) UnloadTexture(a.cropTex);
    a.cropTex = coverTexture(whole);
    if (!a.cropTex.id) { say(a, "That picture cannot be opened, so it cannot be cropped.", MOOD_SORRY); return; }
    a.cropOf = whole;
    if (c != whole) {
        a.cropSide = c->crop.side;
        a.cropX = c->crop.x + a.cropSide / 2;
        a.cropY = c->crop.y + a.cropSide / 2;
    } else {
        a.cropSide = std::min(a.cropTex.width, a.cropTex.height);
        a.cropX = a.cropTex.width / 2.0;
        a.cropY = a.cropTex.height / 2.0;
    }
    a.cropDrag = false;
    a.modal = M_CROP;
    a.ui.focus = 0;
}

void coverPane(App &a, Rectangle r)
{
    refreshCover(a);
    /* As big as the pane allows, leaving room under it for the buttons and
     * the facts - or beside it, when there is a list to make room for. */
    const bool small = a.many();
    const float side = small ? r.height - 20 : std::min(r.width - 20, r.height - 128);
    const Rectangle well = {small ? r.x + 10 : r.x + (r.width - side) / 2, r.y + (small ? 8 : 12), side, side};
    const CoverPtr cover = a.al.view().cover;
    const bool idle = !a.job, hot = idle && !tg_ui_blocked(&a.ui) && CheckCollisionPointRec(GetMousePosition(), well);
    tg_panel(well, TG_WELL, hot ? TG_ACCENT : TG_BORDER);
    if (a.tex.id) {
        const float k = std::min((side - 4) / a.tex.width, (side - 4) / a.tex.height);
        const float w = a.tex.width * k, h = a.tex.height * k;
        DrawTexturePro(a.tex, {0, 0, (float)a.tex.width, (float)a.tex.height},
                       {well.x + (side - w) / 2, well.y + (side - h) / 2, w, h}, {0, 0}, 0, WHITE);
    } else {
        const float cx = well.x + side / 2, cy = well.y + side / 2;
        tg_text_center(&a.ui, small ? TG_F_TINY : TG_F_SMALL,
                       cover ? "Cannot show this one." : a.al.coversDiffer() ? "Different covers." : "No cover.", cx, cy - 18, TG_DIM);
        tg_text_center(&a.ui, TG_F_TINY, small ? "Drop one here." : "Drop a picture here, or click.", cx, cy + 6, TG_DIM);
    }
    if (hot) {
        tg_cursor(&a.ui, MOUSE_CURSOR_POINTING_HAND);
        tg_tip(&a.ui, a.tex.id ? "crop it or move it around"
                               : "choose a picture - any format; it is converted if it has to be");
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) a.ui.active = 20;
        if (IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && a.ui.active == 20) {
            if (a.tex.id) openCrop(a);
            else coverDialog(a);
        }
    }

    float y = small ? well.y : well.y + side + 8;
    const float bx = small ? well.x + side + 8 : r.x + 10, bw = r.x + r.width - 10 - bx;
    if (tg_button(&a.ui, 21, {bx, y, small ? bw : bw - 94, 28}, "CHOOSE...", idle)) coverDialog(a);
    if (small) y += 32;
    const float ix = small ? bx : bx + bw - 88;
    if (tg_icon_button(&a.ui, 24, {ix, y, 28, 28}, TG_I_CROP, idle && a.tex.id, 0,
                       "crop it or move it around")) openCrop(a);
    if (tg_icon_button(&a.ui, 22, {ix + 30, y, 28, 28}, TG_I_SAVE, idle && cover, 0,
                       "save this picture as a file")) exportCover(a);
    if (tg_icon_button(&a.ui, 23, {ix + 60, y, 28, 28}, TG_I_TRASH, idle && (cover || a.al.coversDiffer()), 0,
                       "take the picture off")) a.al.setCover(nullptr);
    y += 38;

    const AudioInfo &i = a.song().info;
    auto line = [&](const std::string &s, Color c) {
        tg_text(&a.ui, TG_F_TINY, fit(a, TG_F_TINY, s, bw - 2).c_str(), bx + 2, y, c);
        y += 17;
    };
    if (cover) {
        const Cover &c = *cover;
        std::string kind = c.mime.compare(0, 6, "image/") == 0 ? c.mime.substr(6) : "picture";
        for (char &ch : kind) ch = (char)toupper((unsigned char)ch);
        line(fmtStr("%s  %dx%d  %d KB", kind.c_str(), c.w, c.h, (int)((c.bytes.size() + 1023) / 1024)), TG_DIM);
    } else {
        line(a.al.coversDiffer() ? "different pictures" : "no picture", TG_DIM);
    }
    double seconds = 0;
    for (int k = 0; k < a.al.size(); k++)
        if (a.al.selected(k)) seconds += a.al.songs()[k].info.seconds;
    const int s = (int)std::lround(seconds);
    const std::string len = s >= 3600 ? fmtStr("%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60)
                                      : fmtStr("%d:%02d", s / 60, s % 60);
    if (a.al.count() > 1) { line(songs(a.al.count()), TG_DIM); line(len, TG_DIM); return; }
    std::string snd = i.codecLabel + "  " + len;
    if (i.kbps) snd += fmtStr("  %d kbps", i.kbps);
    line(snd, TG_DIM);
    std::string more = fmtStr("%g kHz  %s", i.rate / 1000.0,
                              i.channels == 1 ? "mono" : i.channels == 2 ? "stereo" : fmtStr("%d channels", i.channels).c_str());
    if (i.bits) more += fmtStr("  %d bit", i.bits);
    line(more, TG_DIM);
}

enum { FIELD_ID = 100 };

/* Go to another song, keeping the field that was being typed in. */
void goTo(App &a, int i)
{
    if (i < 0 || i >= a.al.size()) return;
    a.al.select(i);
    a.anchor = i;
    a.listShow = true;
    a.lyricsScroll = 0;
    const int f = a.ui.focus - FIELD_ID;
    if (f == F_LYRICS) a.ui.caret = a.ui.anchor = 0;
    else if (f >= 0 && f < F_COUNT) tg_field_focus(&a.ui, a.ui.focus, a.al.view().f[f]);
}

void listPane(App &a, Rectangle r)
{
    const Vector2 m = GetMousePosition();
    const bool all = a.al.count() == a.al.size(), idle = !tg_ui_blocked(&a.ui);
    const Rectangle top = {r.x + 10, r.y + 8, r.width - 20, 26};
    if (tg_toggle(&a.ui, 34, top, fmtStr("ALL %d SONGS", a.al.size()).c_str(), all)) { a.al.selectAll(); a.ui.focus = 0; }
    if (idle && CheckCollisionPointRec(m, top)) tg_tip(&a.ui, "edit them all together (Ctrl+A)");

    const float rowH = 20;
    const Rectangle box = {r.x + 10, r.y + 40, r.width - 20, r.height - 42};
    tg_panel(box, TG_WELL, TG_BORDER);
    const float most = std::max(0.0f, a.al.size() * rowH + 8 - box.height);
    const bool hot = idle && CheckCollisionPointRec(m, box), overBar = hot && most > 0 && m.x > box.x + box.width - 10;
    if (hot) a.listScroll -= GetMouseWheelMove() * rowH * 3;
    if (overBar && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) a.ui.active = 35;
    if (a.ui.active == 35 && IsMouseButtonDown(MOUSE_BUTTON_LEFT)) a.listScroll = most * (m.y - box.y) / box.height;
    if (a.listShow) {
        const float y = a.al.firstSelected() * rowH;
        a.listScroll = std::max(y + rowH + 8 - box.height, std::min(y, a.listScroll));
        a.listShow = false;
    }
    a.listScroll = std::max(0.0f, std::min(most, a.listScroll));

    BeginScissorMode((int)box.x + 1, (int)box.y + 1, (int)box.width - 2, (int)box.height - 2);
    for (int i = (int)(a.listScroll / rowH); i < a.al.size(); i++) {
        const Track &t = a.al.songs()[i];
        const Rectangle row = {box.x + 1, box.y + 4 + i * rowH - a.listScroll, box.width - (most > 0 ? 11.0f : 2.0f), rowH};
        if (row.y > box.y + box.height) break;
        const bool on = a.al.selected(i), over = hot && !overBar && CheckCollisionPointRec(m, row);
        if (over) {
            tg_cursor(&a.ui, MOUSE_CURSOR_POINTING_HAND);
            if (t.info.taggable) tg_tip(&a.ui, "%s   (Ctrl or Shift to select several)", fit(a, TG_F_TINY, fileName(t.path), 420).c_str());
            else tg_tip(&a.ui, "%s cannot hold tags; convert it", fit(a, TG_F_TINY, fileName(t.path), 420).c_str());
            if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                const bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
                const bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL) ||
                                  IsKeyDown(KEY_LEFT_SUPER) || IsKeyDown(KEY_RIGHT_SUPER);
                if (shift) a.al.select(a.anchor, i);
                else if (ctrl) a.al.toggle(i);
                else a.al.select(i);
                if (!shift) a.anchor = i;
                a.ui.focus = 0;
                a.lyricsScroll = 0;
            }
        }
        if (on) DrawRectangleRec(row, TG_EDGE);
        else if (over) DrawRectangleRec(row, TG_PANEL_HI);
        const Color c = t.dirty() ? TG_AMBER : on ? TG_TEXT : TG_DIM;
        const std::string n = fit(a, TG_F_SMALL, t.now.f[F_TRACK], 26), &title = t.now.f[F_TITLE];
        tg_text(&a.ui, TG_F_SMALL, n.c_str(), row.x + 30 - tg_measure(&a.ui, TG_F_SMALL, n.c_str(), 0), row.y + 2, c);
        /* No title yet: the file's name, as a hint of what it ought to be. */
        const std::string label = fit(a, TG_F_SMALL, title.empty() ? "(" + fileStem(t.path) + ")" : title, row.width - 46);
        tg_text(&a.ui, TG_F_SMALL, label.c_str(), row.x + 40, row.y + 2, c);
    }
    EndScissorMode();
    if (most > 0) {
        const float h = std::max(24.0f, box.height * box.height / (most + box.height));
        DrawRectangleRec({box.x + box.width - 7, box.y + 2 + (box.height - h - 4) * a.listScroll / most, 5, h},
                         overBar || a.ui.active == 35 ? TG_ACCENT : TG_EDGE);
    }
}

void showLyrics(App &a, bool on)
{
    a.lyrics = on;
    a.ui.focus = 0;
    if (!on || a.al.count() != 1) return;
    /* Ready to type, from the top and with nothing selected: Tab's way of
     * selecting everything would put a whole song one key from gone. */
    a.ui.focus = FIELD_ID + F_LYRICS;
    a.ui.caret = a.ui.anchor = 0;
    a.ui.caretLive = GetTime();
    a.lyricsScroll = 0;
}

void fieldsPane(App &a, Rectangle r)
{
    Album &al = a.al;
    const bool several = al.count() > 1;
    float tx = r.x + 6;
    for (int i = 0; i < 2; i++) {
        bool changed = false;
        for (int f = 0; f < F_COUNT; f++)
            if ((f == F_LYRICS) == (i == 1)) changed |= al.changed(f);
        const std::string label = std::string(changed ? "* " : "") + (i ? "LYRICS" : "TAGS");
        const float w = tg_measure(&a.ui, TG_F_SMALL, label.c_str(), 1) + 24;
        const Rectangle b = {tx, r.y + 8, w, 26};
        if (tg_toggle(&a.ui, 31 + i, b, label.c_str(), a.lyrics == (i == 1))) showLyrics(a, i == 1);
        if (!tg_ui_blocked(&a.ui) && CheckCollisionPointRec(GetMousePosition(), b))
            tg_tip(&a.ui, "%s", i ? "the words (Ctrl+L)" : "title, artist and the rest (Ctrl+L)");
        tx += w + 5;
    }
    {
        const std::string &t = al.view().f[F_LYRICS];
        const int n = t.empty() ? 0 : 1 + (int)std::count(t.begin(), t.end(), '\n');
        const std::string s = several ? "editing " + std::string(al.count() == al.size() ? "all " : "") + songs(al.count())
                            : n ? fmtStr("%d line%s of lyrics", n, n == 1 ? "" : "s") : "no lyrics";
        tg_text(&a.ui, TG_F_TINY, s.c_str(), r.x + r.width - 12 - tg_measure(&a.ui, TG_F_TINY, s.c_str(), 0),
                r.y + 15, TG_DIM);
    }
    r.y += 34;
    r.height -= 34;
    if (a.lyrics) {
        const Rectangle box = {r.x + 6, r.y + 8, r.width - 18, r.height - 18};
        if (several) {
            tg_panel(box, TG_PANEL, TG_BORDER);
            tg_text_center(&a.ui, TG_F_SMALL, "Every song has its own words.", box.x + box.width / 2, box.y + box.height / 2 - 20, TG_TEXT);
            tg_text_center(&a.ui, TG_F_SMALL, "Pick one from the list.", box.x + box.width / 2, box.y + box.height / 2 + 4, TG_DIM);
            return;
        }
        std::string words = al.view().f[F_LYRICS];
        if (tg_area(&a.ui, FIELD_ID + F_LYRICS, box, words, "Type the words, or paste them.", &a.lyricsScroll))
            al.setField(F_LYRICS, words, FIELD_ID + F_LYRICS, GetTime());
        return;
    }

    /* Gaps shrink before anything else does, so the smallest window still has
     * every field in it. */
    const float rowH = std::max(46.0f, std::min(56.0f, (r.height - 14) / 7));
    float y = r.y + 8;

    auto field = [&](int f, float x, float w, const char *label, const char *hint) {
        tg_text_spaced(&a.ui, TG_F_TINY, label, x, y, al.changed(f) ? TG_AMBER : TG_DIM);
        const Rectangle box = {x, y + 14, w, 28};
        if (several && f == F_TITLE) {
            tg_panel(box, TG_PANEL, TG_BORDER);
            tg_text(&a.ui, TG_F_SMALL, fit(a, TG_F_SMALL, "each its own; pick a song from the list", w - 12).c_str(), x + 6, y + 20, TG_DIM);
            return;
        }
        if (several && f == F_TRACK) {
            if (tg_button(&a.ui, 33, box, "1 2 3", 1)) al.number();
            if (!tg_ui_blocked(&a.ui) && CheckCollisionPointRec(GetMousePosition(), box))
                tg_tip(&a.ui, "number these %d songs in the order of the list", al.count());
            return;
        }
        std::string text = al.view().f[f], differ;
        if (al.various(f)) {
            differ = fit(a, TG_F_SMALL, w < 80 ? "..." : "various: " + al.variety(f), w - 12);
            hint = differ.c_str();
            if (!tg_ui_blocked(&a.ui) && CheckCollisionPointRec(GetMousePosition(), box))
                tg_tip(&a.ui, "these songs differ here: %s. Type to give them all the same.", fit(a, TG_F_TINY, al.variety(f), 260).c_str());
        }
        if (tg_field(&a.ui, FIELD_ID + f, box, text, hint)) al.setField(f, text, FIELD_ID + f, GetTime());
    };
    auto of = [&](float x) { tg_text(&a.ui, TG_F_SMALL, "of", x, y + 20, TG_DIM); };

    const float x = r.x + 6, w = r.width - 18, half = (w - 12) / 2;
    field(F_TITLE, x, w, "TITLE", nullptr);
    y += rowH;
    field(F_ARTIST, x, w, "ARTIST", nullptr);
    y += rowH;
    field(F_ALBUM, x, w, "ALBUM", nullptr);
    y += rowH;
    field(F_ALBUMARTIST, x, w, "ALBUM ARTIST", "only if it is not the artist");
    y += rowH;
    const float n = std::min(56.0f, (half - 60) / 4 + 10);
    float at = x;
    field(F_TRACK, at, n, "TRACK", nullptr);
    of(at + n + 6);
    field(F_TRACKS, at + n + 28, n, "", nullptr);
    at += n * 2 + 28 + 18;
    field(F_DISC, at, n, "DISC", nullptr);
    of(at + n + 6);
    field(F_DISCS, at + n + 28, n, "", nullptr);
    at += n * 2 + 28 + 18;
    field(F_DATE, at, x + w - at, "YEAR OR DATE", nullptr);
    y += rowH;
    field(F_GENRE, x, half, "GENRE", nullptr);
    field(F_COMPOSER, x + half + 12, half, "COMPOSER", nullptr);
    y += rowH;
    field(F_COMMENT, x, w, "COMMENT", nullptr);
}

void savePane(App &a, Rectangle r)
{
    DrawRectangleRec(r, TG_PANEL);
    tg_divider(r.x, r.y, r.width);
    const Mood mood = a.job ? MOOD_BUSY : GetTime() - a.statusAt < 6 ? a.mood : MOOD_LEVEL;
    tarr({r.x + r.width - 48, r.y + r.height / 2 + 2}, 34, mood);

    float x = r.x + 12;
    const float y = r.y + 10;
    if (a.job) {
        const Job &j = *a.job;
        const int at = j.b.at, total = j.b.total;
        const std::string how = total > 1 ? fmtStr("  %d of %d", std::min(at + 1, total), total) : "";
        tg_text(&a.ui, TG_F_SMALL, fit(a, TG_F_SMALL, j.label, r.width - 260).append(how).c_str(), x, y + 4, TG_TEXT);
        if (j.kind == J_CONVERT || total > 1) {
            tg_progress({x, y + 34, r.width - 230, 14}, (at + j.b.one.frac) / std::max(1, total), TG_ACCENT);
            if (tg_button(&a.ui, 40, {r.width - 200, y + 27, 90, 28}, "CANCEL", !j.b.one.cancel)) a.job->b.one.cancel = true;
        }
        return;
    }

    tg_text_spaced(&a.ui, TG_F_TINY, "SAVE AS", x, y + 8, TG_DIM);
    x += 64;
    auto chip = [&](int id, const char *label, bool lit, float cy) {
        const float w = tg_measure(&a.ui, TG_F_SMALL, label, 1) + 20;
        const int hit = tg_toggle(&a.ui, id, {x, cy, w, 28}, label, lit);
        x += w + 5;
        return hit;
    };
    /* What is true of all of them. */
    bool taggable = false, copy = a.format >= 0, lossy = false;
    for (int i = 0; i < a.al.size(); i++) {
        const AudioInfo &k = a.al.songs()[i].info;
        taggable |= k.taggable;
        if (!a.al.selected(i)) continue;
        copy = copy && isCopy(k, a.format);
        lossy |= !k.lossless;
    }
    if (taggable) {
        if (chip(41, "AS IS", a.format < 0, y)) a.format = -1;
        x += 7;
    }
    for (int f = 0; f < FMT_COUNT; f++)
        if (formatAvailable(f) && chip(42 + f, formatInfo(f).label, a.format == f, y)) a.format = f;

    x = r.x + 76;
    const float y2 = y + 38;
    if (a.format < 0) {
        tg_text(&a.ui, TG_F_TINY, a.many() ? "The same files, with new tags. The sound is not touched."
                                               : "The same file, with new tags. The sound is not touched.", x, y2 + 8, TG_TIP);
        return;
    }
    const FormatInfo &f = formatInfo(a.format);
    const std::string codec = a.song().info.codecLabel;
    if (copy) {
        tg_text(&a.ui, TG_F_TINY, ((a.al.count() > 1 ? "They are already " : "It is already ") + codec + ", so the sound is copied over exactly.").c_str(), x, y2 + 8, TG_TIP);
        return;
    }
    if (!f.lossless) {
        static const char *q[] = {"SMALL", "GOOD", "BEST"};
        for (int i = 0; i < Q_COUNT; i++)
            if (chip(60 + i, q[i], a.quality == i, y2)) a.quality = i;
        x += 6;
    }
    std::string note = f.lossless ? f.note : qualityLabel(a.format, a.quality) + ", " + f.note;
    if (f.lossless && lossy) note = "bigger, not better: what " + (a.al.count() > 1 ? "was" : codec + " threw") + (a.al.count() > 1 ? " thrown away stays gone" : " away stays gone");
    tg_text_clip(&a.ui, TG_F_TINY, note.c_str(), x, y2 + 8, r.x + r.width - 92 - x, TG_TIP);
}

void emptyPane(App &a, Rectangle r)
{
    const float cx = r.x + r.width / 2, cy = r.y + r.height / 2 - 40;
    tarr({cx, cy}, 84, a.job ? MOOD_BUSY : GetTime() - a.statusAt < 6 && a.bad ? MOOD_SORRY : MOOD_LEVEL);
    if (a.job) {
        const int at = a.job->b.at, total = std::max(1, (int)a.job->b.total);
        tg_text_center(&a.ui, TG_F_BODY, fit(a, TG_F_BODY, a.job->label, r.width - 40).c_str(), cx, cy + 96, TG_TEXT);
        tg_progress({cx - 150, cy + 130, 300, 14}, (float)at / total, TG_ACCENT);
        if (tg_button(&a.ui, 40, {cx - 50, cy + 158, 100, 30}, "CANCEL", !a.job->b.one.cancel)) a.job->b.one.cancel = true;
        return;
    }
    tg_text_center(&a.ui, TG_F_BODY, "Nothing to label.", cx, cy + 96, TG_TEXT);
    tg_text_center(&a.ui, TG_F_SMALL, "Drop a song on the window, or a folder of them.", cx, cy + 126, TG_DIM);
    if (tg_button(&a.ui, 30, {cx - 134, cy + 158, 130, 30}, "SONG...", 1)) openDialog(a, false);
    if (tg_button(&a.ui, 36, {cx + 4, cy + 158, 130, 30}, "FOLDER...", 1)) openDialog(a, true);
}

/* ------------------------------------------------------------------ *
 * Modals
 * ------------------------------------------------------------------ */

Rectangle modalBox(float w, float h)
{
    const float W = (float)GetScreenWidth(), H = (float)GetScreenHeight();
    DrawRectangle(0, 0, (int)W, (int)H, Color{0x06, 0x0a, 0x05, 190});
    const Rectangle r = {std::floor((W - w) / 2), std::floor((H - h) / 2), w, h};
    tg_panel(r, TG_PANEL, TG_EDGE);
    return r;
}

void confirmModal(App &a)
{
    const Rectangle r = modalBox(470, 128);
    tg_text(&a.ui, TG_F_SMALL, a.al.dirtyCount() > 1 ? fmtStr("%d songs have not been saved.", a.al.dirtyCount()).c_str() : "These tags have not been saved.", r.x + 18, r.y + 18, TG_TEXT);
    tg_text_clip(&a.ui, TG_F_TINY, (a.many() ? a.name : fileName(a.song().path)).c_str(), r.x + 18, r.y + 42, r.width - 36, TG_DIM);
    const float y = r.y + r.height - 42;
    const auto &v = a.al.songs();
    const bool inPlace = std::any_of(v.begin(), v.end(), [](const Track &t) { return t.dirty() && t.info.taggable; });
    if (tg_button(&a.ui, 80, {r.x + 18, y, 130, 28}, "DISCARD", 1)) {
        a.modal = M_NONE;
        if (a.quitAfter) { a.quit = true; return; }
        const std::vector<std::string> p = a.pending;
        a.pending.clear();
        load(a, p);
        return;
    }
    if (tg_button(&a.ui, 81, {r.x + r.width - 248, y, 110, 28}, "CANCEL", 1) || IsKeyPressed(KEY_ESCAPE)) {
        a.modal = M_NONE;
        a.pending.clear();
        a.quitAfter = false;
        return;
    }
    /* This saves into the file, whatever the row below was set to. */
    if (inPlace ? tg_button_lit(&a.ui, 82, {r.x + r.width - 128, y, 110, 28}, "SAVE", 1)
                : tg_button(&a.ui, 82, {r.x + r.width - 128, y, 110, 28}, "SAVE", 0)) {
        a.modal = M_NONE;
        a.format = -1;
        save(a);
    }
}

/* The picture moves and the square stays put, which is the way round that
 * shows what the cover is going to look like. */
void cropModal(App &a)
{
    const float view = std::floor(std::min(420.0f, GetScreenHeight() - 190.0f));
    const Rectangle r = modalBox(view + 160, view + 150);
    const Rectangle well = {r.x + 14, r.y + 42, r.width - 28, view + 40};
    const Rectangle sq = {std::floor(well.x + (well.width - view) / 2), well.y + 20, view, view};
    const double W = a.cropTex.width, H = a.cropTex.height;
    const double most = std::min(W, H), least = std::min(most, 64.0);
    const Vector2 m = GetMousePosition();
    const bool over = CheckCollisionPointRec(m, well);

    tg_text(&a.ui, TG_F_SMALL, "Drag to move, scroll to zoom.", r.x + 16, r.y + 14, TG_TEXT);

    /* Zooming keeps whatever is at (x, y) on screen where it is. */
    auto zoom = [&](double by, double x, double y) {
        const double was = a.cropSide;
        a.cropSide = std::max(least, std::min(most, was * by));
        const double moved = (was - a.cropSide) / view;
        a.cropX += (x - sq.x - view / 2) * moved;
        a.cropY += (y - sq.y - view / 2) * moved;
    };
    const double mx = sq.x + view / 2, my = sq.y + view / 2;
    if (over && GetMouseWheelMove() != 0) zoom(std::pow(0.9, GetMouseWheelMove()), m.x, m.y);
    if (over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) a.cropDrag = true;
    if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) a.cropDrag = false;
    if (a.cropDrag) {
        const Vector2 d = GetMouseDelta();
        a.cropX -= d.x * a.cropSide / view;
        a.cropY -= d.y * a.cropSide / view;
    }
    if (over || a.cropDrag) tg_cursor(&a.ui, MOUSE_CURSOR_RESIZE_ALL);
    const double nudge = a.cropSide / view * (IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT) ? 10 : 2);
    if (IsKeyDown(KEY_LEFT)) a.cropX -= nudge;
    if (IsKeyDown(KEY_RIGHT)) a.cropX += nudge;
    if (IsKeyDown(KEY_UP)) a.cropY -= nudge;
    if (IsKeyDown(KEY_DOWN)) a.cropY += nudge;
    if (IsKeyDown(KEY_EQUAL) || IsKeyDown(KEY_KP_ADD)) zoom(0.98, mx, my);
    if (IsKeyDown(KEY_MINUS) || IsKeyDown(KEY_KP_SUBTRACT)) zoom(1 / 0.98, mx, my);

    const float y = r.y + r.height - 42;
    if (tg_icon_button(&a.ui, 70, {r.x + 14, y, 28, 28}, TG_I_ZOOM_OUT, a.cropSide < most, 0, "")) zoom(1.25, mx, my);
    if (tg_icon_button(&a.ui, 71, {r.x + 46, y, 28, 28}, TG_I_ZOOM_IN, a.cropSide > least, 0, "")) zoom(0.8, mx, my);
    a.cropX = std::max(a.cropSide / 2, std::min(W - a.cropSide / 2, a.cropX));
    a.cropY = std::max(a.cropSide / 2, std::min(H - a.cropSide / 2, a.cropY));

    const int side = (int)std::lround(a.cropSide);
    const std::string size = fmtStr("%dx%d", side, side);
    tg_text(&a.ui, TG_F_TINY, size.c_str(), r.x + r.width - 16 - tg_measure(&a.ui, TG_F_TINY, size.c_str(), 0),
            r.y + 17, side < 500 ? TG_AMBER : TG_DIM);

    tg_panel(well, TG_WELL, TG_BORDER);
    BeginScissorMode((int)well.x + 1, (int)well.y + 1, (int)well.width - 2, (int)well.height - 2);
    const double k = view / a.cropSide;
    DrawTexturePro(a.cropTex, {0, 0, (float)W, (float)H},
                   {(float)(mx - a.cropX * k), (float)(my - a.cropY * k), (float)(W * k), (float)(H * k)},
                   {0, 0}, 0, WHITE);
    const Color veil = {0x06, 0x0a, 0x05, 185};
    DrawRectangleRec({well.x, well.y, well.width, sq.y - well.y}, veil);
    DrawRectangleRec({well.x, sq.y + view, well.width, well.y + well.height - sq.y - view}, veil);
    DrawRectangleRec({well.x, sq.y, sq.x - well.x, view}, veil);
    DrawRectangleRec({sq.x + view, sq.y, well.x + well.width - sq.x - view, view}, veil);
    DrawRectangleLinesEx({sq.x - 1, sq.y - 1, view + 2, view + 2}, 1, TG_ACCENT);
    EndScissorMode();

    if (tg_button(&a.ui, 72, {r.x + 84, y, 140, 28}, "WHOLE PICTURE", 1)) {
        a.modal = M_NONE;
        a.al.setCover(a.cropOf);
        return;
    }
    if (tg_button(&a.ui, 73, {r.x + r.width - 208, y, 92, 28}, "CANCEL", 1) || IsKeyPressed(KEY_ESCAPE)) {
        a.modal = M_NONE;
        return;
    }
    if (tg_button_lit(&a.ui, 74, {r.x + r.width - 106, y, 92, 28}, "CROP", 1) || IsKeyPressed(KEY_ENTER)) {
        a.modal = M_NONE;
        const Square at = {(int)std::lround(a.cropX - a.cropSide / 2), (int)std::lround(a.cropY - a.cropSide / 2), side};
        const CoverPtr c = a.al.view().cover;
        if (c->whole && c->crop.x == at.x && c->crop.y == at.y && c->crop.side == at.side) return;
        std::string err;
        const CoverPtr cut = cropCover(a.cropOf, at, &err);
        if (!cut) { say(a, err, MOOD_SORRY); return; }
        a.al.setCover(cut);
        say(a, fmtStr("cropped to %dx%d", cut->w, cut->h));
    }
}

void wrapInto(const App &a, std::vector<std::string> *out, const char *text, float w)
{
    std::string line;
    auto put = [&](std::string s) {
        while (tg_measure(&a.ui, TG_F_TINY, s.c_str(), 0) > w) {
            size_t n = s.size() - 1;
            while (n > 1 && tg_measure(&a.ui, TG_F_TINY, s.substr(0, n).c_str(), 0) > w) n--;
            const size_t sp = s.rfind(' ', n);
            if (sp != std::string::npos && sp > 8) n = sp;
            while (n > 1 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
            out->push_back(s.substr(0, n));
            s.erase(0, s[n] == ' ' ? n + 1 : n);
        }
        out->push_back(s);
    };
    for (const char *p = text; *p; p++) {
        if (*p == '\n') { put(line); line.clear(); }
        else if (*p != '\r') line += *p;
    }
    if (!line.empty()) put(line);
}

void aboutModal(App &a, Texture2D logo)
{
    const Rectangle r = modalBox(660, std::min(500.0f, GetScreenHeight() - 40.0f));
    static const char *tabs[] = {"ABOUT", "LICENCE", "NOTICES", "FONT"};
    float x = r.x + 14;
    for (int i = 0; i < 4; i++) {
        const float w = tg_measure(&a.ui, TG_F_SMALL, tabs[i], 1) + 24;
        if (tg_toggle(&a.ui, 90 + i, {x, r.y + 14, w, 28}, tabs[i], a.page == i)) a.page = i;
        x += w + 5;
    }
    if (tg_icon_button(&a.ui, 95, {r.x + r.width - 42, r.y + 14, 28, 28}, TG_I_X, 1, 0, "close") ||
        IsKeyPressed(KEY_ESCAPE)) { a.modal = M_NONE; return; }

    const Rectangle body = {r.x + 14, r.y + 54, r.width - 28, r.height - 68};
    tg_panel(body, TG_WELL, TG_BORDER);
    if (a.page == 0) {
        float y = body.y + 22;
        const float lx = body.x + 170;
        tarr({body.x + 84, body.y + 92}, 60, MOOD_LEVEL);
        if (logo.id) {
            const float k = std::min(1.0f, 380.0f / logo.width);
            DrawTextureEx(logo, {lx, y}, 0, k, TG_ACCENT);
            y += logo.height * k + 14;
        }
        tg_text(&a.ui, TG_F_TITLE, TG_NAME " " TG_VERSION, lx, y, TG_TEXT);
        y += 40;
        const char *lines[] = {"Titles, artists and a picture, on any song.", "",
                               "Tab         next field", "Ctrl+O      open a song (Shift: a folder)", "Ctrl+S      save",
                               "Ctrl+Z      undo", "Ctrl+L      lyrics", "Ctrl+Down   next song in the folder", "", "S. Tarr is BENCO's audio/visual person.",
                               "They label things. The things stay labelled."};
        for (const char *l : lines) { tg_text(&a.ui, TG_F_SMALL, l, lx, y, TG_DIM); y += 20; }
        return;
    }
    if (a.pageBuilt != a.page) {
        a.pageBuilt = a.page;
        a.scroll = 0;
        a.pageLines.clear();
        const unsigned char *t[] = {nullptr, TG_LICENSE_MIT, TG_NOTICE, TG_LICENSE_OFL};
        wrapInto(a, &a.pageLines, (const char *)t[a.page], body.width - 28);
    }
    const float all = a.pageLines.size() * 15.0f + 16, most = std::max(0.0f, all - body.height);
    a.scroll -= GetMouseWheelMove() * 45;
    if (IsKeyDown(KEY_DOWN)) a.scroll += 6;
    if (IsKeyDown(KEY_UP)) a.scroll -= 6;
    if (IsKeyPressed(KEY_PAGE_DOWN)) a.scroll += body.height - 30;
    if (IsKeyPressed(KEY_PAGE_UP)) a.scroll -= body.height - 30;
    a.scroll = std::max(0.0f, std::min(most, a.scroll));
    BeginScissorMode((int)body.x + 1, (int)body.y + 1, (int)body.width - 2, (int)body.height - 2);
    for (size_t i = 0; i < a.pageLines.size(); i++) {
        const float y = body.y + 8 + i * 15.0f - a.scroll;
        if (y > body.y - 15 && y < body.y + body.height)
            tg_text(&a.ui, TG_F_TINY, a.pageLines[i].c_str(), body.x + 10, y, TG_TEXT);
    }
    EndScissorMode();
    if (most > 0) {
        const float h = std::max(24.0f, body.height * body.height / all);
        DrawRectangle((int)(body.x + body.width - 6), (int)(body.y + 2 + (body.height - h - 4) * a.scroll / most), 4, (int)h, TG_EDGE);
    }
}

/* ------------------------------------------------------------------ *
 * Keyboard
 * ------------------------------------------------------------------ */

void keys(App &a)
{
    if (a.modal != M_NONE) return;
    const bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL) ||
                      IsKeyDown(KEY_LEFT_SUPER) || IsKeyDown(KEY_RIGHT_SUPER);
    const bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    if (ctrl && IsKeyPressed(KEY_O)) { if (!a.job) openDialog(a, shift); return; }
    if (!a.open() || a.job) return;
    auto press = [](int k) { return IsKeyPressed(k) || IsKeyPressedRepeat(k); };
    if (ctrl && IsKeyPressed(KEY_S)) save(a);
    if (ctrl && press(KEY_Z)) step(a, !shift);
    if (ctrl && press(KEY_Y)) step(a, false);
    if (ctrl && IsKeyPressed(KEY_L)) showLyrics(a, !a.lyrics);
    if (a.many()) {
        /* From wherever the selection is, by one. */
        const int by = press(KEY_DOWN) ? 1 : press(KEY_UP) ? -1 : 0;
        if (by && (ctrl || !a.ui.focus)) goTo(a, a.al.one() < 0 ? a.al.firstSelected() : a.al.one() + by);
        if (ctrl && IsKeyPressed(KEY_A) && !a.ui.focus) a.al.selectAll();
    }
    if (IsKeyPressed(KEY_ESCAPE)) a.ui.focus = 0;
    if (IsKeyPressed(KEY_ENTER) && a.ui.focus && !a.lyrics) {
        /* Down the album, one title after another. */
        if (a.many() && a.al.one() >= 0 && a.al.one() + 1 < a.al.size()) goTo(a, a.al.one() + 1);
        else a.ui.focus = 0;
    }
    if (press(KEY_TAB) && a.lyrics) {
        if (a.al.count() == 1) a.ui.focus = FIELD_ID + F_LYRICS;
    } else if (press(KEY_TAB)) {
        enum { F_COUNT = F_LYRICS };   /* the ones with a box of their own here */
        int f = a.ui.focus - FIELD_ID;
        if (f < 0 || f >= F_COUNT) f = shift ? F_COUNT - 1 : 0;
        else f = (f + (shift ? F_COUNT - 1 : 1)) % F_COUNT;
        /* Neither is there to type in when there are several songs. */
        if (a.al.count() > 1 && f == F_TITLE) f = shift ? F_COUNT - 1 : F_ARTIST;
        if (a.al.count() > 1 && f == F_TRACK) f = shift ? F_ALBUMARTIST : F_TRACKS;
        tg_field_focus(&a.ui, FIELD_ID + f, a.al.view().f[f]);
    }
}

/* ------------------------------------------------------------------ *
 * The program
 * ------------------------------------------------------------------ */

int run(const std::vector<std::string> &files, const char *shot, int shotAfter)
{
    /* No multisampling hint: it costs startup and buys one star's edges. */
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT);
    SetTraceLogLevel(g_timing ? LOG_ALL : LOG_WARNING);
    SetTraceLogCallback(traceHook);
    emit("asking for the window and a GL context");
    InitWindow(WIN_W, WIN_H, TG_NAME);
    if (!IsWindowReady()) { fprintf(stderr, "cannot open a window\n"); return 1; }
    emit("window");
    SetWindowMinSize(780, 560);
    SetExitKey(KEY_NULL);
    /* For the machines where vsync is a suggestion. */
    SetTargetFPS(60);

    App a;
    tg_ui_init(&a.ui);
    emit("font");
    {
        const struct { const unsigned char *png; unsigned len; } src[] = {
            {TG_ICON_16, TG_ICON_16_LEN}, {TG_ICON_32, TG_ICON_32_LEN},
            {TG_ICON_48, TG_ICON_48_LEN}, {TG_ICON_64, TG_ICON_64_LEN}};
        Image im[4];
        int n = 0;
        for (const auto &s : src) {
            im[n] = LoadImageFromMemory(".png", s.png, (int)s.len);
            if (!im[n].data) continue;
            ImageFormat(&im[n], PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
            n++;
        }
        if (n) SetWindowIcons(im, n);
        for (int i = 0; i < n; i++) UnloadImage(im[i]);
    }
    Texture2D logo{};
    {
        Image im = LoadImageFromMemory(".png", TG_LOGO_PNG, (int)TG_LOGO_PNG_LEN);
        if (im.data) { logo = LoadTextureFromImage(im); UnloadImage(im); }
    }
    if (!files.empty()) dropped(a, files);
    emit("ready");

    for (int frame = 0; !a.quit; frame++) {
        if (WindowShouldClose() && a.modal != M_CONFIRM) {
            if (a.job && a.job->kind == J_READ) break;
            else if (a.job) say(a, "Still writing. It closes when that is done, or cancel it."), a.quitAfter = true;
            else if (a.dirty()) { a.quitAfter = true; a.modal = M_CONFIRM; a.ui.focus = 0; }
            else break;
        }
        finishJob(a);
        tg_ui_frame(&a.ui);
        if (IsFileDropped()) {
            const FilePathList d = LoadDroppedFiles();
            std::vector<std::string> v(d.paths, d.paths + d.count);
            UnloadDroppedFiles(d);
            if (a.modal == M_NONE) dropped(a, v);
        }
        keys(a);

        const float W = (float)GetScreenWidth(), H = (float)GetScreenHeight();
        BeginDrawing();
        ClearBackground(TG_BG);
        a.ui.suppress = a.modal != M_NONE;
        toolbar(a, W);
        if (a.open()) {
            const float bottom = H - STATUS_H - SAVE_H, h = bottom - TOOLBAR_H;
            /* A wide window gives some of itself to the picture. */
            const float left = std::max((float)LEFT_W, a.many() ? std::min(W * 0.4f, 560.0f) : std::min(W * 0.4f, h - 100));
            /* While something is being written the fields are only shown. */
            if (a.job) a.ui.suppress = 1;
            if (a.many()) {
                const float under = 154;
                listPane(a, {0, TOOLBAR_H, left, h - under});
                coverPane(a, {0, bottom - under, left, under});
            } else {
                coverPane(a, {0, TOOLBAR_H, left, h});
            }
            fieldsPane(a, {left, TOOLBAR_H, W - left, h});
            a.ui.suppress = a.modal != M_NONE;
            savePane(a, {0, bottom, W, SAVE_H});
        } else {
            emptyPane(a, {0, TOOLBAR_H, W, H - TOOLBAR_H - STATUS_H});
        }

        DrawRectangle(0, (int)H - STATUS_H, (int)W, STATUS_H, TG_PANEL);
        tg_divider(0, H - STATUS_H, W);
        const bool fresh = GetTime() - a.statusAt < (a.bad ? 12 : 6);
        const char *msg = a.ui.tip[0] && !(fresh && a.bad) ? a.ui.tip : fresh ? a.status.c_str() : "";
        tg_text(&a.ui, TG_F_TINY, msg, 8, H - STATUS_H + 5,
                msg == a.ui.tip ? TG_TIP : a.bad ? TG_ALERT : TG_TEXT);

        a.ui.suppress = 0;
        if (a.modal == M_CONFIRM) confirmModal(a);
        else if (a.modal == M_ABOUT) aboutModal(a, logo);
        else if (a.modal == M_CROP) cropModal(a);
        tg_ui_overlay(&a.ui);
        tg_cursor_apply(&a.ui);
        EndDrawing();
        if (frame == 0) emit("first frame");
        if (shot && frame >= shotAfter && !a.job) {
            /* Not TakeScreenshot, which drops the folder off the name. */
            Image im = LoadImageFromScreen();
            const bool ok = ExportImage(im, shot);
            UnloadImage(im);
            if (!ok) fprintf(stderr, "cannot write %s\n", shot);
            break;
        }
    }

    if (a.job) { a.job->b.one.cancel = true; a.job->th.join(); }
    if (a.tex.id) UnloadTexture(a.tex);
    if (a.cropTex.id) UnloadTexture(a.cropTex);
    if (logo.id) UnloadTexture(logo);
    tg_ui_free(&a.ui);
    CloseWindow();
    return 0;
}

} /* namespace */

int main(int argc, char **argv)
{
    g_t0 = Clock::now();
    tg_attach_console();
    tg_utf8_args(&argc, &argv);
    av_log_set_level(AV_LOG_FATAL);

    std::vector<std::string> files;
    const char *shot = nullptr;
    std::string log;
    int after = 60;
    for (int i = 1; i < argc; i++) {
        const std::string s = argv[i];
        if (s == "--version" || s == "-v") { printf("%s %s\n", TG_NAME, TG_VERSION); return 0; }
        if (s == "--help" || s == "-h") {
            printf("%s %s - titles, artists and a picture, on any song\n\n"
                   "  benctagger [SONG or FOLDER]... [PICTURE]\n\n"
                   "  --shot FILE.png    draw a few frames, write a screenshot, exit\n"
                   "  --frames N         how many frames first (default 60)\n"
                   "  --timing           print how long each part of starting up took\n"
                   "  --log FILE         and write it here (default: the temporary directory)\n",
                   TG_NAME, TG_VERSION);
            return 0;
        }
        if (s == "--shot" && i + 1 < argc) shot = argv[++i];
        else if (s == "--frames" && i + 1 < argc) after = atoi(argv[++i]);
        else if (s == "--log" && i + 1 < argc) { log = argv[++i]; g_timing = true; }
        else if (s == "--timing") g_timing = true;
        else if (s.compare(0, 2, "--") == 0) { fprintf(stderr, "unknown option %s\n", s.c_str()); return 2; }
        else files.push_back(s);
    }
    if (g_timing) {
        std::error_code ec;
        if (log.empty()) log = utf8(std::filesystem::temp_directory_path(ec) / "benctagger-startup.log");
        g_log = fopen(log.c_str(), "w");
    }
    return run(files, shot, after);
}
