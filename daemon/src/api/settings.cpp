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

Json pending_and_progress(Ctx& c) {
    const Progress p = c.app.settings->progress();
    Json undone;
    if (!p.undone_id.empty()) undone = {{"change_id", p.undone_id}, {"reason", p.undone_reason}};
    return {{"pending", pending_json(c.app.settings->pending())},
            {"apply", apply_json(p)},
            {"undone", undone}};
}

}  // namespace

Response get(Ctx& c) {
    c.app.settings->wait_ready();
    Json out = pending_and_progress(c);
    out["settings"] = c.app.settings->view();
    return json_response(out);
}

// 200: in effect, or on trial. 202: stored, and not known to be in effect; ask
// for /settings/pending until it is. 502: stored, but the device could not
// apply it.
Response put(Ctx& c) {
    const Json patch = c.body_json();
    c.require_admin("settings.put");
    c.app.settings->wait_ready();
    const auto change = c.app.settings->write(patch, c.user);
    if (change) {
        c.audit("settings.put", sections_of(patch) + " (needs confirmation)");
        return json_response(
            {{"pending", pending_json(change)}, {"apply", {{"state", "applying"}, {"error", ""}}}});
    }
    const Progress p = c.app.settings->settle();
    c.audit("settings.put",
            sections_of(patch) + (p.state == "applied" ? "" : " (stored, " + p.state + ")"));
    if (p.state == "failed") throw ApiError(502, not_in_effect(p));
    return json_response({{"pending", nullptr}, {"apply", apply_json(p)}},
                         p.state == "applied" ? 200 : 202);
}

Response pending(Ctx& c) { return json_response(pending_and_progress(c)); }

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
