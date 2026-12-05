#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>

#include "api.h"
#include "wc/applier.h"

namespace wcd::api::services {
namespace {

void guard_allowed(const Ctx& c, const std::string& unit) {
    const auto& allow = c.app.manifest.service_allowlist;
    if (std::find(allow.begin(), allow.end(), unit) == allow.end())
        throw ApiError::bad_request("unit not in allowlist");
}

// Runs a unit action and audits its outcome, success or not.
template <class F>
void audited(const Ctx& c, const char* action, const std::string& label, F&& f) {
    try {
        f();
    } catch (const SystemdError& e) {
        c.audit(action, label + ": failed (" + e.what() + ")");
        throw;
    }
    c.audit(action, label + ": ok");
}

Response unit_action(Ctx& c, const char* action, void (Systemd::*verb)(const std::string&)) {
    c.require_mutate_apps(action);
    const auto& unit = c.params[0];
    guard_allowed(c, unit);
    audited(c, action, unit, [&] { (c.app.systemd.get()->*verb)(unit); });
    return json_response({{"ok", true}});
}

bool tcp_reachable(const std::string& host, std::uint16_t port) {
    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* list = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &list) != 0) return false;
    bool ok = false;
    for (addrinfo* a = list; a && !ok; a = a->ai_next) {
        const int fd = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
        if (fd < 0) continue;
        const timeval timeout{10, 0};  // bounds connect() on Linux
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
        ok = connect(fd, a->ai_addr, a->ai_addrlen) == 0;
        close(fd);
    }
    freeaddrinfo(list);
    return ok;
}

bool valid_hook_target(const std::string& t) {
    if (t.empty() || t.size() > 128 || t.front() == '-') return false;
    return std::all_of(t.begin(), t.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '.' || c == '_' || c == '-' || c == '@';
    });
}

std::vector<std::string> run_apply_hooks(const Ctx& c, const std::string& id) {
    std::vector<std::pair<std::string, std::string>> pairs;
    for (const auto& [stem, d] : c.app.schema.descriptors()) {
        if (stem != id || !starts_with(d.id, "app:")) continue;
        for (const auto& group : d.groups) {
            for (const auto& f : group.fields) {
                if (!f.apply_hook || !valid_hook_target(f.apply_hook->target)) continue;
                const std::pair<std::string, std::string> p{f.apply_hook->kind,
                                                            f.apply_hook->target};
                if (std::find(pairs.begin(), pairs.end(), p) == pairs.end()) pairs.push_back(p);
            }
        }
        break;
    }
    std::vector<std::string> ran;
    const auto live = [&](const std::string& cmd,
                          const std::vector<std::string>& args) -> std::string {
        if (!c.root().is_real_root()) return "skipped (fake sysroot)";
        try {
            wc::run_cmd(cmd, args);
            return "ok";
        } catch (const wc::ApplyError& e) {
            return std::string("err:") + e.what();
        }
    };
    for (const auto& [kind, target] : pairs) {
        std::string outcome;
        if (kind == "restart") {
            try {
                c.app.systemd->restart(target);
                outcome = "true";
            } catch (const SystemdError&) {
                outcome = "false";
            }
        } else if (kind == "reload") {
            outcome = live("systemctl", {"reload", target});
        } else if (kind == "sighup") {
            outcome = live("pkill", {"-HUP", "-x", target});
        } else {
            outcome = "unknown hook kind " + kind;
        }
        ran.push_back(kind + " " + target + ": " + outcome);
    }
    return ran;
}

Json descriptor_list(const Ctx& c) {
    Json out = Json::array();
    for (const auto& [id, d] : c.app.schema.descriptors())
        out.push_back({{"id", id}, {"descriptor", Json(d)}});
    return out;
}

}  // namespace

Response list(Ctx& c) {
    Json out = Json::array();
    for (const auto& unit : c.app.manifest.service_allowlist) {
        Json status = nullptr;
        try {
            status = Json(c.app.systemd->status(unit));
        } catch (const SystemdError&) {
            // reported as null
        }
        out.push_back({{"unit", unit}, {"status", status}});
    }
    return json_response(out);
}

Response health_strip(Ctx& c) {
    Json out = Json::array();
    for (const auto& unit : c.app.manifest.service_allowlist) {
        std::string state = "unknown";
        try {
            state = c.app.systemd->status(unit).active;
        } catch (const SystemdError&) {
            // stays unknown
        }
        out.push_back({{"unit", unit}, {"state", state}});
    }
    return json_response(out);
}

Response start(Ctx& c) { return unit_action(c, "services.start", &Systemd::start); }
Response stop(Ctx& c) { return unit_action(c, "services.stop", &Systemd::stop); }
Response restart(Ctx& c) { return unit_action(c, "services.restart", &Systemd::restart); }

Response set_enabled(Ctx& c) {
    const Json body = c.body_json();
    if (!body.is_object() || !body.contains("enabled") || !body["enabled"].is_boolean())
        throw Rejection(422,
                        "Failed to deserialize the JSON body into the target type: "
                        "expected boolean field `enabled`");
    const bool enabled = body["enabled"].get<bool>();
    c.require_mutate_apps("services.enable");
    const auto& unit = c.params[0];
    guard_allowed(c, unit);
    audited(c, "services.set_enabled", unit + "=" + (enabled ? "true" : "false"), [&] {
        if (enabled)
            c.app.systemd->enable(unit);
        else
            c.app.systemd->disable(unit);
    });
    return json_response({{"unit", unit}, {"enabled", enabled}});
}

Response journal(Ctx& c) {
    const auto& unit = c.params[0];
    guard_allowed(c, unit);
    std::string tail;
    try {
        tail = c.app.systemd->journal_tail(unit, 20);
    } catch (const SystemdError&) {
        // empty tail
    }
    return json_response({{"unit", unit}, {"tail", tail}});
}

Response get_mqtt(Ctx& c) { return json_response(Json(c.engine().load().services.mqtt)); }

Response put_mqtt(Ctx& c) {
    const auto req = c.body_as<wc::MqttConfig>();
    c.require_mutate_apps("services.mqtt.put");
    const auto cfg = c.engine().update([&](wc::Config& cur) { cur.services.mqtt = req; });
    c.audit("services.mqtt.put");
    return json_response(Json(cfg.services.mqtt));
}

Response test_mqtt(Ctx& c) {
    const auto m = c.engine().load().services.mqtt;
    const std::string host = m.host.value_or("");
    if (host.empty()) throw ApiError::bad_request("mqtt host not set");
    return json_response({{"reachable", tcp_reachable(host, m.port.value_or(1883))}});
}

Response schemas(Ctx& c) { return json_response(descriptor_list(c)); }

Response get_app_settings(Ctx& c) {
    const auto cfg = c.engine().load();
    const auto it = cfg.app_settings.find(c.params[0]);
    return json_response(it == cfg.app_settings.end() ? Json::object() : *it);
}

Response put_app_settings(Ctx& c) {
    const Json req = c.body_json();
    c.require_mutate_apps("apps.settings.put");
    const auto& id = c.params[0];
    c.engine().update([&](wc::Config& cur) { cur.app_settings[id] = req; });
    const auto hooks = run_apply_hooks(c, id);
    std::string detail = id;
    for (std::size_t i = 0; i < hooks.size(); ++i) detail += (i ? "," : " → ") + hooks[i];
    c.audit("apps.settings.put", detail);
    return json_response(req);
}

}  // namespace wcd::api::services
