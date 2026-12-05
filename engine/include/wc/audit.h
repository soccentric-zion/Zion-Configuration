// Append-only audit log (SQLite when the path ends .db, else JSON lines).
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "wc/fs.h"
#include "wc/json_util.h"

namespace wc {

struct AuditEntry {
    std::string ts;
    std::string user;
    std::string action;
    std::optional<std::string> detail;
};
void to_json(Json& j, const AuditEntry& v);  // omits an absent detail
void from_json(const Json& j, AuditEntry& v);

class AuditLog {
public:
    AuditLog(fs::path path, std::uint64_t max_bytes)
        : path_(std::move(path)), max_bytes_(max_bytes) {}

    void append(const AuditEntry& entry) const;  // throws std::runtime_error
    std::vector<AuditEntry> read_all() const;
    const fs::path& path() const { return path_; }

private:
    fs::path path_;
    std::uint64_t max_bytes_;
};

}  // namespace wc
