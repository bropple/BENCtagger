/*
 * BENCtagger - the same sound in a different kind of file
 */

#ifndef TG_CONVERT_H
#define TG_CONVERT_H

#include "tg_tags.h"

#include <atomic>
#include <string>
#include <vector>

namespace tg {

enum Format { FMT_MP3, FMT_M4A, FMT_OGG, FMT_OPUS, FMT_FLAC, FMT_WAV, FMT_COUNT };
enum Quality { Q_SMALL, Q_GOOD, Q_BEST, Q_COUNT };

struct FormatInfo {
    const char *label;       /* "MP3"                           */
    const char *ext;
    bool lossless;
    const char *codec;       /* the libav codec it holds        */
    const char *note;        /* one line on when to pick it     */
};
const FormatInfo &formatInfo(int f);
bool formatAvailable(int f);                 /* this build has the encoder  */
std::string qualityLabel(int f, int q);      /* "~190 kbps"                 */

/* The sound is already in this codec, so it is moved over untouched. */
bool isCopy(const AudioInfo &a, int f);

struct Progress {
    std::atomic<float> frac{0};
    std::atomic<bool> cancel{false};
};

/* Make `dst` from the sound in `src` and put `tags` on it. `dst` appears when
 * it is finished and not before, so converting a file onto itself is safe. */
bool convert(const std::string &src, const std::string &dst, int format, int quality,
             const Tags &tags, Progress *prog, std::vector<std::string> *lost, std::string *err);

} /* namespace tg */

#endif /* TG_CONVERT_H */
