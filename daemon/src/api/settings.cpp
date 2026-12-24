// Device settings, held by istate: network, firewall, Wi-Fi, VPN, SSH, host
// name and time.
#include "../settings.h"

#include "api.h"

namespace wcd::api::settings {
namespace {

std::string sections_of(const Json& patch) {
    std::string out;
    if (patch.is_object())
        for (const auto& [key, value] : patch.items()) out += (out.empty() ? "" : ",") + key;
    return out;
}

}  // namespace

Response get(Ctx& c) {
    return json_response({{"settings", c.app.settings->view()},
                          {"pending", pending_json(c.app.settings->pending())}});
}

Response put(Ctx& c) {
    const Json patch = c.body_json();
    c.require_admin("settings.put");
    const auto change = c.app.settings->write(patch, c.user);
    c.audit("settings.put", sections_of(patch) + (change ? " (needs confirmation)" : ""));
    return json_response({{"pending", pending_json(change)}});
}

Response pending(Ctx& c) {
    return json_response({{"pending", pending_json(c.app.settings->pending())}});
}

// What the device made of the settings: result of the last apply, public keys
// of the tunnels, SSH state. Only known keys are passed on.
Response status(Ctx& c) {
    const Json all = relay_json(c, "networkd", "status");
    Json out = Json::object();
    for (const char* key : {"applied", "wireguard", "ssh"})
        if (all.contains(key)) out[key] = all[key];
    return json_response(out);
}

Response confirm(Ctx& c) {
    const auto id = c.body_strings({"change_id"})[0];
    c.require_admin("settings.confirm");
    if (id.empty()) throw ApiError::bad_request("change_id is empty");
    c.app.settings->confirm(id, c.user);
    c.audit("settings.confirm", id);
    return json_response({{"confirmed", true}});
}

Response revert(Ctx& c) {
    const auto id = c.body_strings({"change_id"})[0];
    c.require_admin("settings.revert");
    if (id.empty()) throw ApiError::bad_request("change_id is empty");
    c.app.settings->revert(id, c.user);
    c.audit("settings.revert", id);
    return json_response({{"reverted", true}});
}

}  // namespace wcd::api::settings
