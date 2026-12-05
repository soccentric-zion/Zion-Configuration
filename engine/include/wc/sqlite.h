// Minimal RAII wrapper over the SQLite C API.
#pragma once
#include <sqlite3.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include "wc/fs.h"

namespace wc::sql {

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class Statement {
public:
    Statement(sqlite3* db, const std::string& text);
    Statement& bind(int i, const std::string& v);
    Statement& bind(int i, const std::optional<std::string>& v);
    Statement& bind(int i, std::int64_t v);
    Statement& bind_real(int i, double v);  // NaN is stored as NULL by SQLite
    bool step();                            // true while a row is available
    void run() {
        while (step()) {
        }
    }
    std::string text(int col) const;
    std::optional<std::string> opt_text(int col) const;
    std::int64_t integer(int col) const;
    double real(int col) const { return sqlite3_column_double(stmt_.get(), col); }

private:
    struct Finalize {
        void operator()(sqlite3_stmt* s) const { sqlite3_finalize(s); }
    };
    void check(int rc) const;
    sqlite3* db_;
    std::unique_ptr<sqlite3_stmt, Finalize> stmt_;
};

class Connection {
public:
    explicit Connection(const fs::path& path);
    void exec(const std::string& script);
    Statement prepare(const std::string& text) { return Statement(db_.get(), text); }

private:
    struct Close {
        void operator()(sqlite3* d) const { sqlite3_close(d); }
    };
    std::unique_ptr<sqlite3, Close> db_;
};

// Rolls back unless commit() was called.
class Transaction {
public:
    explicit Transaction(Connection& c) : c_(c) { c_.exec("BEGIN IMMEDIATE"); }
    ~Transaction() {
        if (!done_) {
            try {
                c_.exec("ROLLBACK");
            } catch (const Error&) {
                // nothing useful to do while unwinding
            }
        }
    }
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    void commit() {
        c_.exec("COMMIT");
        done_ = true;
    }

private:
    Connection& c_;
    bool done_ = false;
};

inline Statement& Statement::bind_real(int i, double v) {
    check(sqlite3_bind_double(stmt_.get(), i, v));
    return *this;
}

}  // namespace wc::sql
