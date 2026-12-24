#pragma once
#include <filesystem>
#include <optional>
#include <string>

namespace wc {

namespace fs = std::filesystem;

// All throw std::system_error on failure.
std::string read_file(const fs::path& p);
void write_file(const fs::path& p, const std::string& data);
// Mode 0600, replaced atomically and flushed: a power cut leaves the old or the
// new content, never a part.
void write_private_file(const fs::path& p, const std::string& data);
// The same, but never replaces a file: false when `p` exists already.
bool create_private_file(const fs::path& p, const std::string& data);
std::optional<std::string> try_read_file(const fs::path& p);
void make_dirs(const fs::path& p);
std::string trim(const std::string& s);

}  // namespace wc
