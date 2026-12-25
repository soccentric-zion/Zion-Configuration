#include <algorithm>

#include "api.h"
#include "wc/backup.h"
#include "wc/crypto.h"
#include "wc/log.h"
#include "wc/process.h"

namespace wcd::api::updates {
namespace {

// Part of the agent's target_blocked_reason after a restart that did not
// happen; the other reasons (slot on trial, waiting for a reboot) are normal.
constexpr const char* kRestartFailed = "could not be restarted";

// The agent cannot read the version of a slot that does not run. The ota daemon
// knows it for an install that waits for its reboot: it recorded the version
// when it checked the package. Empty when it does not know.
std::string waiting_version(const Ctx& c, const std::string& package_id) {
    try {
        const Json s = relay_json(c, "ota", "status", Json::object());
        if (s.value("phase", "") == "awaiting-reboot" && s.value("package_id", "") == package_id)
            return s.value("package_version", "");
    } catch (const std::exception& e) {
        spdlog::warn("cannot read the version of the installed update: {}", e.what());
    }
    return "";
}

// What the update service reports; nothing is filled in when it cannot answer.
Json status_json(const Ctx& c) {
    instr::istate::UpdateStatus s;
    try {
        s = c.app.istate->update_status();
    } catch (const wc::IstateError& e) {
        if (e.kind() == wc::IstateError::Kind::Starting) throw;
        s.set_available(false);
        s.set_error(e.what());
    }
    Json slots = Json::array();
    if (s.available())
        for (const auto& slot : s.slots())
            slots.push_back(
                {{"name", slot.name()},
                 {"os_version", slot.os_version().empty() && !slot.running() &&
                                        s.phase() == "awaiting-reboot" && !s.package_id().empty()
                                    ? waiting_version(c, s.package_id())
                                    : slot.os_version()},
                 {"health", slot.health()},
                 {"running", slot.running()},
                 {"next_boot", slot.next_boot()}});
    return {{"available", s.available()},
            {"error", s.error()},
            {"slots", slots},
            {"phase", s.phase()},
            {"percent", s.percent()},
            {"package_id", s.package_id()},
            {"detail", s.detail()},
            {"restart_failed", s.detail().find(kRestartFailed) != std::string::npos}};
}

// The agent's own words for a failed restart. On the way here its answer is
// taken for an agent that is away and gets "OTA agent unreachable:" in front.
std::string refusal(const instr::common::Ack& ack) {
    static const std::string code = "[1019] ";
    const std::string& m = ack.message();
    if (m.empty()) return "the update service refused: " + ack.code();
    const auto at = m.find(code);
    return at == std::string::npos ? m : m.substr(at + code.size());
}

Json member_or_null(const Json& j, const char* key) {
    return j.is_object() && j.contains(key) ? j.at(key) : Json(nullptr);
}

}  // namespace

void redact_secrets(wc::Config& cfg, const wc::Schema& schema) {
    const std::string redacted = "[redacted]";
    if (!cfg.monitoring.telemetry.password.empty()) cfg.monitoring.telemetry.password = redacted;
    for (const auto& [stem, d] : schema.descriptors()) {
        if (!starts_with(d.id, "app:") || !cfg.app_settings.is_object() ||
            !cfg.app_settings.contains(stem) || !cfg.app_settings[stem].is_object())
            continue;
        Json& obj = cfg.app_settings[stem];
        for (const auto& group : d.groups)
            for (const auto& f : group.fields)
                if (f.field_type == "secret" && obj.contains(f.id) && !obj[f.id].is_null())
                    obj[f.id] = redacted;
    }
}

Response status(Ctx& c) { return json_response(status_json(c)); }

Response action(Ctx& c) {
    const auto f = c.body_strings({"action", "package_id"});
    c.require_admin("updates.action");
    static const std::vector<std::string> known = {"install", "cancel",   "reboot",
                                                   "confirm", "rollback", "discard"};
    if (std::find(known.begin(), known.end(), f[0]) == known.end())
        throw ApiError::bad_request("unknown update action");
    const auto ack = c.app.istate->update_action(f[0], f[1], c.user);
    if (!ack.ok()) throw ApiError::engine(refusal(ack));
    c.audit("updates." + f[0], f[1]);
    return json_response({{"ok", true}});
}

Response upload_start(Ctx& c) {
    const Json body = c.body_json();
    c.require_admin("updates.upload");
    if (!body.is_object() || !body.contains("filename") || !body["filename"].is_string() ||
        !body.contains("size_bytes") || !body["size_bytes"].is_number_unsigned())
        throw ApiError::bad_request("filename and size_bytes required");
    const auto name = body["filename"].get<std::string>();
    const auto size = body["size_bytes"].get<std::uint64_t>();
    const bool plain = std::none_of(name.begin(), name.end(), [](char ch) {
        return static_cast<unsigned char>(ch) < 0x20 || ch == '/' || ch == '\\' || ch == 0x7f;
    });
    if (name.empty() || name.size() > 255 || !plain)
        throw ApiError::bad_request("invalid file name");
    if (size == 0) throw ApiError::bad_request("the file is empty");
    const auto id = c.app.upload->start(name, size, c.user);
    c.audit("updates.upload", name);
    return json_response({{"upload_id", id}, {"piece_bytes", kUploadPiece}});
}

Response upload_piece(Ctx& c) {
    c.require_admin("updates.upload");
    const std::string offset = c.required_query("offset");
    if (offset.empty() || offset.size() > 15 ||
        offset.find_first_not_of("0123456789") != std::string::npos)
        throw ApiError::bad_request("invalid offset");
    return json_response(
        {{"received", c.app.upload->put(c.params[0], std::stoull(offset), c.req.body)}});
}

Response upload_status(Ctx& c) {
    c.require_admin("updates.upload");
    using State = UpdateUpload::State;
    const auto p = c.app.upload->progress(c.params[0]);
    const char* state = p.state == State::Receiving  ? "receiving"
                        : p.state == State::Checking ? "checking"
                        : p.state == State::Done     ? "done"
                                                     : "failed";
    Json out = {{"state", state}, {"received", p.received}, {"size", p.size}, {"error", p.error}};
    if (p.state == State::Done) {
        out["package_id"] = p.reply.package_id();
        out["version"] = p.reply.version();
        out["signature_valid"] = p.reply.signature_valid();
        out["compatible"] = p.reply.compatible();
        out["warnings"] = Json::array();
        for (const auto& w : p.reply.warnings()) out["warnings"].push_back(w);
    }
    return json_response(out);
}

Response upload_cancel(Ctx& c) {
    c.require_admin("updates.upload");
    c.app.upload->cancel(c.params[0]);
    return json_response({{"cancelled", true}});
}

Response get_ota(Ctx& c) { return json_response(Json(c.engine().load().updates.ota)); }

Response put_ota(Ctx& c) {
    const auto req = c.body_as<wc::OtaConfig>();
    c.require_admin("updates.ota.put");
    const auto cfg = c.engine().update([&](wc::Config& cur) { cur.updates.ota = req; });
    c.audit("updates.ota.put", cfg.updates.ota.server_url);
    return json_response(Json(cfg.updates.ota));
}

Response ota_check(Ctx& c) {
    const std::string url = c.engine().load().updates.ota.server_url.value_or("");
    if (url.empty()) return json_response({{"checked", false}, {"reason", "no server url"}});
    if (!c.root().is_real_root())
        return json_response({{"checked", true},
                              {"server_url", url},
                              {"update_available", nullptr},
                              {"reason", "remote checks are disabled in the fake sysroot"}});
    const std::string output = wc::run_curl(url);
    Json remote;
    try {
        remote = wc::parse_json(output);
    } catch (const wc::JsonError& e) {
        throw ApiError::bad_request(std::string("OTA server returned invalid JSON: ") + e.what());
    }
    const Json available = member_or_null(remote, "update_available");
    return json_response({{"checked", true},
                          {"server_url", url},
                          {"update_available", available.is_boolean() && available.get<bool>()},
                          {"version", member_or_null(remote, "version")},
                          {"platform", member_or_null(remote, "platform")}});
}

Response get_backup_config(Ctx& c) { return json_response(Json(c.engine().load().updates.backup)); }

Response put_backup_config(Ctx& c) {
    const auto req = c.body_as<wc::BackupConfig>();
    c.require_admin("updates.backup.put");
    const auto cfg = c.engine().update([&](wc::Config& cur) { cur.updates.backup = req; });
    c.audit("updates.backup.put", cfg.updates.backup.server_url);
    return json_response(Json(cfg.updates.backup));
}

Response backup_check(Ctx& c) {
    const auto cfg = c.engine().load().updates.backup;
    const std::string url = cfg.server_url.value_or("");
    const auto unchecked = [](const char* reason) {
        return json_response({{"checked", false}, {"connected", false}, {"reason", reason}});
    };
    if (!cfg.enabled) return unchecked("remote backup connection is disabled");
    if (url.empty()) return unchecked("no backup server url");
    if (!c.root().is_real_root())
        return json_response({{"checked", true},
                              {"connected", false},
                              {"server_url", url},
                              {"reason", "remote checks are disabled in the fake sysroot"}});
    const std::string output = wc::run_curl(url);
    Json remote = nullptr;
    try {
        remote = wc::parse_json(output);
    } catch (const wc::JsonError&) {
        // the server answered; its flags are unknown
    }
    return json_response({{"checked", true},
                          {"connected", true},
                          {"server_url", url},
                          {"remote_backup_enabled", member_or_null(remote, "backup_enabled")},
                          {"remote_restore_enabled", member_or_null(remote, "restore_enabled")}});
}

Response backup(Ctx& c) {
    const std::string include = c.query("include_secrets");
    if (!include.empty() && include != "true" && include != "false")
        throw Rejection(400, "Failed to deserialize query string: include_secrets");
    auto cfg = c.engine().load();
    redact_secrets(cfg, c.app.schema);
    return json_response({{"schema_version", wc::kConfigSchemaVersion},
                          {"config", Json(cfg)},
                          {"device", c.app.settings->view()},
                          {"secrets_included", false}});
}

Response backup_encrypted(Ctx& c) {
    const auto passphrase = c.body_strings({"passphrase"})[0];
    c.require_admin("updates.backup.secrets");
    if (passphrase.size() < 8)
        throw ApiError::bad_request("passphrase must be at least 8 characters");
    const auto cfg = c.engine().load();
    const std::string payload = dump({{"schema_version", wc::kConfigSchemaVersion},
                                      {"config", Json(cfg)},
                                      {"device", c.app.settings->with_secrets()}});
    wc::EncryptedBackup env;
    try {
        env = wc::encrypt_backup(payload, passphrase);
    } catch (const wc::BackupError& e) {
        throw ApiError::bad_request(e.what());
    }
    c.audit("updates.backup.secrets");
    return json_response({{"schema_version", wc::kConfigSchemaVersion},
                          {"secrets_included", true},
                          {"encrypted", Json(env)}});
}

Response restore(Ctx& c) {
    const Json req = c.body_json();
    c.require_admin("updates.restore");
    Json content = req;
    if (req.is_object() && req.contains("encrypted")) {
        if (!req.contains("passphrase") || !req["passphrase"].is_string())
            throw ApiError::bad_request("passphrase required to restore an encrypted backup");
        std::string plaintext;
        try {
            plaintext = wc::decrypt_backup(wc::parse_as<wc::EncryptedBackup>(req["encrypted"]),
                                           req["passphrase"].get<std::string>());
        } catch (const std::runtime_error& e) {
            throw ApiError::bad_request(e.what());
        }
        try {
            content = wc::parse_json(plaintext);
        } catch (const wc::JsonError& e) {
            throw ApiError::bad_request(std::string("decrypted backup is not valid: ") + e.what());
        }
    }
    wc::ConfigFile file;
    try {
        file = wc::parse_as<wc::ConfigFile>(content);
    } catch (const wc::JsonError& e) {
        throw ApiError::bad_request(e.what());
    }
    if (file.schema_version > wc::kConfigSchemaVersion)
        throw ApiError::conflict("backup schema_version " + std::to_string(file.schema_version) +
                                 " > engine " + std::to_string(wc::kConfigSchemaVersion));
    c.engine().store.check(file);
    // The device settings go first: istate may refuse them, and then nothing
    // has changed yet.
    std::vector<std::string> skipped;
    std::optional<PendingChange> change;
    const bool device = content.contains("device") && !content["device"].empty();
    if (device) change = c.app.settings->restore(content["device"], c.user, skipped);
    c.engine().store.commit(file);
    Json apply;
    if (device && !change) apply = apply_json(c.app.settings->settle());
    c.audit("updates.restore", change ? "needs confirmation" : "");
    return json_response(
        {{"restored", true},
         {"pending", pending_json(change)},
         {"apply", apply},
         // Entries whose key is not in the backup.
         {"skipped", skipped},
         // Settings of an older version, which are not applied.
         {"ignored", content.contains("config") ? wc::removed_settings(content["config"])
                                                : std::vector<std::string>{}}});
}

Response diagnostics(Ctx& c) {
    auto cfg = c.engine().load();
    redact_secrets(cfg, c.app.schema);
    std::vector<wc::AuditEntry> audit;
    std::vector<wc::AlertEvent> history;
    try {
        audit = c.app.audit->read_all();
    } catch (const std::exception&) {
        // reported as empty
    }
    try {
        history = c.app.alert_history().read_all();
    } catch (const std::exception&) {
        // reported as empty
    }
    // Each part of the device that does not answer is named, not left out.
    const auto part = [&](auto&& read_part) -> Json {
        try {
            return read_part();
        } catch (const std::exception& e) {
            return {{"error", e.what()}};
        }
    };
    const Json device_logs = part([&] {
        Json out = Json::object();
        for (const auto& s : relay_json(c, "logmanager", "sources")) {
            const std::string name = s.value("name", "");
            out[name] = part([&] { return logs::tail(c, name, "INFO", 500); });
        }
        return out;
    });
    const Json device = part([&] { return system_::info(c).json(); });
    const Json services = part([&] { return services::list(c).json(); });
    return json_response(
        {{"config", Json(cfg)},
         {"update", status_json(c)},
         {"audit", wc::encode(audit)},
         {"logs", device_logs},
         {"device", device},
         {"services", services},
         {"network", network::enumerate_live(c.root())},
         {"alert_history", wc::encode(history)},
         {"versions", {{"platform", c.app.manifest.platform}, {"model", c.app.manifest.model}}}});
}

}  // namespace wcd::api::updates
