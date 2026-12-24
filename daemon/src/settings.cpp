#include "settings.h"

#include <thread>

#include <algorithm>
#include <functional>

#include "wc/fs.h"
#include "wc/yaml.h"

namespace wcd {
namespace {

using wc::Json;

constexpr const char* kDaemon = "networkd";
constexpr const char* kSections[] = {"dns",       "interfaces",      "wifi",     "firewall",
                                     "wireguard", "hostname",        "timezone", "ntp",
                                     "ssh",       "confirm_window_s"};

bool is_section(const std::string& key) {
    return std::find(std::begin(kSections), std::end(kSections), key) != std::end(kSections);
}

const Json* find(const Json& j, const char* key) {
    if (!j.is_object()) return nullptr;
    const auto it = j.find(key);
    return it == j.end() ? nullptr : &*it;
}

std::string text(const Json& j, const char* key) {
    const Json* v = find(j, key);
    return v && v->is_string() ? v->get<std::string>() : std::string();
}

void mask(Json& j) {
    if (j.is_array()) {
        for (auto& e : j) mask(e);
    } else if (j.is_object()) {
        for (auto& [key, value] : j.items()) {
            const bool secret = key == "psk" || key == "preshared_key" || key == "private_key";
            if (!secret)
                mask(value);
            else if (value.is_string() && !value.get<std::string>().empty())
                value = kKeepSecret;
        }
    }
}

// Calls f(holder, key, path, label, identity) for every secret in `doc`. The
// identity finds the same secret in another version of the document.
using SecretFn = std::function<void(Json& holder, const char* key, const std::string& path,
                                    const std::string& label, const std::string& identity)>;

void each_secret(Json& doc, const SecretFn& f) {
    const auto list = [](Json& j, const char* key) -> Json* {
        if (!j.is_object()) return nullptr;
        const auto it = j.find(key);
        return it != j.end() && it->is_array() ? &*it : nullptr;
    };
    if (doc.contains("wifi") && doc["wifi"].is_object()) {
        Json& wifi = doc["wifi"];
        if (wifi.contains("client")) {
            if (Json* networks = list(wifi["client"], "networks")) {
                for (std::size_t i = 0; i < networks->size(); ++i) {
                    const std::string ssid = text((*networks)[i], "ssid");
                    f((*networks)[i], "psk", "/wifi/client/networks/" + std::to_string(i) + "/psk",
                      "Wi-Fi network " + ssid, "wifi:" + ssid);
                }
            }
        }
        if (wifi.contains("access_point"))
            f(wifi["access_point"], "psk", "/wifi/access_point/psk", "access point", "ap");
    }
    if (Json* tunnels = list(doc, "wireguard")) {
        for (std::size_t i = 0; i < tunnels->size(); ++i) {
            const std::string name = text((*tunnels)[i], "name");
            Json* peers = list((*tunnels)[i], "peers");
            for (std::size_t p = 0; peers && p < peers->size(); ++p) {
                const std::string key = text((*peers)[p], "public_key");
                f((*peers)[p], "preshared_key",
                  "/wireguard/" + std::to_string(i) + "/peers/" + std::to_string(p) +
                      "/preshared_key",
                  "WireGuard peer " + key, "wg:" + name + ":" + key);
            }
        }
    }
}

// Puts stored secrets where the browser sent kKeepSecret. Returns those that
// are not stored.
std::vector<FieldError> keep_secrets(Json& patch, Json stored) {
    std::map<std::string, std::string> known;
    each_secret(stored, [&](Json& holder, const char* key, const std::string&, const std::string&,
                            const std::string& identity) {
        const std::string value = text(holder, key);
        if (!value.empty()) known[identity] = value;
    });
    std::vector<FieldError> missing;
    each_secret(patch, [&](Json& holder, const char* key, const std::string& path,
                           const std::string& label, const std::string& identity) {
        if (text(holder, key) != kKeepSecret) return;
        const auto it = known.find(identity);
        if (it != known.end())
            holder[key] = it->second;
        else
            missing.push_back({path, "enter the key again for " + label});
    });
    return missing;
}

bool has_kept_secret(Json patch) {
    bool found = false;
    each_secret(patch,
                [&](Json& holder, const char* key, const std::string&, const std::string&,
                    const std::string&) { found = found || text(holder, key) == kKeepSecret; });
    return found;
}

void check_sections(const Json& patch) {
    if (!patch.is_object()) throw SettingsError(400, "expected an object of settings");
    std::vector<FieldError> unknown;
    for (const auto& [key, value] : patch.items())
        if (!is_section(key)) unknown.push_back({"/" + key, "is not a setting of this page"});
    if (!unknown.empty()) throw SettingsError(400, "unknown setting", std::move(unknown));
    if (patch.empty()) throw SettingsError(400, "no settings given");
}

}  // namespace

std::vector<FieldError> parse_field_errors(const std::string& error) {
    std::vector<FieldError> out;
    const auto next = [&](std::size_t from) {
        // "[]" is the document itself; anything else is a pointer.
        for (auto at = error.find('[', from); at != std::string::npos; at = error.find('[', at + 1))
            if (at + 1 < error.size() && (error[at + 1] == '/' || error[at + 1] == ']')) return at;
        return std::string::npos;
    };
    for (auto at = next(0); at != std::string::npos;) {
        const auto close = error.find(']', at);
        if (close == std::string::npos) break;
        const auto following = next(close);
        std::string message = wc::trim(error.substr(
            close + 1, following == std::string::npos ? std::string::npos : following - close - 1));
        while (!message.empty() && message.back() == ';') message.pop_back();
        out.push_back({error.substr(at + 1, close - at - 1), message});
        at = following;
    }
    return out;
}

Json pending_json(const std::optional<PendingChange>& p) {
    if (!p) return nullptr;
    const auto left =
        std::chrono::ceil<std::chrono::seconds>(p->deadline - std::chrono::steady_clock::now());
    return {{"change_id", p->id}, {"seconds_left", std::max<std::int64_t>(0, left.count())}};
}

Json Settings::load() const {
    Json doc;
    try {
        doc = wc::yaml_to_json(istate_.get_config(kDaemon).yaml());
    } catch (const wc::JsonError& e) {
        throw SettingsError(
            502, std::string("the device service sent settings that cannot be read: ") + e.what());
    }
    if (!doc.is_object())
        throw SettingsError(502, "the device service sent settings that cannot be read");
    return doc;
}

Json Settings::with_secrets() const {
    const Json doc = load();
    Json out = Json::object();
    for (const char* key : kSections)
        if (const Json* v = find(doc, key)) out[key] = *v;
    return out;
}

Json Settings::view() const {
    Json out = with_secrets();
    mask(out);
    return out;
}

std::optional<PendingChange> Settings::write(Json patch, const std::string& actor) {
    check_sections(patch);
    const std::lock_guard one(write_mu_);
    if (has_kept_secret(patch)) {
        auto missing = keep_secrets(patch, load());
        if (!missing.empty()) {
            const std::string first = missing.front().message;
            throw SettingsError(400, first, std::move(missing));
        }
    }
    return send(patch, actor);
}

std::optional<PendingChange> Settings::restore(Json patch, const std::string& actor,
                                               std::vector<std::string>& skipped) {
    check_sections(patch);
    const std::lock_guard one(write_mu_);
    if (has_kept_secret(patch)) {
        keep_secrets(patch, load());
        const auto unresolved = [](const Json& e, const char* key) {
            return text(e, key) == kKeepSecret;
        };
        each_secret(patch, [&](Json& holder, const char* key, const std::string&,
                               const std::string& label, const std::string& identity) {
            if (!unresolved(holder, key)) return;
            skipped.push_back(label);
            // An access point cannot be half configured: leave it off.
            if (identity == "ap") holder = {{"enabled", false}};
        });
        const auto prune = [&](Json& list, const char* key) {
            list.erase(std::remove_if(list.begin(), list.end(),
                                      [&](const Json& e) { return unresolved(e, key); }),
                       list.end());
        };
        if (const Json* wifi = find(patch, "wifi"))
            if (const Json* client = find(*wifi, "client"))
                if (find(*client, "networks")) prune(patch["wifi"]["client"]["networks"], "psk");
        if (patch.contains("wireguard") && patch["wireguard"].is_array())
            for (auto& tunnel : patch["wireguard"])
                if (find(tunnel, "peers")) prune(tunnel["peers"], "preshared_key");
    }
    return send(patch, actor);
}

void throw_if_refused(const instr::istate::SetConfigReply& reply) {
    if (!reply.ok()) {
        auto fields = parse_field_errors(reply.error());
        std::string message = reply.error().empty() ? "the settings were refused" : reply.error();
        if (!fields.empty()) message = "Some settings are not valid";
        throw SettingsError(400, message, std::move(fields));
    }
    if (reply.rejected_paths_size() > 0) {
        std::vector<FieldError> fields;
        for (const auto& path : reply.rejected_paths())
            fields.push_back({path, "is set elsewhere and was not changed"});
        throw SettingsError(409, "Some settings were not changed", std::move(fields));
    }
}

std::optional<PendingChange> Settings::send(const Json& patch, const std::string& actor) {
    std::string body;
    try {
        body = patch.dump();
    } catch (const Json::type_error&) {
        throw SettingsError(400, "settings must be valid UTF-8");
    }
    instr::istate::SetConfigReply reply;
    try {
        reply = istate_.set_config(kDaemon, body, actor);
    } catch (const wc::IstateError& e) {
        if (e.kind() != wc::IstateError::Kind::Timeout) throw;
        throw SettingsError(504,
                            "The device service did not answer in time, so it is not known whether "
                            "the settings were stored. Reload the page to see what is stored.");
    }
    std::optional<PendingChange> change;
    if (reply.ok() && !reply.change_id().empty()) {
        change =
            PendingChange{reply.change_id(), std::chrono::steady_clock::now() +
                                                 std::chrono::seconds(reply.confirm_within_s())};
        const std::lock_guard lock(mu_);
        pending_ = change;
    }
    throw_if_refused(reply);
    return change;
}

Progress progress_of(wc::IstateClient& istate, const std::string& daemon) {
    Progress p;
    try {
        const auto s = istate.get_config(daemon);
        p = {s.apply_state(), s.apply_error(), s.undone_change_id(), s.undone_reason()};
    } catch (const wc::IstateError&) {
        // unknown
    }
    if (p.state.empty()) p.state = "unknown";
    return p;
}

Progress wait_applied(wc::IstateClient& istate, const std::string& daemon) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    for (;;) {
        Progress p = progress_of(istate, daemon);
        if (p.state != "applying" || std::chrono::steady_clock::now() >= end) return p;
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }
}

Json apply_json(const Progress& p) { return {{"state", p.state}, {"error", p.error}}; }

std::string not_in_effect(const Progress& p) {
    return "The settings are stored, but not all of them are in effect: " +
           (p.error.empty() ? std::string("the device gave no reason") : p.error) +
           ". What could be applied is in effect. The device tries again after the next change or "
           "restart.";
}

Progress Settings::progress() {
    Progress p = progress_of(istate_, kDaemon);
    const std::lock_guard lock(mu_);
    if (pending_ && pending_->id == p.undone_id) pending_.reset();
    return p;
}

Progress Settings::settle() { return wait_applied(istate_, kDaemon); }

std::optional<PendingChange> Settings::pending() const {
    const std::lock_guard lock(mu_);
    if (!pending_ || std::chrono::steady_clock::now() >= pending_->deadline) return std::nullopt;
    return pending_;
}

void Settings::confirm(const std::string& change_id, const std::string& actor) {
    const auto ack = istate_.confirm_change(change_id, actor);
    if (!ack.ok()) {
        const std::string why =
            ack.message().empty() ? "the change could not be confirmed" : ack.message();
        // The change is still being applied: the browser tries again.
        throw SettingsError(ack.code() == "unavailable" ? 503 : 409, why);
    }
    const std::lock_guard lock(mu_);
    if (pending_ && pending_->id == change_id) pending_.reset();
}

void Settings::revert(const std::string& change_id, const std::string& actor) {
    const auto ack = istate_.revert_change(change_id, actor);
    if (!ack.ok())
        throw SettingsError(
            409, ack.message().empty() ? "the change could not be undone" : ack.message());
    const std::lock_guard lock(mu_);
    if (pending_ && pending_->id == change_id) pending_.reset();
}

}  // namespace wcd
