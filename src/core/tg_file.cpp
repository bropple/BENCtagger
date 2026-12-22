#include "tg_file.h"

#include <atomic>
#include <chrono>
#include <fstream>

#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace tg {

fs::path path(const std::string &s) { return fs::u8path(s); }
std::string utf8(const fs::path &p) { return p.u8string(); }

std::string fileName(const std::string &p) { return utf8(path(p).filename()); }
std::string fileStem(const std::string &p) { return utf8(path(p).stem()); }
std::string fileDir(const std::string &p) { return utf8(path(p).parent_path()); }

std::string fileExt(const std::string &p)
{
    std::string e = utf8(path(p).extension());
    if (!e.empty()) e.erase(0, 1);
    for (char &c : e)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return e;
}

/* Built from the stem rather than with replace_extension, which is the same
 * thing except that it reads better where it is called. */
std::string withExt(const std::string &p, const std::string &ext)
{
    const fs::path q = path(p);
    return utf8(q.parent_path() / path(utf8(q.stem()) + "." + ext));
}

std::string freePath(const std::string &want)
{
    std::error_code ec;
    if (!fs::exists(path(want), ec)) return want;
    const std::string stem = fileStem(want), ext = fileExt(want);
    for (int i = 2; i < 10000; i++) {
        const std::string p =
            utf8(path(fileDir(want)) / path(stem + " (" + std::to_string(i) + ")." + ext));
        if (!fs::exists(path(p), ec)) return p;
    }
    return want;
}

bool readFile(const std::string &p, std::vector<uint8_t> *out, std::string *err, uint64_t limit)
{
    std::error_code ec;
    const uint64_t n = fs::file_size(path(p), ec);
    if (ec) { *err = "cannot read " + fileName(p) + ": " + ec.message(); return false; }
    if (n > limit) { *err = fileName(p) + " is too large"; return false; }
    std::ifstream f(path(p), std::ios::binary);
    out->resize((size_t)n);
    if (n) f.read((char *)out->data(), (std::streamsize)n);
    if (!f) { *err = "cannot read " + fileName(p); return false; }
    return true;
}

bool writeFile(const std::string &p, const std::vector<uint8_t> &bytes, std::string *err)
{
    std::ofstream f(path(p), std::ios::binary | std::ios::trunc);
    f.write((const char *)bytes.data(), (std::streamsize)bytes.size());
    f.close();
    if (!f) { *err = "cannot write " + fileName(p); return false; }
    return true;
}

std::string tempBeside(const std::string &target)
{
    static std::atomic<unsigned> serial{0};
    const auto t = std::chrono::steady_clock::now().time_since_epoch().count();
    /* The name is short on purpose: the target's own may already be as long
     * as the filesystem allows. */
    const std::string name = ".benctagger-" + std::to_string((unsigned long long)t % 1000000000ull) +
                             "-" + std::to_string(serial++) + "." + fileExt(target);
    return utf8(path(fileDir(target)) / path(name));
}

bool replaceFile(const std::string &temp, const std::string &target, std::string *err)
{
    std::error_code ec;
    fs::path to = path(target);
    if (fs::is_symlink(to, ec)) {
        const fs::path real = fs::canonical(to, ec);
        if (!ec) to = real;
    }

#if !defined(_WIN32)
    /* On the disk before it takes the old one's name. Otherwise a power cut
     * in the next few seconds can leave the name on an empty file. */
    const int fd = open(temp.c_str(), O_RDONLY);
    if (fd >= 0) { fsync(fd); close(fd); }
#endif

    fs::rename(path(temp), to, ec);
    if (ec == std::errc::cross_device_link) {
        /* The symlink pointed at another disk. Finish the copy beside the
         * real file, then swap there. */
        TempFile there(tempBeside(utf8(to)));
        fs::copy_file(path(temp), path(there.path), ec);
        if (!ec) fs::rename(path(there.path), to, ec);
        if (!ec) { there.keep = true; std::error_code e2; fs::remove(path(temp), e2); }
    }
    if (ec) { *err = "cannot replace " + fileName(target) + ": " + ec.message(); return false; }
    return true;
}

TempFile::~TempFile()
{
    if (keep || path.empty()) return;
    std::error_code ec;
    fs::remove(tg::path(path), ec);
}

} /* namespace tg */
