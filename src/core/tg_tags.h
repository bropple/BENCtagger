/*
 * BENCtagger - what a file says about itself
 *
 * Reading is TagLib's job, and so is writing: it edits a tag where it sits and
 * never touches the audio. ffmpeg can only change a tag by writing the whole
 * file again, and loses the parts of it that it does not know about.
 *
 * Nothing here keeps state between calls. A track is a path and a Tags, so a
 * folder of them is a loop - see ARCHITECTURE.md.
 */

#ifndef TG_TAGS_H
#define TG_TAGS_H

#include "tg_image.h"

#include <array>
#include <map>
#include <string>
#include <vector>

namespace tg {

enum Field {
    F_TITLE, F_ARTIST, F_ALBUM, F_ALBUMARTIST,
    F_TRACK, F_TRACKS,              /* 3 of 12 */
    F_DISC, F_DISCS,
    F_DATE, F_GENRE, F_COMPOSER, F_COMMENT,
    F_LYRICS,                       /* the only one with line breaks in it   */
    F_COUNT
};
const char *fieldName(int f);       /* "album artist" */

struct Tags {
    std::array<std::string, F_COUNT> f;
    CoverPtr cover;

    /* Covers are immutable and shared, so the pointer is the identity. */
    bool operator==(const Tags &o) const { return f == o.f && cover == o.cover; }
    bool operator!=(const Tags &o) const { return !(*this == o); }
};

struct AudioInfo {
    std::string codec;              /* libav's name: "mp3", "pcm_s16le"      */
    std::string codecLabel;         /* one for people                        */
    int rate = 0, channels = 0, bits = 0, kbps = 0;
    double seconds = 0;
    bool lossless = false;
    bool taggable = false;          /* tags can be written in place          */
};

/* False when there is no sound in it, or nothing can read it. */
bool readTrack(const std::string &path, AudioInfo *info, Tags *tags, std::string *err);

/* Write what differs between `before` and `after` into the file at `path`,
 * by way of a copy: the original is only replaced once the copy has been read
 * back. Everything else in the tag is left as it was found.
 *
 * `lost` names fields the format would not hold as given. */
bool saveTags(const std::string &path, const Tags &before, const Tags &after,
              std::vector<std::string> *lost, std::string *err);

/* The same onto a file this program just made, taking the rest of the tag -
 * ratings, back covers, lyrics in a second language - from `source`. Writes in place. */
bool tagNewFile(const std::string &path, const std::string &source, const Tags &after,
                std::vector<std::string> *lost, std::string *err);

} /* namespace tg */

#endif /* TG_TAGS_H */
