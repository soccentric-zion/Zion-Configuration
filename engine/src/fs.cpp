#include "wc/fs.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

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

namespace {

bool put_private_file(const fs::path& p, const std::string& data, bool replace) {
    fs::path tmp = p;
    tmp += ".new";
    const auto sync_close = [](int fd) {
        const bool synced = ::fsync(fd) == 0;
        return ::close(fd) == 0 && synced;
    };
    errno = 0;
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) fail(tmp);
    bool ok = ::fchmod(fd, 0600) == 0;
    std::size_t done = 0;
    while (ok && done < data.size()) {
        const ssize_t n = ::write(fd, data.data() + done, data.size() - done);
        if (n > 0)
            done += static_cast<std::size_t>(n);
        else
            ok = n < 0 && errno == EINTR;
    }
    ok = sync_close(fd) && ok;
    if (!ok || ::renameat2(AT_FDCWD, tmp.c_str(), AT_FDCWD, p.c_str(),
                           replace ? 0 : RENAME_NOREPLACE) != 0) {
        const int why = errno;
        ::unlink(tmp.c_str());
        if (ok && !replace && why == EEXIST) return false;
        errno = why;
        fail(p);
    }
    const auto parent = p.has_parent_path() ? p.parent_path() : fs::path(".");
    const int dir = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir < 0 || !sync_close(dir)) fail(parent);
    return true;
}

}  // namespace

void write_private_file(const fs::path& p, const std::string& data) {
    put_private_file(p, data, true);
}

bool create_private_file(const fs::path& p, const std::string& data) {
    return put_private_file(p, data, false);
}

void make_dirs(const fs::path& p) { fs::create_directories(p); }

std::string trim(const std::string& s) {
    const char* ws = " \t\r\n\v\f";
    const auto b = s.find_first_not_of(ws);
    if (b == std::string::npos) return {};
    return s.substr(b, s.find_last_not_of(ws) - b + 1);
}

}  // namespace wc
