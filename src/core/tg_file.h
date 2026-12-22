/*
 * BENCtagger - files, and replacing one without ever having half of it
 *
 * Paths are UTF-8 everywhere in this program, on Windows too. `path()` is the
 * one place that becomes whatever the platform wants.
 */

#ifndef TG_FILE_H
#define TG_FILE_H

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace tg {

std::filesystem::path path(const std::string &utf8);
std::string utf8(const std::filesystem::path &p);

std::string fileName(const std::string &p);   /* "Song.mp3"            */
std::string fileStem(const std::string &p);   /* "Song"                */
std::string fileDir(const std::string &p);
std::string fileExt(const std::string &p);    /* "mp3", lower case     */
std::string withExt(const std::string &p, const std::string &ext);

/* Not taken yet: "Song.flac", or "Song (2).flac" when that exists. */
std::string freePath(const std::string &want);

bool readFile(const std::string &p, std::vector<uint8_t> *out, std::string *err,
              uint64_t limit = 256ull << 20);
bool writeFile(const std::string &p, const std::vector<uint8_t> &bytes, std::string *err);

/* A name beside `target` to build its replacement under, with the same
 * extension, because both libav and TagLib read meaning into those. */
std::string tempBeside(const std::string &target);

/* Put `temp` where `target` is, in one step. Either the old file is there or
 * the new one is; there is no moment with neither. Follows a symlink rather
 * than replacing it with a file. */
bool replaceFile(const std::string &temp, const std::string &target, std::string *err);

/* Deletes the file unless told to keep it. */
struct TempFile {
    std::string path;
    bool keep = false;
    explicit TempFile(std::string p) : path(std::move(p)) {}
    ~TempFile();
    TempFile(const TempFile &) = delete;
    TempFile &operator=(const TempFile &) = delete;
};

} /* namespace tg */

#endif /* TG_FILE_H */
