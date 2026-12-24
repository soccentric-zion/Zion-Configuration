// Live network state, read-only. Settings are in settings.cpp.
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <netdb.h>

#include <charconv>

#include "api.h"
#include "wc/process.h"

namespace wcd::api::network {
namespace {

std::map<std::string, std::vector<std::string>> live_addresses(const wc::Sysroot& root) {
    std::map<std::string, std::vector<std::string>> out;
    ifaddrs* list = nullptr;
    if (!root.is_real_root() || getifaddrs(&list) != 0) return out;
    for (const ifaddrs* a = list; a; a = a->ifa_next) {
        if (!a->ifa_addr) continue;
        const int family = a->ifa_addr->sa_family;
        const void* address = nullptr;
        if (family == AF_INET)
            address = &reinterpret_cast<const sockaddr_in*>(a->ifa_addr)->sin_addr;
        else if (family == AF_INET6)
            address = &reinterpret_cast<const sockaddr_in6*>(a->ifa_addr)->sin6_addr;
        else
            continue;
        char text[INET6_ADDRSTRLEN] = "";
        if (inet_ntop(family, address, text, sizeof text)) out[a->ifa_name].push_back(text);
    }
    freeifaddrs(list);
    return out;
}

}  // namespace

std::optional<std::string> parse_default_gateway(const std::string& route_table) {
    for (const auto& line : split_lines(route_table)) {
        const auto f = split_words(line);  // iface destination gateway flags ...
        if (f.size() < 8 || f[1] != "00000000" || f[7] != "00000000") continue;
        in_addr gateway{};
        const auto& hex = f[2];
        const auto [end, ec] =
            std::from_chars(hex.data(), hex.data() + hex.size(), gateway.s_addr, 16);
        if (ec != std::errc{} || end != hex.data() + hex.size() || gateway.s_addr == 0) continue;
        char text[INET_ADDRSTRLEN] = "";
        if (inet_ntop(AF_INET, &gateway, text, sizeof text)) return text;
    }
    return std::nullopt;
}

Json enumerate_live(const wc::Sysroot& root) {
    Json live = Json::array();
    const auto netdir = root.join("/sys/class/net");
    auto addresses = live_addresses(root);
    for (const auto& name : dir_names(netdir)) {
        if (name == "lo") continue;
        const auto mac = wc::try_read_file(netdir / name / "address");
        const auto state = wc::try_read_file(netdir / name / "operstate");
        const bool wireless = wc::fs::exists(netdir / name / "wireless") ||
                              wc::fs::exists(netdir / name / "phy80211");
        live.push_back({{"name", name},
                        {"mac", mac ? wc::trim(*mac) : ""},
                        {"operstate", state ? wc::trim(*state) : "unknown"},
                        {"wireless", wireless},
                        // Only a physical link has a parent device.
                        {"physical", wc::fs::exists(netdir / name / "device")},
                        {"addresses", addresses[name]}});
    }
    return live;
}

std::optional<std::string> resolve_error(const std::string& name) {
    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* list = nullptr;
    const int rc = getaddrinfo(name.c_str(), nullptr, &hints, &list);
    if (rc != 0) return name + ": " + gai_strerror(rc);
    freeaddrinfo(list);
    return std::nullopt;
}

Response get(Ctx& c) { return json_response({{"live", enumerate_live(c.root())}}); }

Response connectivity_test(Ctx& c) {
    const auto run = [&](const std::string& cmd, const std::vector<std::string>& args) -> Json {
        if (!c.root().is_real_root())
            return {{"ok", false}, {"detail", "not tested (fake sysroot)"}};
        try {
            wc::run_cmd(cmd, args);
            return {{"ok", true}, {"detail", "ok"}};
        } catch (const wc::CommandError& e) {
            return {{"ok", false}, {"detail", e.what()}};
        }
    };
    Json gw = {{"ok", false}, {"detail", "no default gateway"}};
    if (const auto gateway = parse_default_gateway(
            wc::try_read_file(c.root().join("/proc/net/route")).value_or(""))) {
        gw = run("ping", {"-c", "1", "-W", "1", *gateway});
        gw["detail"] = "gateway " + *gateway + ": " + gw["detail"].get<std::string>();
    }
    Json dns = {{"ok", false}, {"detail", "not tested (fake sysroot)"}};
    if (c.root().is_real_root()) {
        const auto error = resolve_error("example.com");
        dns = {{"ok", !error}, {"detail", error ? *error : "resolved example.com"}};
    }
    return json_response({{"gateway", gw},
                          {"public", run("ping", {"-c", "1", "-W", "1", "1.1.1.1"})},
                          {"dns", dns}});
}

}  // namespace wcd::api::network
