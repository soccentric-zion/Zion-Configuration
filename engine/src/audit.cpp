#include "wc/audit.h"

#include <cerrno>
#include <cstdio>
#include <deque>
#include <memory>
#include <sstream>
#include <system_error>

#include "wc/sqlite.h"

namespace wc {

namespace {
sql::Connection open_db(const fs::path& path) {
    if (path.has_parent_path()) make_dirs(path.parent_path());
    sql::Connection conn(path);
    conn.exec(
        "CREATE TABLE IF NOT EXISTS audit_entries ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " ts TEXT NOT NULL, user TEXT NOT NULL, action TEXT NOT NULL, detail TEXT);");
    return conn;
}

// Invalid UTF-8 in a user-supplied detail must not stop auditing.
std::string line_of(const AuditEntry& e) {
    return Json(e).dump(-1, ' ', false, Json::error_handler_t::replace);
}
}  // namespace

void to_json(Json& j, const AuditEntry& v) {
    j = {{"ts", v.ts}, {"user", v.user}, {"action", v.action}};
    if (v.detail) j["detail"] = *v.detail;
}
void from_json(const Json& j, AuditEntry& v) {
    expect_object(j);
    required(j, "ts", v.ts);
    required(j, "user", v.user);
    required(j, "action", v.action);
    field(j, "detail", v.detail);
}

void AuditLog::append(const AuditEntry& entry) const {
    if (path_.extension() == ".db") {
        auto conn = open_db(path_);
        conn.prepare(
                "INSERT INTO audit_entries (ts, user, action, detail) VALUES (?1, ?2, ?3, ?4)")
            .bind(1, entry.ts)
            .bind(2, entry.user)
            .bind(3, entry.action)
            .bind(4, entry.detail)
            .run();
        auto count = conn.prepare("SELECT COUNT(*) FROM audit_entries");
        count.step();
        const auto n = count.integer(0);
        if (n > 10000)
            conn.prepare(
                    "DELETE FROM audit_entries WHERE id IN"
                    " (SELECT id FROM audit_entries ORDER BY id LIMIT ?1)")
                .bind(1, n - 8000)
                .run();
        return;
    }
    if (path_.has_parent_path()) make_dirs(path_.parent_path());
    {
        struct Closer {
            void operator()(std::FILE* f) const { std::fclose(f); }
        };
        std::unique_ptr<std::FILE, Closer> f(std::fopen(path_.c_str(), "ab"));
        const std::string line = line_of(entry) + "\n";
        if (!f || std::fwrite(line.data(), 1, line.size(), f.get()) != line.size())
            throw std::system_error(errno, std::generic_category(), path_.string());
    }
    // Rotate: keep the newest entries within 4/5 of the limit.
    if (fs::file_size(path_) <= max_bytes_) return;
    std::deque<std::string> lines;
    std::uint64_t total = 0;
    for (const auto& e : read_all()) {
        lines.push_back(line_of(e));
        total += lines.back().size() + 1;
    }
    const std::uint64_t target = max_bytes_ * 4 / 5;
    while (total > target && !lines.empty()) {
        total -= lines.front().size() + 1;
        lines.pop_front();
    }
    std::string out;
    for (const auto& l : lines) out += l + "\n";
    write_file(path_, out);
}

std::vector<AuditEntry> AuditLog::read_all() const {
    std::vector<AuditEntry> out;
    if (path_.extension() == ".db") {
        auto conn = open_db(path_);
        auto st =
            conn.prepare("SELECT ts, user, action, detail FROM audit_entries ORDER BY id");
        while (st.step()) out.push_back({st.text(0), st.text(1), st.text(2), st.opt_text(3)});
        return out;
    }
    if (!fs::exists(path_)) return out;
    std::istringstream in(read_file(path_));
    std::string line;
    while (std::getline(in, line)) {
        if (trim(line).empty()) continue;
        try {
            out.push_back(parse_as<AuditEntry>(parse_json(line)));
        } catch (const JsonError&) {
            // skip a corrupt line
        }
    }
    return out;
}

}  // namespace wc
