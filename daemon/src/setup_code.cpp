#include "setup_code.h"

#include <algorithm>

#include "http.h"
#include "wc/crypto.h"
#include "wc/log.h"
#include "wc/sqlite.h"

namespace wcd {
namespace {

constexpr std::size_t kCodeLength = 10;
constexpr const char* kTable =
    "CREATE TABLE IF NOT EXISTS setup_attempts (id INTEGER PRIMARY KEY CHECK (id = 1),"
    " failed INTEGER NOT NULL);";

// Empty when the file is missing or holds nothing usable.
std::string read_code(const wc::fs::path& file) {
    const auto raw = wc::try_read_file(file);
    std::string code = raw ? wc::trim(*raw) : std::string();
    // The console shows only codes of these characters.
    const bool whole =
        code.size() >= kCodeLength && std::all_of(code.begin(), code.end(), [](char c) {
            return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        });
    return whole ? code : std::string();
}

std::int64_t failed_tries(wc::sql::Connection& conn) {
    conn.exec(kTable);
    auto q = conn.prepare("SELECT failed FROM setup_attempts WHERE id = 1");
    return q.step() ? q.integer(0) : 0;
}

void clear_tries(const wc::fs::path& db) {
    try {
        wc::sql::Connection conn(db);
        conn.exec(std::string(kTable) + "DELETE FROM setup_attempts;");
    } catch (const wc::sql::Error& e) {
        spdlog::warn("cannot clear the setup try count: {}", e.what());
    }
}

std::string new_code() {
    // No 0/O or 1/I: the code is read off a console and typed. 32 symbols, so
    // a byte maps onto them without bias.
    static const std::string symbols = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    std::string code;
    for (const char b : wc::random_bytes(kCodeLength))
        code += symbols[static_cast<unsigned char>(b) % 32];
    return code;
}

}  // namespace

SetupCode::SetupCode(wc::fs::path file, wc::fs::path db, std::chrono::seconds pause)
    : file_(std::move(file)),
      db_(std::move(db)),
      pause_(pause),
      paused_at_(std::chrono::steady_clock::now()) {}

bool SetupCode::available() const { return !read_code(file_).empty(); }

bool SetupCode::damaged() const {
    std::error_code ec;
    return wc::fs::exists(file_, ec) && !available();
}

void SetupCode::check(const std::string& given) {
    const std::string code = read_code(file_);
    if (code.empty()) {
        spdlog::error("first-boot refused: no setup code at {}", file_.string());
        throw ApiError::not_ready(
            "this device has no setup code, so an administrator cannot be created; restart it and "
            "read the code on the serial console");
    }
    std::int64_t failed = 0;
    try {
        wc::sql::Connection conn(db_);
        failed = failed_tries(conn);
        if (failed > 0 && failed % kTriesPerRound == 0) {
            const auto waited = std::chrono::steady_clock::now() - paused_at_;
            if (waited < pause_) {
                const auto left =
                    std::chrono::duration_cast<std::chrono::seconds>(pause_ - waited).count() + 1;
                throw ApiError(
                    429, "too many wrong setup codes; try again in " + std::to_string(left) + " s");
            }
        }
        ++failed;
        conn.prepare("INSERT OR REPLACE INTO setup_attempts (id, failed) VALUES (1, ?1)")
            .bind(1, failed)
            .run();
    } catch (const wc::sql::Error& e) {
        spdlog::error("first-boot refused: cannot count tries: {}", e.what());
        throw ApiError::internal();
    }
    // Hashes have equal length, so the comparison leaks neither length nor content.
    if (wc::constant_time_equal(wc::sha256(wc::trim(given)), wc::sha256(code))) return;
    spdlog::warn("wrong setup code (failed tries: {})", failed);
    const auto left = kTriesPerRound - failed % kTriesPerRound;
    if (left == kTriesPerRound) {
        paused_at_ = std::chrono::steady_clock::now();
        throw ApiError(403, "wrong setup code; wait " + std::to_string(pause_.count()) +
                                " s before the next try");
    }
    throw ApiError(403, "wrong setup code; " + std::to_string(left) +
                            (left == 1 ? " try" : " tries") + " left before a pause");
}

void SetupCode::retire() {
    std::error_code ec;
    if (!wc::fs::remove(file_, ec) && ec)
        spdlog::error("cannot delete the used setup code {}: {}", file_.string(), ec.message());
    clear_tries(db_);
}

void SetupCode::renew() {
    wc::write_private_file(file_, new_code() + "\n");
    clear_tries(db_);
}

bool SetupCode::create_missing() {
    std::error_code ec;
    if (!creates_missing || wc::fs::exists(file_, ec) || ec) return false;
    if (!wc::create_private_file(file_, new_code() + "\n")) return false;
    spdlog::warn("the setup code file was missing; wrote a new code");
    return true;
}

}  // namespace wcd
