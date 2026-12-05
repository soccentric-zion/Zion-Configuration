// The Drogon transport: TLS and plain listeners, SSE and background timers.
#pragma once
#include <cstdint>

#include "app.h"

namespace wcd {

struct ServerOptions {
    std::uint16_t tls_port = 8443;
    std::uint16_t plain_port = 8080;  // 0 disables
    bool serve_plain = false;         // serve on plain_port instead of redirecting
    wc::fs::path cert;
    wc::fs::path key;
};

void serve(App& app, const ServerOptions& options);

}  // namespace wcd
