#include <unistd.h>

#include <fstream>

#include "api.h"
#include "wc/applier.h"
#include "wc/backup.h"
#include "wc/crypto.h"

namespace wcd::api::updates {
namespace {

ApiError map_update(const wc::UpdateError& e) {
    using K = wc::UpdateError::Kind;
    std::string what = e.what();
    if (e.kind() == K::Incompatible) {
        // "bundle incompatible: bundle platform "x" != device "y""
        std::vector<std::string> quoted;
        for (std::size_t a = what.find('"'); a != std::string::npos;) {
            const auto b = what.find('"', a + 1);
            if (b == std::string::npos) break;
            quoted.push_back(what.substr(a + 1, b - a - 1));
            a = what.find('"', b + 1);
        }
        if (quoted.size() == 2)
            return ApiError::conflict("incompatible: bundle " + quoted[0] + " != device " +
                                      quoted[1]);
        return ApiError::conflict(what);
    }
    if (e.kind() == K::Signature) {
        const std::string prefix = "signature verification failed: ";
        return ApiError::bad_request(starts_with(what, prefix) ? what.substr(prefix.size()) : what);
    }
    return ApiError::engine(what);
}

template <class F>
auto backend(F&& f) {
    try {
        return f();
    } catch (const wc::UpdateError& e) {
        throw map_update(e);
    }
}

Response install_from_path(Ctx& c, const std::string& bundle_path) {
    // rauc would read a leading '-' as an option.
    if (starts_with(bundle_path, "-")) throw ApiError::bad_request("invalid bundle path");
    auto& be = *c.app.update_backend;
    const auto manifest = backend([&] { return be.verify_bundle(bundle_path); });
    Json stages = Json::array();
    backend([&] {
        be.install(bundle_path, [&](const wc::InstallProgress& p) { stages.push_back(Json(p)); });
        return 0;
    });
    c.audit("updates.install", manifest.platform + " v" + manifest.version);
    return json_response(
        {{"manifest", Json(manifest)}, {"stages", stages}, {"reboot_to_apply", true}});
}

Json fetch_json_text(const std::string& url) {
    // "--" keeps a configured URL from being read as a curl option.
    return wc::run_cmd("curl",
                       {"--fail", "--silent", "--show-error", "--max-time", "10", "--", url});
}

Json member_or_null(const Json& j, const char* key) {
    return j.is_object() && j.contains(key) ? j.at(key) : Json(nullptr);
}

}  // namespace

void redact_secrets(wc::Config& cfg, const wc::Schema& schema) {
    const std::string redacted = "[redacted]";
    if (cfg.services.mqtt.password) cfg.services.mqtt.password = redacted;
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

Response slots(Ctx& c) {
    return json_response(wc::encode(backend([&] { return c.app.update_backend->slots(); })));
}

Response install(Ctx& c) {
    const auto path = c.body_strings({"bundle_path"})[0];
    c.require_admin("updates.install");
    return install_from_path(c, path);
}

Response upload(Ctx& c) {
    c.require_admin("updates.upload");
    const auto dir = c.root().webconfig_dir() / "uploads";
    wc::make_dirs(dir);
    std::string stem;
    const auto q = parse_query(c.req.query);
    if (const auto it = q.find("name"); it != q.end()) {
        for (const char ch : it->second)
            if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
                ch == '.' || ch == '-' || ch == '_')
                stem += ch;
        if (stem.empty()) throw ApiError::bad_request("name must be non-empty and safe");
    } else {
        stem = wc::hex_encode(wc::random_bytes(16));
    }
    const auto path = dir / (stem + ".raucb");
    struct Remove {
        const wc::fs::path& p;
        ~Remove() {
            std::error_code ec;
            wc::fs::remove(p, ec);
        }
    } cleanup{path};
    if (c.req.body.size() > kUploadLimit)
        throw ApiError::bad_request("bundle exceeds " + std::to_string(kUploadLimit) +
                                    " byte limit");
    {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f.write(c.req.body.data(), static_cast<std::streamsize>(c.req.body.size()));
        if (!f.flush()) {
            spdlog::error("cannot write uploaded bundle to {}", path.string());
            throw ApiError::internal();
        }
    }
    return install_from_path(c, path.string());
}

Response reboot_to_apply(Ctx& c) {
    c.require_admin("updates.reboot_to_apply");
    c.audit("updates.reboot_to_apply");
    backend([&] {
        c.app.update_backend->reboot_to_apply();
        return 0;
    });
    return json_response({{"rebooting", true}});
}

Response confirm(Ctx& c) {
    c.require_admin("updates.confirm");
    backend([&] {
        c.app.update_backend->mark_good();
        return 0;
    });
    c.audit("updates.confirm", "mark-good");
    return json_response({{"confirmed", true}});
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
    const std::string output = fetch_json_text(url).get<std::string>();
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
    const std::string output = fetch_json_text(url).get<std::string>();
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
    if (content.contains("device") && !content["device"].empty())
        change = c.app.settings->restore(content["device"], c.user, skipped);
    c.engine().store.commit(file);
    c.audit("updates.restore", change ? "needs confirmation" : "");
    return json_response(
        {{"restored", true},
         {"pending", pending_json(change)},
         // Entries whose key is not in the backup.
         {"skipped", skipped},
         // Settings of an older version, which are not applied.
         {"ignored", content.contains("config") ? wc::moved_to_istate(content["config"])
                                                : std::vector<std::string>{}}});
}

Response diagnostics(Ctx& c) {
    auto cfg = c.engine().load();
    redact_secrets(cfg, c.app.schema);
    std::vector<wc::SlotStatus> slot_list;
    try {
        slot_list = c.app.update_backend->slots();
    } catch (const wc::UpdateError&) {
        // reported as empty
    }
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
    const auto output = [&](const std::string& cmd, const std::vector<std::string>& args) {
        if (!c.root().is_real_root()) return std::string();
        try {
            return wc::run_cmd(cmd, args);
        } catch (const wc::ApplyError&) {
            return std::string();
        }
    };
    return json_response(
        {{"config", Json(cfg)},
         {"slots", wc::encode(slot_list)},
         {"audit", wc::encode(audit)},
         {"dmesg", output("dmesg", {"--ctime"})},
         {"journal", output("journalctl", {"-n", "200", "--no-pager", "--no-hostname"})},
         {"network", network::enumerate_live(c.root())},
         {"alert_history", wc::encode(history)},
         {"versions", {{"platform", c.app.manifest.platform}, {"model", c.app.manifest.model}}}});
}

}  // namespace wcd::api::updates
