#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

#include "api.h"

namespace wcd::api::services {
namespace {

Json service_row(const instr::istate::SpokeStatus& s) {
    return {{"name", s.name()},
            {"state", s.state()},
            {"live", s.live()},
            {"version", s.build_version()}};
}

// The device service decides which services exist and may be controlled.
Response control(Ctx& c, const char* verb) {
    const std::string action = std::string("services.") + verb;
    c.require_mutate_apps(action.c_str());
    const auto& name = c.params[0];
    std::string failure;
    try {
        const auto reply = c.app.istate->spoke_control(name, verb, "requested by " + c.user);
        if (!reply.ok()) failure = reply.message().empty() ? "refused" : reply.message();
    } catch (const wc::IstateError& e) {
        c.audit(action, name + ": failed (" + e.what() + ")");
        throw;
    }
    c.audit(action, name + (failure.empty() ? ": ok" : ": failed (" + failure + ")"));
    if (!failure.empty()) throw ApiError(409, failure);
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

Json descriptor_list(const Ctx& c) {
    Json out = Json::array();
    for (const auto& [id, d] : c.app.schema.descriptors())
        out.push_back({{"id", id}, {"descriptor", Json(d)}});
    return out;
}

}  // namespace

Response list(Ctx& c) {
    Json out = Json::array();
    const auto reply = c.app.istate->list_spokes();
    for (const auto& s : reply.spokes()) out.push_back(service_row(s));
    return json_response(out);
}

Response start(Ctx& c) { return control(c, "start"); }
Response stop(Ctx& c) { return control(c, "stop"); }
Response restart(Ctx& c) { return control(c, "restart"); }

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
    c.audit("apps.settings.put", id);
    return json_response(req);
}

}  // namespace wcd::api::services
