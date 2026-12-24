// Drives wcd::App directly against a throw-away sysroot.
#pragma once
#include <gtest/gtest.h>

#include <memory>

#include "api/api.h"
#include "app.h"
#include "fake_istate.h"
#include "support.h"
#include "wc/crypto.h"

namespace test {

using wc::Json;

inline wc::Peripheral peripheral(const std::string& id, const std::string& device, wc::IoKind kind,
                                 Json caps = Json::object()) {
    return {id, device, id, kind, std::move(caps)};
}

inline wc::BoardManifest default_manifest() {
    wc::BoardManifest m;
    m.platform = "zion";
    m.peripherals = {peripheral("can0", "can0", wc::IoKind::Can),
                     peripheral("ttyTHS0", "/dev/ttyTHS0", wc::IoKind::Serial)};
    m.default_alert_rules = {{"disk-full", true, "disk.pct", ">", 90.0, 60, {"ui"}},
                             {"watchdog-reset", true, "boot.watchdog", ">", 0.0, 0, {"ui"}}};
    return m;
}

struct Reply {
    int status = 0;
    std::string body;
    std::string cookie;  // "id=..." from Set-Cookie
    std::map<std::string, std::string> headers;
    Json json() const { return wc::parse_json(body); }
};

// A request body given as text or as JSON.
struct Payload {
    Payload() = default;
    Payload(const char* s) : text(s) {}
    Payload(std::string s) : text(std::move(s)) {}
    Payload(const Json& j) : text(j.dump()) {}
    std::string text;
};

inline constexpr const char* kSetupCode = "K7PXW3MNQA";

inline Json claim_body(const std::string& code = kSetupCode, const std::string& name = "admin") {
    return {{"username", name}, {"password", "password1"}, {"setup_code", code}};
}

struct Client {
    std::string cookie;
    std::string csrf;
};

class Harness {
public:
    explicit Harness(wc::BoardManifest manifest = default_manifest(),
                     std::optional<wc::Schema> schema = std::nullopt) {
        const wc::Sysroot root = dir.sysroot();
        auto state = wcd::build_state(root);
        state->schema = schema ? *schema : wc::Schema::permissive();
        state->manifest = std::move(manifest);
        state->engine =
            std::make_unique<wcd::Engine>(wcd::Engine{wc::ConfigStore(root, state->schema), root});
        state->upload.reset();
        state->istate = std::make_unique<wc::IstateClient>(istate.socket());
        state->settings = std::make_unique<wcd::Settings>(*state->istate);
        state->upload = std::make_unique<wcd::UpdateUpload>(*state->istate);
        istate.configs["networkd"] = "{interfaces: [], dns: {servers: []}}";
        put(dir / "static/index.html", "<html>index</html>");
        put(data("setup-code"), std::string(kSetupCode) + "\n");
        app = std::make_unique<wcd::App>(std::move(state), dir / "static");
    }

    wc::fs::path data(const std::string& rel) const { return dir.sysroot().webconfig_dir() / rel; }

    Reply send(const std::string& method, const std::string& target, const Client& who = {},
               const Payload& body = {}, const std::string& content_type = "application/json",
               const std::map<std::string, std::string>& extra = {}) {
        wcd::Request req;
        req.method = method;
        const auto q = target.find('?');
        req.path = target.substr(0, q);
        if (q != std::string::npos) req.query = target.substr(q + 1);
        req.headers = extra;
        if (!who.cookie.empty()) {
            req.headers["cookie"] = who.cookie;
            req.cookies["id"] = who.cookie.substr(who.cookie.find('=') + 1);
        }
        if (!who.csrf.empty()) req.headers["x-csrf-token"] = who.csrf;
        if (!body.text.empty()) req.headers["content-type"] = content_type;
        req.body = body.text;
        const wcd::Response res = app->handle(req);
        Reply out{res.status, res.body, "", res.headers};
        const auto it = res.headers.find("set-cookie");
        if (it != res.headers.end()) out.cookie = it->second.substr(0, it->second.find(';'));
        return out;
    }

    Client session(const std::string& cookie) {
        Client c{cookie, ""};
        c.csrf = send("GET", "/api/v1/auth/whoami", c).json().value("csrf", "");
        return c;
    }

    Client boot_admin() {
        const Reply r = send("POST", "/api/v1/auth/first-boot", {}, claim_body());
        EXPECT_EQ(r.status, 200) << r.body;
        return session(r.cookie);
    }

    Client login(const std::string& username) {
        const Reply r = send("POST", "/api/v1/auth/login", {},
                             Json{{"username", username}, {"password", "password1"}});
        EXPECT_EQ(r.status, 200) << r.body;
        return session(r.cookie);
    }

    std::string audit(const Client& who) { return send("GET", "/api/v1/logs/audit", who).body; }

    TempDir dir;
    FakeIstate istate;  // stop() it to test an absent device service
    std::unique_ptr<wcd::App> app;
};

inline void add_user(Harness& h, const Client& admin, const std::string& name,
                     const std::string& role) {
    const auto r = h.send("POST", "/api/v1/system/users", admin,
                          Json{{"username", name}, {"password", "password1"}, {"role", role}});
    ASSERT_EQ(r.status, 200) << r.body;
}

}  // namespace test
