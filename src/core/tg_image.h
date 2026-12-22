/*
 * BENCtagger - pictures in, cover art out
 *
 * Players read JPEG and PNG and very little else, so those two are what goes
 * in a tag. Anything libav decodes can be handed over - WebP, HEIC off a
 * phone, AVIF, TIFF, BMP, GIF, JPEG XL where the build has it - and SVG goes
 * through nanosvg.
 */

#ifndef TG_IMAGE_H
#define TG_IMAGE_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace tg {

struct Picture {
    int w = 0, h = 0;
    bool alpha = false;             /* something in it is not opaque        */
    bool turned = false;            /* the file said to rotate it, and it was */
    std::vector<uint8_t> rgba;
};

/* A square out of a picture, in that picture's pixels. */
struct Square {
    int x = 0, y = 0, side = 0;
};

struct Cover {
    std::vector<uint8_t> bytes;     /* the file, exactly as it is embedded  */
    std::string mime;
    int w = 0, h = 0;
    std::string note;               /* what was done to it, for the status  */
    std::shared_ptr<const Cover> whole;     /* what it was cropped from, so that
                                             * it can be cropped again       */
    Square crop;                    /* and where                            */
};
using CoverPtr = std::shared_ptr<const Cover>;

/* Longest side of an embedded picture. The size stores ask for; past it a
 * cover is mostly a way to make every copy of the song bigger. */
enum { COVER_MAX_SIDE = 3000 };

bool decodePicture(const std::vector<uint8_t> &bytes, Picture *out, std::string *err);

/* A JPEG or PNG that is already fine goes in byte for byte. Everything else
 * is converted: PNG when it has transparency, JPEG when it does not. */
CoverPtr makeCover(const std::vector<uint8_t> &bytes, std::string *err);
CoverPtr makeCoverFromFile(const std::string &path, std::string *err);

/* What is already in a file, kept as found. Null only if there are no bytes;
 * w and h stay 0 when it cannot be decoded. */
CoverPtr existingCover(std::vector<uint8_t> bytes, const std::string &mime);

/* That much of `from`, as a cover of its own. The original is `from` itself
 * even when `from` was cropped already, so moving the square twice does not
 * lose anything twice. The square is pushed inside the picture if it is not. */
CoverPtr cropCover(const CoverPtr &from, Square s, std::string *err);

std::string sniffMime(const std::vector<uint8_t> &b);

} /* namespace tg */

#endif /* TG_IMAGE_H */
