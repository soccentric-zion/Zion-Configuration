// Shared test helpers: a temporary directory that removes itself.
#pragma once
#include <cstdlib>
#include <stdexcept>
#include <string>

#include "wc/fs.h"
#include "wc/sysroot.h"

namespace test {

class TempDir {
public:
    TempDir() {
        std::string pattern = (wc::fs::temp_directory_path() / "wc-test-XXXXXX").string();
        if (!::mkdtemp(pattern.data())) throw std::runtime_error("mkdtemp failed");
        path_ = pattern;
    }
    ~TempDir() {
        std::error_code ec;
        wc::fs::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    const wc::fs::path& path() const { return path_; }
    wc::fs::path operator/(const std::string& rel) const { return path_ / rel; }
    wc::Sysroot sysroot() const { return wc::Sysroot(path_); }

private:
    wc::fs::path path_;
};

inline void put(const wc::fs::path& p, const std::string& text) {
    wc::make_dirs(p.parent_path());
    wc::write_file(p, text);
}

inline std::string slurp(const wc::fs::path& p) { return wc::read_file(p); }

inline bool has(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

inline wc::fs::path repo(const std::string& rel) {
    return wc::fs::path(WEBCONFIG_SOURCE_DIR) / rel;
}

}  // namespace test
