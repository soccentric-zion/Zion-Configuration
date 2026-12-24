// The Drogon transport: TLS and plain listeners, SSE and background timers.
#pragma once
#include <cstdint>

#include "app.h"

namespace wcd {

struct ServerOptions {
    std::uint16_t tls_port = 8443;
    std::uint16_t plain_port = 8080;  // only redirects to TLS; 0 disables
    wc::fs::path cert;
    wc::fs::path key;
};

void serve(App& app, const ServerOptions& options);

}  // namespace wcd
