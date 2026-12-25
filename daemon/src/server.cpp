#include "server.h"

#include <arpa/inet.h>
#include <drogon/drogon.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <trantor/utils/ConcurrentTaskQueue.h>
#include <unistd.h>

#include <thread>

#include "tls.h"
#include "wc/log.h"

namespace wcd {
namespace {

using drogon::HttpRequestPtr;
using drogon::HttpResponsePtr;
using Callback = std::function<void(const HttpResponsePtr&)>;

Request convert(const HttpRequestPtr& in) {
    Request out;
    out.method = in->methodString();
    // HEAD is routed like GET by Drogon, which reports it as HEAD here.
    out.path = in->getOriginalPath();
    out.query = in->query();
    for (const auto& [k, v] : in->headers()) out.headers[k] = v;
    for (const auto& [k, v] : in->getCookies()) out.cookies[k] = v;
    out.body = in->body();
    out.secure = in->isOnSecureConnection();
    return out;
}

void start_stream(App& app, std::function<void(const SendEvent&)> run,
                  drogon::ResponseStreamPtr stream) {
    std::thread([&app, run = std::move(run),
                 s = std::shared_ptr<drogon::ResponseStream>(std::move(stream))] {
        try {
            run([&s](const std::string& chunk) { return s->send(chunk); });
        } catch (const std::exception& e) {
            spdlog::warn("event stream: {}", e.what());
        }
        s->close();
        --app.state().sse_connections;
    }).detach();
}

HttpResponsePtr convert(App& app, const Response& in) {
    HttpResponsePtr out;
    if (in.stream && ++app.state().sse_connections <= kMaxSseConnections) {
        out = drogon::HttpResponse::newAsyncStreamResponse(
            [&app, run = in.stream](drogon::ResponseStreamPtr s) {
                start_stream(app, run, std::move(s));
            },
            true);
    } else if (in.stream) {
        --app.state().sse_connections;
        out = drogon::HttpResponse::newHttpResponse();
        out->setStatusCode(drogon::k503ServiceUnavailable);
        out->setContentTypeString("application/json");
        out->setBody(R"({"error":"too many active event streams; try again shortly"})");
        return out;
    } else {
        out = drogon::HttpResponse::newHttpResponse();
        out->setBody(in.body);
    }
    out->setStatusCode(static_cast<drogon::HttpStatusCode>(in.status));
    if (!in.content_type.empty())
        out->setContentTypeString(in.content_type);
    else
        out->setContentTypeCode(drogon::CT_NONE);
    for (const auto& [k, v] : in.headers) out->addHeader(k, v);
    return out;
}

bool plain_port_free(std::uint16_t port) {
    const int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    const int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    const bool ok = bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0;
    close(fd);
    return ok;
}

}  // namespace

void serve(App& app, const ServerOptions& options) {
    auto& server = drogon::app();
    // Requests run off the network loop. Changes run one at a time, except
    // password checks, which sleep for the back-off, pairing, which waits for
    // HQ, and device settings, which wait until they are applied. Reads run in
    // parallel: one that waits for the device service holds up no other. The
    // session check has its own thread, and so have the files of the UI, which
    // come from the disk.
    static trantor::ConcurrentTaskQueue change_queue(1, "change");
    static trantor::ConcurrentTaskQueue slow_queue(4, "slow");
    static trantor::ConcurrentTaskQueue read_queue(8, "read");
    static trantor::ConcurrentTaskQueue session_queue(1, "session");
    static trantor::ConcurrentTaskQueue file_queue(2, "files");
    // A piece of an update waits here until istate has taken the one before.
    static trantor::ConcurrentTaskQueue upload_queue(1, "upload");

    const std::uint16_t tls_port = options.tls_port;
    // Redirect plain HTTP, and refuse unwanted bodies, before they are read.
    server.registerPreRoutingAdvice([&app, tls_port](const HttpRequestPtr& req, Callback&& done,
                                                     drogon::AdviceChainCallback&& next) {
        if (!req->isOnSecureConnection()) {
            std::string target = req->getOriginalPath();
            if (!req->query().empty()) target += "?" + req->query();
            auto res = drogon::HttpResponse::newHttpResponse();
            res->setStatusCode(drogon::k308PermanentRedirect);
            res->addHeader("location", https_redirect_location(req->getHeader("host"), target,
                                                               tls_port, req->localAddr().toIp()));
            res->addHeader("cache-control", "no-store");
            // Whatever body follows was sent in the clear; do not read it.
            res->setCloseConnection(true);
            done(res);
            return;
        }
        std::size_t length = 0;
        const std::string& header = req->getHeader("content-length");
        if (!header.empty()) length = std::strtoull(header.c_str(), nullptr, 10);
        Request head = convert(req);
        head.body = {};
        if (const auto refused = app.check_headers(head, length)) {
            done(convert(app, *refused));
            return;
        }
        next();
    });

    const auto handler = [&app](const HttpRequestPtr& req, Callback&& done) {
        const std::string& path = req->path();
        const auto under = [&path](const char* prefix) { return path.rfind(prefix, 0) == 0; };
        const bool read = req->method() == drogon::Get || req->method() == drogon::Head;
        auto& queue =
            !under("/api/")                                                    ? file_queue
            : path == "/api/v1/auth/whoami" || path == "/api/v1/auth/logout"   ? session_queue
            : read                                                             ? read_queue
            : req->method() == drogon::Put && under("/api/v1/updates/upload/") ? upload_queue
            : path == "/api/v1/auth/login" || path == "/api/v1/hq/pair" || under("/api/v1/settings")
                ? slow_queue
                : change_queue;
        queue.runTaskInQueue(
            [&app, req, done = std::move(done)] { done(convert(app, app.handle(convert(req)))); });
    };
    server.registerHandlerViaRegex(
        "/.*", handler, {drogon::Get, drogon::Post, drogon::Put, drogon::Delete, drogon::Patch});

    server.addListener("0.0.0.0", tls_port, true, options.cert.string(), options.key.string());
    spdlog::info("webconfigd listening on https://0.0.0.0:{} (platform={})", tls_port,
                 app.state().manifest.platform);
    if (options.plain_port != 0) {
        if (plain_port_free(options.plain_port)) {
            server.addListener("0.0.0.0", options.plain_port);
            spdlog::info("webconfigd redirects http on port {} to https", options.plain_port);
        } else {
            spdlog::warn("plain http listener disabled (could not bind port {})",
                         options.plain_port);
        }
    }

    // Drogon buffers large bodies to files here.
    const auto spool = app.state().engine->sysroot.webconfig_dir() / "spool";
    server.setUploadPath(spool.string());
    server.setClientMaxBodySize(8 * 1024 * 1024 + 4096);  // the largest route limit
    server.setClientMaxMemoryBodySize(kUploadPiece);      // update pieces never touch the disk
    server.setThreadNum(1);
    server.enableRequestStream();
    server.enableServerHeader(false);
    // Network-library messages go through our logger. A peer that hangs up
    // before our TLS shutdown is routine, though trantor calls it fatal.
    server.setLogLevel(trantor::Logger::kWarn);
    trantor::Logger::setOutputFunction(
        [](const char* msg, const std::uint64_t len) {
            std::string line(msg, len);
            while (!line.empty() && line.back() == '\n') line.pop_back();
            if (line.find("sockets::shutdownWrite") != std::string::npos)
                spdlog::debug("{}", line);
            else
                spdlog::warn("{}", line);
        },
        [] {});

    // Certificate renewal, also once the clock turns out to have been wrong.
    std::thread([options] {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::minutes(1));
            try {
                if (ensure_self_signed(options.cert, options.key, options.hostname))
                    drogon::app().reloadSSLFiles();
            } catch (const std::exception& e) {
                spdlog::error("certificate renewal: {}", e.what());
            }
        }
    }).detach();
    std::thread([&app] {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(5));
            try {
                app.alert_tick(now_secs());
            } catch (const std::exception& e) {
                spdlog::error("alert timer: {}", e.what());
            }
        }
    }).detach();

    server.run();
}

}  // namespace wcd
