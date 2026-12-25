/*
 * BENCtagger - several songs at once
 *
 * An album is a list of songs, some of them selected. Everything is done to
 * the selected ones: what they agree on is shown, what they do not is
 * "various", and only a field somebody typed in is written to them. That is
 * the whole answer to titles, track numbers, lyrics and the album with two
 * genres on it: select fewer songs.
 *
 * One song on its own is an album of one. There is no window in here.
 */

#ifndef TG_ALBUM_H
#define TG_ALBUM_H

#include "tg_convert.h"
#include "tg_tags.h"

#include <atomic>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace tg {

struct Track {
    std::string path;
    AudioInfo info;
    Tags disk, now;                 /* as saved, and as on screen */
    bool dirty() const { return now != disk; }
};

/* "Track 2" before "Track 10". */
bool naturalLess(const std::string &a, const std::string &b);

/* The songs in a folder, in order. Folders inside it are left out, because
 * "everything under Music" is not something to edit by accident - except the
 * ones called CD1, Disc 2 and so on, which are the same album. */
std::vector<std::string> songsIn(const std::string &dir, std::string *err);

/* How far through a pile of songs. `one` is for the song being worked on. */
struct Batch {
    Progress one;
    std::atomic<int> at{0}, total{0};
};

/* Read them all, leaving out what cannot be read and saying so in `skipped`.
 * In track order if they are numbered and in the order given if not. */
std::vector<Track> readTracks(const std::vector<std::string> &paths, Batch *b,
                              std::vector<std::string> *skipped);

struct Item {
    int song = 0;                   /* which one in the album               */
    std::string dst;                /* where it went                        */
    bool ok = false;
    std::string err;
    std::vector<std::string> lost;
    Track after;                    /* read again from dst                  */
};
/* Save each song into its own file (format < 0) or make new ones. With no dst
 * a new file goes in a folder named after the format, beside the original. One
 * that fails does not stop the rest. */
void writeTracks(const std::vector<Track> &songs, std::vector<Item> *items, int format, int quality,
                 Batch *b);

class Album {
public:
    void set(std::vector<Track> songs);     /* all selected, nothing to undo */
    const std::vector<Track> &songs() const { return m_songs; }
    bool empty() const { return m_songs.empty(); }
    int size() const { return (int)m_songs.size(); }
    /* After saving: the song as it now is on the disk. */
    void saved(const std::vector<Item> &items);

    /* --- which ones --- */
    bool selected(int i) const { return m_on[i]; }
    int count() const { return m_count; }
    int one() const { return m_count == 1 ? m_first : -1; }  /* the only one */
    int firstSelected() const { return m_first; }
    void selectAll();
    void select(int i) { select(i, i); }
    void select(int from, int to);
    void toggle(int i);                     /* the last one stays on */

    /* --- what they say --- */
    const Tags &view() const { return m_view; }
    bool various(int f) const { return m_various[f]; }
    /* "Rock, Jazz, ..." */
    const std::string &variety(int f) const { return m_variety[f]; }
    bool changed(int f) const { return m_changed[f]; }
    bool coversDiffer() const { return m_coversDiffer; }
    int dirtyCount() const { return m_dirty; }

    /* --- changing them --- */
    /* `what` and `when` make a burst of typing in one field one thing to undo;
     * 0 is always a thing of its own. */
    void setField(int f, const std::string &v, int what = 0, double when = 0);
    void setCover(const CoverPtr &c);
    void number();                          /* 1 of n, 2 of n, in this order */
    void revert();                          /* every song, not only selected */

    bool canUndo() const { return !m_undo.empty(); }
    bool canRedo() const { return !m_redo.empty(); }
    /* Select the songs it changed. -1 if it was the lyrics, 1 if other fields,
     * 0 for the cover. */
    int undo() { return step(m_undo, m_redo); }
    int redo() { return step(m_redo, m_undo); }

private:
    using Step = std::vector<std::pair<int, Tags>>;
    void change(const std::vector<int> &which, const std::function<void(Tags &, int)> &fn,
                int what = 0, double when = 0);
    std::vector<int> chosen() const;
    int step(std::vector<Step> &from, std::vector<Step> &to);
    void refresh();

    std::vector<Track> m_songs;
    std::vector<char> m_on;
    std::vector<Step> m_undo, m_redo;
    int m_what = 0;
    double m_when = 0;

    Tags m_view;
    bool m_various[F_COUNT] = {}, m_changed[F_COUNT] = {}, m_coversDiffer = false;
    std::string m_variety[F_COUNT];
    int m_count = 0, m_first = 0, m_dirty = 0;
};

} /* namespace tg */

#endif /* TG_ALBUM_H */
