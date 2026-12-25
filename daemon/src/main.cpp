// webconfigd: the on-device WebConfig daemon. HTTP (here), then the config
// engine, then the board manifest.
#include <malloc.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>

#include <spdlog/async.h>
#include <spdlog/cfg/helpers.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include "server.h"
#include "tls.h"
#include "wc/log.h"

namespace {

std::string env_or(const char* name, const std::string& fallback) {
    const char* v = std::getenv(name);
    return v ? v : fallback;
}

std::uint16_t env_port(const char* name, std::uint16_t fallback) {
    const std::string s = env_or(name, "");
    if (s.empty() || s.size() > 5 || s.find_first_not_of("0123456789") != std::string::npos)
        return fallback;
    const unsigned long v = std::stoul(s);
    return v > 65535 ? fallback : static_cast<std::uint16_t>(v);
}

std::string own_hostname() {
    char name[256] = "";
    if (gethostname(name, sizeof name - 1) != 0) return {};
    return name;
}

// Files from before every file was private.
void make_private(const wc::fs::path& dir) {
    using wc::fs::perms;
    std::error_code ec;
    wc::fs::permissions(dir, perms::owner_all, ec);
    for (wc::fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end;
         it.increment(ec)) {
        std::error_code ignored;
        if (it->is_symlink(ignored)) continue;
        const bool sub = it->is_directory(ignored);
        wc::fs::permissions(
            it->path(), sub ? perms::owner_all : perms::owner_read | perms::owner_write, ignored);
        if (ignored)
            spdlog::warn("cannot make {} private: {}", it->path().string(), ignored.message());
    }
}

}  // namespace

int main() {
    // Accounts, keys and settings: nothing this daemon creates is for others.
    ::umask(0077);
    // Return large blocks (password hashing, uploads) to the kernel when freed.
    // Left alone, glibc raises this threshold and keeps them resident.
    mallopt(M_MMAP_THRESHOLD, 128 * 1024);
    mallopt(M_ARENA_MAX, 2);
    // A request must not wait for the journal, which can wait for a busy card.
    // When the queue is full the oldest messages are lost.
    auto log_writer = std::make_shared<spdlog::details::thread_pool>(1024, 1);
    spdlog::set_default_logger(std::make_shared<spdlog::async_logger>(
        "", std::make_shared<spdlog::sinks::stdout_color_sink_mt>(), log_writer,
        spdlog::async_overflow_policy::overrun_oldest));
    // RUST_LOG is still honoured so existing device environment files keep working.
    spdlog::cfg::helpers::load_levels(env_or("RUST_LOG", env_or("WEBCONFIG_LOG", "info")));
    try {
        const std::string root_dir = env_or("WEBCONFIG_SYSROOT", "");
        const wc::Sysroot root = root_dir.empty() ? wc::Sysroot() : wc::Sysroot(root_dir);

        wc::make_dirs(root.webconfig_dir());
        make_private(root.webconfig_dir());

        std::string static_dir = env_or("WEBCONFIG_STATIC_DIR", "");
        if (static_dir.empty())
            static_dir = wc::fs::exists("/usr/share/webconfig/static")
                             ? "/usr/share/webconfig/static"
                             : "frontend";

        wcd::App app(wcd::build_state(root), static_dir);

        wcd::ServerOptions options;
        options.cert = root.webconfig_dir() / "cert.pem";
        options.key = root.webconfig_dir() / "key.pem";
        options.tls_port = env_port("WEBCONFIG_PORT", 8443);
        options.plain_port = env_port("WEBCONFIG_PLAIN_PORT", 8080);
        options.hostname = env_or("WEBCONFIG_HOSTNAME", own_hostname());
        wcd::ensure_self_signed(options.cert, options.key, options.hostname);
        wcd::serve(app, options);
        // Background threads still refer to `app`; end the process without
        // running destructors under them. SQLite commits are already durable.
        log_writer.reset();  // writes what is queued
        std::_Exit(0);
    } catch (const std::exception& e) {
        spdlog::critical("startup failed: {}", e.what());
        return 1;
    }
    return 0;
}
