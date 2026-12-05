// webconfigd: the on-device WebConfig daemon. HTTP (here), then the config
// engine, then the board manifest.
#include <malloc.h>

#include <cstdlib>

#include <spdlog/cfg/helpers.h>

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

}  // namespace

int main() {
    // Return large blocks (password hashing, uploads) to the kernel when freed.
    // Left alone, glibc raises this threshold and keeps them resident.
    mallopt(M_MMAP_THRESHOLD, 128 * 1024);
    mallopt(M_ARENA_MAX, 2);
    // RUST_LOG is still honoured so existing device environment files keep working.
    spdlog::cfg::helpers::load_levels(env_or("RUST_LOG", env_or("WEBCONFIG_LOG", "info")));
    try {
        const std::string root_dir = env_or("WEBCONFIG_SYSROOT", "");
        const wc::Sysroot root = root_dir.empty() ? wc::Sysroot() : wc::Sysroot(root_dir);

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
        options.serve_plain = env_or("WEBCONFIG_PLAIN_HTTP", "") == "1";
        wcd::ensure_self_signed(options.cert, options.key,
                                env_or("WEBCONFIG_HOSTNAME", "webconfig"));
        wcd::serve(app, options);
        // Background threads still refer to `app`; end the process without
        // running destructors under them. SQLite commits are already durable.
        std::_Exit(0);
    } catch (const std::exception& e) {
        spdlog::critical("startup failed: {}", e.what());
        return 1;
    }
    return 0;
}
