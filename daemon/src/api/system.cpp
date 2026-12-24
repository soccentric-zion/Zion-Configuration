#include <cstdio>
#include <cstdlib>

#include "api.h"
#include "wc/monitoring.h"
#include "wc/process.h"
#include "wc/sqlite.h"

namespace wcd::api::system_ {
namespace {

bool only(const std::string& s, const char* extra) {
    for (const char ch : s) {
        const bool alnum =
            (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
        if (!alnum && std::string(extra).find(ch) == std::string::npos) return false;
    }
    return true;
}

void validate_system_config(const wc::SystemConfig& cfg) {
    const auto& t = cfg.time;
    const int sources = int(t.ntp_enabled) + int(t.ptp_enabled) + int(t.gps_enabled);
    if (sources > 1) throw ApiError::bad_request("NTP, PTP, and GPS cannot be enabled together");
    if (t.manual_datetime && sources > 0)
        throw ApiError::bad_request(
            "manual_datetime requires NTP, PTP, and GPS synchronization to be disabled");
    if (t.timezone && (t.timezone->empty() || !only(*t.timezone, "/_-")))
        throw ApiError::bad_request("invalid timezone characters: " + *t.timezone);
    if (t.manual_datetime) {
        const std::string s = wc::trim(*t.manual_datetime);
        if (s.size() < 19 || s[4] != '-' || s[7] != '-' || s[10] != ' ' || s[13] != ':' ||
            s[16] != ':')
            throw ApiError::bad_request("manual_datetime must be 'YYYY-MM-DD HH:MM:SS', got " +
                                        Json(*t.manual_datetime).dump());
    }
    if (t.ptp_enabled) {
        const std::string iface = t.ptp_interface.value_or("");
        if (iface.empty() || !only(iface, "_-."))
            throw ApiError::bad_request("PTP requires a valid network interface");
        if (t.ptp_domain && *t.ptp_domain > 127)
            throw ApiError::bad_request("PTP domain must be between 0 and 127");
    }
    if (t.gps_enabled) {
        for (const auto& [label, device] :
             {std::pair{"GPS", t.gps_device}, std::pair{"GPS PPS", t.gps_pps_device}}) {
            if (device && (device->empty() || !only(*device, "/_-.:")))
                throw ApiError::bad_request(std::string(label) + " device path is invalid");
        }
        if (!t.gps_device) throw ApiError::bad_request("GPS requires a device path");
    }
}

wc::UserStore users(const Ctx& c) {
    try {
        return c.app.load_users();
    } catch (const wc::UserError&) {
        throw ApiError::internal();
    }
}

void save(const Ctx& c, const wc::UserStore& store) {
    try {
        c.app.save_users(store);
    } catch (const wc::UserError&) {
        throw ApiError::internal();
    }
}

wc::Role role_of(const std::string& name) {
    try {
        return wc::parse_role(name);
    } catch (const wc::UserError& e) {
        throw ApiError::bad_request(e.what());
    }
}

void run_live(const Ctx& c, const std::string& cmd, const std::vector<std::string>& args) {
    if (c.root().is_real_root()) wc::run_process(cmd, args);
}

void exec_best_effort(wc::sql::Connection& conn, const std::string& sql,
                      std::vector<std::string>& failures) {
    try {
        conn.exec(sql);
    } catch (const wc::sql::Error& e) {
        const std::string what = e.what();
        if (what.find("no such table") != std::string::npos) return;
        spdlog::error("factory reset: {} failed: {}", sql, what);
        failures.push_back(sql + ": " + what);
    }
}

void remove_best_effort(const wc::fs::path& path, bool tree, std::vector<std::string>& failures) {
    std::error_code ec;
    if (tree)
        wc::fs::remove_all(path, ec);
    else
        wc::fs::remove(path, ec);
    if (!ec || ec == std::errc::no_such_file_or_directory) return;
    spdlog::error("factory reset: failed to remove {}: {}", path.string(), ec.message());
    failures.push_back("remove " + path.string() + ": " + ec.message());
}

}  // namespace

Response get(Ctx& c) { return json_response(Json(c.engine().load().system)); }

Response put(Ctx& c) {
    const auto req = c.body_as<wc::SystemConfig>();
    c.require_admin("system.put");
    validate_system_config(req);
    const auto cfg = c.engine().update([&](wc::Config& cur) { cur.system = req; });
    c.audit("system.put");
    return json_response(Json(cfg.system));
}

Response apply(Ctx& c) {
    c.require_admin("system.apply");
    for (const char* id : {"hostname", "time", "ssh"}) c.engine().validate(id);
    for (const char* id : {"hostname", "time", "ssh"}) c.apply_and_audit(id);
    return json_response({{"applied", {"hostname", "time", "ssh"}}});
}

Response info(Ctx& c) {
    const auto& m = c.app.manifest;
    const auto configured = c.engine().load().system;
    const wc::Sysroot& root = c.root();

    std::map<std::string, std::string> kv;
    for (const auto& line :
         split_lines(wc::try_read_file(root.join("/etc/os-release")).value_or(""))) {
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string v = line.substr(eq + 1);
        while (!v.empty() && v.front() == '"') v.erase(v.begin());
        while (!v.empty() && v.back() == '"') v.pop_back();
        kv[line.substr(0, eq)] = v;
    }
    const auto read_first = [&](std::initializer_list<const char*> paths) -> std::string {
        for (const char* p : paths) {
            auto raw = wc::try_read_file(root.join(p));
            if (!raw) continue;
            // Device-tree strings are NUL terminated.
            while (!raw->empty() && raw->back() == '\0') raw->pop_back();
            while (!raw->empty() && raw->front() == '\0') raw->erase(raw->begin());
            const std::string v = wc::trim(*raw);
            if (!v.empty()) return v;
        }
        return "unknown";
    };
    const auto first_of = [&](const char* a, const char* b) -> std::string {
        if (kv.count(a)) return kv.at(a);
        return kv.count(b) ? kv.at(b) : "unknown";
    };
    Json macs = Json::object();
    for (const auto& name : dir_names(root.join("/sys/class/net"))) {
        if (name == "lo") continue;
        const auto addr = wc::trim(
            wc::try_read_file(root.join("/sys/class/net/" + name + "/address")).value_or(""));
        if (!addr.empty()) macs[name] = addr;
    }
    const char* revision = std::getenv("WEBCONFIG_REVISION");
    return json_response(
        {{"platform", m.platform},
         {"model", m.model},
         {"board_name", m.board_name},
         {"hardware_revision", configured.hardware_revision
                                   ? *configured.hardware_revision
                                   : read_first({"/etc/hardware-revision", "/etc/board-revision",
                                                 "/proc/device-tree/chosen/board-revision"})},
         {"serial_number", wc::encode(configured.serial_number)},
         {"has_rtc", m.has_rtc},
         {"os_name", kv.count("NAME") ? kv.at("NAME") : "unknown"},
         {"os_version", first_of("PRETTY_NAME", "VERSION")},
         {"os_revision", first_of("BUILD_ID", "VERSION_ID")},
         {"kernel_version", read_first({"/proc/sys/kernel/osrelease"})},
         {"bootloader_version", read_first({"/etc/bootloader-version", "/etc/bootloader_version",
                                            "/proc/device-tree/chosen/bootloader-version"})},
         {"software_name", "WebConfig"},
         {"software_version", WEBCONFIG_VERSION},
         {"software_revision", revision ? revision : "unknown"},
         {"os_release", kv},
         {"macs", macs},
         {"uptime_secs", wc::read_vitals(root).uptime_secs}});
}

Response reboot(Ctx& c) {
    c.require_admin("system.reboot");
    c.audit("system.reboot");
    run_live(c, "systemctl", {"reboot"});
    return json_response({{"rebooting", true}});
}

Response shutdown(Ctx& c) {
    c.require_admin("system.shutdown");
    c.audit("system.shutdown");
    run_live(c, "systemctl", {"poweroff"});
    return json_response({{"shutting_down", true}});
}

Response factory_reset(Ctx& c) {
    const auto f = c.body_strings({"confirm", "mode"});
    const std::string& mode = f[1];
    c.require_admin("system.factory-reset");
    if (f[0] != "RESET") throw ApiError::bad_request("type RESET to confirm");
    if (mode != "settings" && mode != "settings+users")
        throw ApiError::bad_request("mode must be settings|settings+users");
    c.audit("system.factory-reset", mode);

    const auto dir = c.root().webconfig_dir();
    std::vector<std::string> failures;
    if (wc::fs::exists(dir)) {
        const auto database = dir / "config.db";
        try {
            wc::sql::Connection conn(database);
            for (const char* q : {"DELETE FROM config_state", "DELETE FROM audit_entries",
                                  "DELETE FROM alert_history"})
                exec_best_effort(conn, q, failures);
        } catch (const wc::sql::Error& e) {
            failures.push_back(std::string("could not open config.db: ") + e.what());
        }
        for (const char* name : {"config.json", "config.json.bak", "audit.jsonl", "alert.jsonl",
                                 "cert.pem", "key.pem"})
            remove_best_effort(dir / name, false, failures);
        remove_best_effort(dir / "certs", true, failures);
        if (mode == "settings+users") {
            // The next owner proves possession with a new code. It is on disk
            // before the users go: without users and code nobody could claim
            // the device. While users exist, a restart just deletes the code.
            bool code_ready = false;
            try {
                c.app.setup_code->renew();
                code_ready = true;
            } catch (const std::system_error& e) {
                spdlog::error("factory reset: users kept, no new setup code: {}", e.what());
                failures.push_back(std::string("users kept, setup code: ") + e.what());
            }
            if (code_ready) {
                try {
                    wc::sql::Connection conn(database);
                    for (const char* q :
                         {"DELETE FROM group_members", "DELETE FROM groups", "DELETE FROM users"})
                        exec_best_effort(conn, q, failures);
                } catch (const wc::sql::Error& e) {
                    failures.push_back(std::string("could not open config.db for user wipe: ") +
                                       e.what());
                }
                remove_best_effort(dir / "users.json", false, failures);
            }
        }
    }
    if (!failures.empty())
        return json_response(
            {{"factory_reset", false}, {"mode", mode}, {"partial", true}, {"errors", failures}});
    run_live(c, "systemctl", {"reboot"});
    return json_response({{"factory_reset", true}, {"mode", mode}});
}

Response list_users(Ctx& c) {
    Json out = Json::array();
    const auto store = users(c);
    for (const auto& u : store.users)
        out.push_back(
            {{"username", u.username}, {"role", wc::role_name(u.role)}, {"groups", u.groups}});
    return json_response(out);
}

Response create_user(Ctx& c) {
    const auto f = c.body_strings({"username", "password", "role"});
    c.require_admin("users.create");
    const wc::Role role = role_of(f[2]);
    auto store = users(c);
    try {
        store.add(f[0], f[1], role);
    } catch (const wc::UserError& e) {
        throw ApiError::conflict(e.what());
    }
    save(c, store);
    c.audit("users.create", f[0]);
    return json_response(
        {{"username", f[0]}, {"role", wc::role_name(role)}, {"groups", Json::array()}});
}

Response list_groups(Ctx& c) {
    Json out = Json::array();
    const auto store = users(c);
    for (const auto& g : store.groups) out.push_back({{"name", g.name}, {"members", g.members}});
    return json_response(out);
}

Response create_group(Ctx& c) {
    const auto name = c.body_strings({"name"})[0];
    c.require_admin("groups.create");
    auto store = users(c);
    store.add_group(name);
    save(c, store);
    c.audit("groups.create", name);
    return json_response({{"name", name}, {"members", Json::array()}});
}

Response delete_group(Ctx& c) {
    c.require_admin("groups.delete");
    auto store = users(c);
    store.remove_group(c.params[0]);
    save(c, store);
    c.audit("groups.delete", c.params[0]);
    return json_response({{"deleted", c.params[0]}});
}

Response add_group_member(Ctx& c) {
    c.require_admin("groups.members.put");
    const auto& group = c.params[0];
    const auto& user = c.params[1];
    auto store = users(c);
    store.add_member(group, user);
    save(c, store);
    c.audit("groups.members.put", group + ":" + user);
    return json_response({{"group", group}, {"user", user}, {"member", true}});
}

Response remove_group_member(Ctx& c) {
    c.require_admin("groups.members.delete");
    const auto& group = c.params[0];
    const auto& user = c.params[1];
    auto store = users(c);
    store.remove_member(group, user);
    save(c, store);
    c.audit("groups.members.delete", group + ":" + user);
    return json_response({{"group", group}, {"user", user}, {"member", false}});
}

Response delete_user(Ctx& c) {
    c.require_admin("users.delete");
    auto store = users(c);
    try {
        store.remove(c.params[0]);
    } catch (const wc::UserError& e) {
        throw ApiError::conflict(e.what());
    }
    save(c, store);
    c.audit("users.delete", c.params[0]);
    return json_response({{"deleted", c.params[0]}});
}

Response set_role(Ctx& c) {
    const auto name = c.body_strings({"role"})[0];
    c.require_admin("users.set_role");
    const wc::Role role = role_of(name);
    auto store = users(c);
    try {
        store.set_role(c.params[0], role);
    } catch (const wc::UserError& e) {
        throw ApiError::conflict(e.what());
    }
    save(c, store);
    c.audit("users.set_role", c.params[0]);
    return json_response({{"user", c.params[0]}, {"role", name}});
}

Response change_password(Ctx& c) {
    const auto password = c.body_strings({"password"})[0];
    c.require_admin("users.change_password");
    if (password.size() < 8) throw ApiError::bad_request("password >= 8 chars");
    auto store = users(c);
    store.set_password(c.params[0], password);
    save(c, store);
    c.audit("users.change_password", c.params[0]);
    return json_response({{"ok", true}});
}

Response root_password(Ctx& c) {
    const auto password = c.body_strings({"password"})[0];
    c.require_admin("system.root_password");
    if (password.size() < 8) throw ApiError::bad_request("password >= 8 chars");
    for (const char ch : password) {
        const auto u = static_cast<unsigned char>(ch);
        if (u < 0x20 || u == 0x7f)
            throw ApiError::bad_request("password must not contain control characters or newlines");
    }
    c.audit("system.root_password");
    if (c.root().is_real_root()) {
        if (!wc::run_process("chpasswd", {}, "root:" + password + "\n").started)
            throw ApiError::internal();
    }
    return json_response({{"ok", true}});
}

}  // namespace wcd::api::system_
