#include <charconv>

#include "api.h"
#include "wc/applier.h"

namespace wcd::api::network {
namespace {

std::vector<std::string> live_addresses(const wc::Sysroot& root, const std::string& iface) {
    std::vector<std::string> out;
    if (!root.is_real_root()) return out;
    try {
        const Json entries =
            wc::parse_json(wc::run_cmd("ip", {"-j", "address", "show", "dev", iface}));
        if (!entries.is_array()) return out;
        for (const auto& e : entries) {
            if (!e.is_object() || !e.contains("addr_info") || !e["addr_info"].is_array()) continue;
            for (const auto& a : e["addr_info"])
                if (a.is_object() && a.contains("local") && a["local"].is_string())
                    out.push_back(a["local"].get<std::string>());
        }
    } catch (const std::runtime_error&) {
        out.clear();
    }
    return out;
}


}  // namespace

std::optional<std::string> first_wireless_iface(const wc::Sysroot& root) {
    for (const auto& name : dir_names(root.join("/sys/class/net"))) {
        if (name == "lo") continue;
        if (wc::fs::exists(root.join("/sys/class/net/" + name + "/wireless")) ||
            wc::fs::exists(root.join("/sys/class/net/" + name + "/phy80211")))
            return name;
    }
    return std::nullopt;
}

Json enumerate_live(const wc::Sysroot& root) {
    Json live = Json::array();
    const auto netdir = root.join("/sys/class/net");
    for (const auto& name : dir_names(netdir)) {
        if (name == "lo") continue;
        const auto mac = wc::try_read_file(netdir / name / "address");
        const auto state = wc::try_read_file(netdir / name / "operstate");
        live.push_back({{"name", name},
                        {"mac", mac ? wc::trim(*mac) : ""},
                        {"operstate", state ? wc::trim(*state) : "unknown"},
                        {"addresses", live_addresses(root, name)}});
    }
    return live;
}

Response get(Ctx& c) {
    const auto cfg = c.engine().load();
    return json_response({{"config", Json(cfg.network)}, {"live", enumerate_live(c.root())}});
}

Response put(Ctx& c) {
    const auto req = c.body_as<wc::NetworkConfig>();
    c.require_admin("network.put");
    const auto cfg = c.engine().update([&](wc::Config& cur) { cur.network = req; });
    c.audit("network.put");
    return json_response(Json(cfg.network));
}

Response apply(Ctx& c) {
    c.require_admin("network.apply");
    for (const char* id : {"networkd", "firewall", "wifi", "ap"}) c.engine().validate(id);
    const auto outcome = c.apply_and_audit("networkd");
    const std::uint64_t window = outcome.provisional ? outcome.confirm_window_secs : 0;
    for (const std::string subsystem : {"firewall", "wifi", "ap"}) {
        try {
            c.apply_and_audit(subsystem);
        } catch (const std::exception& e) {
            if (!outcome.provisional) throw;
            throw ApiError::conflict(
                subsystem + " apply failed (" + e.what() +
                "); networkd was already applied provisionally (confirm_window_secs=" +
                std::to_string(window) +
                ") — a rollback timer is pending unless you confirm now or fix and re-apply "
                "before it expires");
        }
    }
    return json_response(
        {{"provisional", outcome.provisional}, {"confirm_window_secs", window}});
}

Response confirm(Ctx& c) {
    c.require_admin("network.confirm");
    const bool ok = c.engine().take_pending().has_value();
    c.audit("network.confirm", std::string("confirmed=") + (ok ? "true" : "false"));
    return json_response({{"confirmed", ok}});
}

Response rollback(Ctx& c) {
    c.require_admin("network.rollback");
    c.engine().take_pending();
    c.engine().rollback("networkd");
    for (const char* id : {"firewall", "wifi", "ap"}) {
        try {
            c.engine().rollback(id);
        } catch (const std::exception& e) {
            spdlog::warn("rollback of {} failed: {}", id, e.what());
        }
    }
    c.audit("network.rollback");
    return json_response({{"rolled_back", true}});
}

Response scan(Ctx& c) {
    Json nets = Json::array();
    const auto iface =
        c.root().is_real_root() ? first_wireless_iface(c.root()) : std::nullopt;
    if (!iface) return json_response(nets);
    std::optional<std::pair<std::string, int>> cur;
    const auto flush = [&] {
        if (cur) nets.push_back({{"ssid", cur->first}, {"signal_dbm", cur->second}});
        cur.reset();
    };
    for (const auto& raw : split_lines(wc::run_cmd("iw", {"dev", *iface, "scan"}))) {
        const auto line = wc::trim(raw);
        if (starts_with(line, "BSS ")) {
            flush();
            cur.emplace("", 0);
        } else if (cur && starts_with(line, "SSID: ")) {
            cur->first = wc::trim(line.substr(6));
        } else if (cur && starts_with(line, "signal: ")) {
            const auto words = split_words(line.substr(8));
            int dbm = 0;
            if (!words.empty()) {
                // "-52.00": only a whole number parses, as before.
                const auto& w = words[0];
                const auto [end, ec] = std::from_chars(w.data(), w.data() + w.size(), dbm);
                if (ec != std::errc{} || end != w.data() + w.size()) dbm = 0;
            }
            cur->second = dbm;
        }
    }
    flush();
    return json_response(nets);
}

Response connectivity_test(Ctx& c) {
    const auto cfg = c.engine().load();
    std::string gateway = "192.168.1.1";
    for (const auto& i : cfg.network.interfaces) {
        if (!i.gateway) continue;
        gateway = *i.gateway;
        break;
    }
    const auto run = [&](const std::string& cmd,
                         const std::vector<std::string>& args) -> std::pair<bool, std::string> {
        if (!c.root().is_real_root()) return {true, "skipped (fake sysroot)"};
        try {
            wc::run_cmd(cmd, args);
            return {true, "ok"};
        } catch (const wc::ApplyError& e) {
            return {false, e.what()};
        }
    };
    // A gateway beginning with '-' would be read by ping as an option.
    const auto gw = starts_with(gateway, "-")
                        ? std::pair<bool, std::string>{false, "invalid gateway address"}
                        : run("ping", {"-c", "1", "-W", "1", gateway});
    const auto pub = run("ping", {"-c", "1", "-W", "1", "1.1.1.1"});
    const auto dns = run("getent", {"hosts", "example.com"});
    std::string detail;
    if (!dns.first)
        detail = "resolve failed: " + dns.second;
    else if (!cfg.network.dns_servers.empty())
        detail = "resolved example.com via the system resolver (configured DNS preference: " +
                 cfg.network.dns_servers.front() + ")";
    else
        detail = "resolved example.com via the system resolver (no global DNS override "
                 "configured)";
    return json_response(
        {{"gateway", {{"ok", gw.first}, {"detail", "gateway " + gateway + ": " + gw.second}}},
         {"public", {{"ok", pub.first}, {"detail", pub.second}}},
         {"dns", {{"ok", dns.first}, {"detail", detail}}}});
}

}  // namespace wcd::api::network
