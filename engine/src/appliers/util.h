// Helpers shared by the appliers.
#pragma once
#include <sys/stat.h>

#include <algorithm>
#include <string>
#include <system_error>
#include <vector>

#include "wc/applier.h"

namespace wc::detail {

inline ApplyError invalid(const std::string& m) { return ApplyError::validation(m); }

// Filesystem errors become ApplyError::Io.
template <class F>
auto io(F&& f) {
    try {
        return f();
    } catch (const std::system_error& e) {
        throw ApplyError::io(e.what());
    }
}

inline void write_with_parents(const fs::path& path, const std::string& data) {
    io([&] {
        if (path.has_parent_path()) make_dirs(path.parent_path());
        write_file(path, data);
        return 0;
    });
}

inline void remove_if_exists(const fs::path& path) {
    io([&] {
        if (fs::exists(path)) fs::remove(path);
        return 0;
    });
}

inline void chmod_quietly(const fs::path& p, mode_t mode) { (void)::chmod(p.c_str(), mode); }

// Run a command whose failure is acceptable.
inline void try_cmd(const std::string& cmd, const std::vector<std::string>& args) {
    try {
        run_cmd(cmd, args);
    } catch (const ApplyError&) {
    }
}

inline bool is_alnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// True if every byte is ASCII alphanumeric or one of `extra`.
inline bool only(const std::string& s, const char* extra) {
    const std::string e = extra;
    return std::all_of(s.begin(), s.end(),
                       [&](char c) { return is_alnum(c) || e.find(c) != std::string::npos; });
}

inline std::string join(const std::vector<std::string>& v, const std::string& sep) {
    std::string out;
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i) out += sep;
        out += v[i];
    }
    return out;
}

inline bool starts_with(const std::string& s, const std::string& p) {
    return s.compare(0, p.size(), p) == 0;
}

inline std::vector<std::string> split_ws(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (const char c : s) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f') {
            if (!cur.empty()) out.push_back(std::move(cur));
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out.push_back(std::move(cur));
    return out;
}

inline std::vector<std::string> lines(const std::string& s) {
    std::vector<std::string> out;
    std::size_t b = 0;
    while (b < s.size()) {
        auto e = s.find('\n', b);
        if (e == std::string::npos) e = s.size();
        auto line = s.substr(b, e - b);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back(std::move(line));
        b = e + 1;
    }
    return out;
}

}  // namespace wc::detail
