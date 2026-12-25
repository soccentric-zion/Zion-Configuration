#include "wc/sqlite.h"

#include <fcntl.h>
#include <unistd.h>

namespace wc::sql {

Connection::Connection(const fs::path& path) {
    // SQLite would create it world-readable; its journal copies this mode.
    const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd >= 0) ::close(fd);
    sqlite3* raw = nullptr;
    const int rc = sqlite3_open(path.c_str(), &raw);
    db_.reset(raw);
    if (rc != SQLITE_OK) throw Error(raw ? sqlite3_errmsg(raw) : "cannot open database");
    // The daemon opens one connection per operation from several threads.
    sqlite3_busy_timeout(raw, 5000);
    // What was answered as stored survives a power cut.
    exec("PRAGMA synchronous = FULL;");
}

void Connection::exec(const std::string& script) {
    if (sqlite3_exec(db_.get(), script.c_str(), nullptr, nullptr, nullptr) != SQLITE_OK)
        throw Error(sqlite3_errmsg(db_.get()));
}

Statement::Statement(sqlite3* db, const std::string& text) : db_(db) {
    sqlite3_stmt* raw = nullptr;
    check(sqlite3_prepare_v2(db, text.c_str(), -1, &raw, nullptr));
    stmt_.reset(raw);
}

void Statement::check(int rc) const {
    if (rc != SQLITE_OK) throw Error(sqlite3_errmsg(db_));
}

Statement& Statement::bind(int i, const std::string& v) {
    check(
        sqlite3_bind_text(stmt_.get(), i, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT));
    return *this;
}
Statement& Statement::bind(int i, const std::optional<std::string>& v) {
    if (v) return bind(i, *v);
    check(sqlite3_bind_null(stmt_.get(), i));
    return *this;
}
Statement& Statement::bind(int i, std::int64_t v) {
    check(sqlite3_bind_int64(stmt_.get(), i, v));
    return *this;
}

bool Statement::step() {
    const int rc = sqlite3_step(stmt_.get());
    if (rc == SQLITE_ROW) return true;
    if (rc == SQLITE_DONE) return false;
    throw Error(sqlite3_errmsg(db_));
}

std::string Statement::text(int col) const {
    const auto* p = sqlite3_column_text(stmt_.get(), col);
    if (!p) return {};
    return std::string(reinterpret_cast<const char*>(p),
                       static_cast<std::size_t>(sqlite3_column_bytes(stmt_.get(), col)));
}
std::optional<std::string> Statement::opt_text(int col) const {
    if (sqlite3_column_type(stmt_.get(), col) == SQLITE_NULL) return std::nullopt;
    return text(col);
}
std::int64_t Statement::integer(int col) const { return sqlite3_column_int64(stmt_.get(), col); }

}  // namespace wc::sql
