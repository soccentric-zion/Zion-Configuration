#include "wc/fs.h"

#include <cerrno>
#include <cstdio>
#include <memory>
#include <system_error>

namespace wc {

namespace {
struct Closer {
    void operator()(std::FILE* f) const { std::fclose(f); }
};
using File = std::unique_ptr<std::FILE, Closer>;

[[noreturn]] void fail(const fs::path& p) {
    throw std::system_error(errno ? errno : EIO, std::generic_category(), p.string());
}
}  // namespace

std::string read_file(const fs::path& p) {
    errno = 0;
    File f(std::fopen(p.c_str(), "rb"));
    if (!f) fail(p);
    std::string out;
    char buf[65536];
    std::size_t n = 0;
    // procfs/sysfs report size 0, so read until EOF rather than by size.
    while ((n = std::fread(buf, 1, sizeof buf, f.get())) > 0) out.append(buf, n);
    if (std::ferror(f.get())) fail(p);
    return out;
}

std::optional<std::string> try_read_file(const fs::path& p) {
    try {
        return read_file(p);
    } catch (const std::system_error&) {
        return std::nullopt;
    }
}

void write_file(const fs::path& p, const std::string& data) {
    errno = 0;
    File f(std::fopen(p.c_str(), "wb"));
    if (!f) fail(p);
    if (std::fwrite(data.data(), 1, data.size(), f.get()) != data.size()) fail(p);
    if (std::fflush(f.get()) != 0) fail(p);
}

void make_dirs(const fs::path& p) { fs::create_directories(p); }

std::string trim(const std::string& s) {
    const char* ws = " \t\r\n\v\f";
    const auto b = s.find_first_not_of(ws);
    if (b == std::string::npos) return {};
    return s.substr(b, s.find_last_not_of(ws) - b + 1);
}

}  // namespace wc
