#include <cstdio>
#include <cstdlib>

#include "api.h"
#include "wc/monitoring.h"
#include "wc/process.h"
#include "wc/sqlite.h"

namespace wcd::api::system_ {
namespace {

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
    const auto cfg = c.engine().update([&](wc::Config& cur) { cur.system = req; });
    c.audit("system.put");
    return json_response(Json(cfg.system));
}

Response info(Ctx& c) {
    const auto& m = c.app.manifest;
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
    // What the device service knows. Without it the page still shows the rest
    // and says why these are missing.
    Json device = nullptr;
    std::string device_error;
    try {
        const auto s = c.app.istate->system_info();
        device = {{"hostname", s.hostname()},
                  {"serial_number", s.serial()},
                  {"hardware_revision", s.hw_revision()},
                  {"board_variant", s.board_variant()},
                  {"firmware_version", s.firmware_version()},
                  {"suite_version", s.suite_version()},
                  {"state", s.istate_state()},
                  {"provisioning_state", s.provisioning_state()},
                  {"boot_count", s.boot_count()},
                  {"clean_shutdown", s.clean_shutdown()}};
    } catch (const wc::IstateError& e) {
        if (e.kind() == wc::IstateError::Kind::Starting) throw;
        device_error = e.what();
    }
    const char* revision = std::getenv("WEBCONFIG_REVISION");
    return json_response(
        {{"platform", m.platform},
         {"model", m.model},
         {"board_name", m.board_name},
         {"device", device},
         {"device_error", device_error.empty() ? Json(nullptr) : Json(device_error)},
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

Response power(Ctx& c) {
    const auto action = c.body_strings({"action"})[0];
    c.require_admin("system.power");
    if (action != "reboot" && action != "poweroff")
        throw ApiError::bad_request("action must be reboot or poweroff");
    const auto reply = c.app.istate->power(action, c.user);
    if (!reply.ok()) {
        const std::string why =
            reply.code() == "busy"
                ? "An update is being installed. Wait until it is finished, then try again."
                : "The device refused: " + reply.message();
        c.audit("system.power", action + ": refused: " + reply.message());
        throw ApiError::conflict(why);
    }
    c.audit("system.power", action);
    return json_response({{"action", action}});
}

Response factory_reset(Ctx& c) {
    const auto f = c.body_strings({"confirm", "mode"});
    const std::string& mode = f[1];
    c.require_admin("system.factory-reset");
    if (f[0] != "RESET") throw ApiError::bad_request("type RESET to confirm");
    if (mode != "settings" && mode != "settings+users")
        throw ApiError::bad_request("mode must be settings|settings+users");

    // The device first: if it cannot do it, nothing is erased and the reset
    // can be repeated. "ok" means ordered: istate restarts the device in a few
    // seconds and the rest is cleared while it starts.
    const bool everything = mode == "settings+users";
    const auto reset =
        everything ? c.app.istate->factory_reset(c.user) : c.app.istate->reset(c.user);
    if (!reset.ok()) {
        c.audit("system.factory-reset", mode + ": refused: " + reset.message());
        throw ApiError(409, "the device refused the reset: " + reset.message());
    }
    if (everything) {
        // That empties our data directory too, accounts included.
        c.app.sessions.clear();
        return json_response({{"factory_reset", true}, {"mode", mode}, {"restarting", true}});
    }
    // A system reset leaves our data directory alone because the accounts are
    // in it, so the settings and logs of this service are ours to clear.
    const auto dir = c.root().webconfig_dir();
    std::vector<std::string> failures;
    if (wc::fs::exists(dir)) {
        const auto database = dir / "config.db";
        try {
            wc::sql::Connection conn(database);
            for (const char* q : {"DELETE FROM config_state", "DELETE FROM config_state_backup",
                                  "DELETE FROM audit_entries", "DELETE FROM alert_history"})
                exec_best_effort(conn, q, failures);
        } catch (const wc::sql::Error& e) {
            failures.push_back(std::string("could not open config.db: ") + e.what());
        }
        for (const char* name : {"config.json", "config.json.bak", "audit.jsonl", "alert.jsonl",
                                 "cert.pem", "key.pem"})
            remove_best_effort(dir / name, false, failures);
        remove_best_effort(dir / "certs", true, failures);
        c.engine().store.forget();
        c.app.alert_history().forget();
    }
    c.app.sessions.clear();
    if (!failures.empty()) {
        c.audit("system.factory-reset", mode + ": incomplete");
        return json_response({{"factory_reset", false},
                              {"mode", mode},
                              {"restarting", true},
                              {"partial", true},
                              {"errors", failures}});
    }
    // The reset empties the audit log; this entry starts the new one.
    c.audit("system.factory-reset", mode);
    return json_response({{"factory_reset", true}, {"mode", mode}, {"restarting", true}});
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
    c.app.sessions.erase_user(c.params[0]);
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
    c.app.sessions.erase_user(c.params[0]);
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
    c.app.sessions.erase_user(c.params[0], session_cookie(c.req));
    c.audit("users.change_password", c.params[0]);
    return json_response({{"ok", true}});
}

}  // namespace wcd::api::system_
