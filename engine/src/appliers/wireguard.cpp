#include <arpa/inet.h>
#include <sys/stat.h>

#include <algorithm>
#include <array>

#include "util.h"
#include "wc/appliers.h"

namespace wc {

using namespace detail;

namespace {
bool is_ip(int family, const std::string& s) {
    std::array<unsigned char, 16> buf{};
    return s.find('\0') == std::string::npos && inet_pton(family, s.c_str(), buf.data()) == 1;
}

std::optional<unsigned> parse_uint(const std::string& s, unsigned max) {
    if (s.empty() || s.size() > 5) return std::nullopt;
    unsigned v = 0;
    for (const char c : s) {
        if (c < '0' || c > '9') return std::nullopt;
        v = v * 10 + static_cast<unsigned>(c - '0');
    }
    if (v > max) return std::nullopt;
    return v;
}

bool valid_allowed_ips(const std::string& value) {
    std::size_t b = 0;
    while (true) {
        const auto e = value.find(',', b);
        const auto entry = trim(value.substr(b, e == std::string::npos ? e : e - b));
        const auto slash = entry.find('/');
        if (slash == std::string::npos) return false;
        const auto addr = entry.substr(0, slash);
        const auto prefix = parse_uint(entry.substr(slash + 1), 255);
        if (!prefix) return false;
        if (!((is_ip(AF_INET, addr) && *prefix <= 32) ||
              (is_ip(AF_INET6, addr) && *prefix <= 128)))
            return false;
        if (e == std::string::npos) return true;
        b = e + 1;
    }
}

bool valid_endpoint(const std::string& value) {
    const auto colon = value.rfind(':');
    if (colon == std::string::npos) return false;
    const auto host = value.substr(0, colon);
    const auto port = parse_uint(value.substr(colon + 1), 65535);
    if (!port || *port == 0) return false;
    if (host.size() >= 2 && host.front() == '[' && host.back() == ']')
        return is_ip(AF_INET6, host.substr(1, host.size() - 2));
    return !host.empty() && only(host, ".-");
}

void check_peers(const Config& config) {
    for (const auto& p : config.security.wireguard.peers) {
        if (p.public_key.empty()) throw invalid("WireGuard peer with empty public key");
        if (p.allowed_ips.empty())
            throw invalid("peer " + p.public_key + " allowed_ips empty");
        if (!valid_allowed_ips(p.allowed_ips))
            throw invalid("peer " + p.public_key + " allowed_ips \"" + p.allowed_ips +
                          "\" is not a comma-separated CIDR list");
        if (p.endpoint && !valid_endpoint(*p.endpoint))
            throw invalid("peer " + p.public_key + " endpoint \"" + *p.endpoint +
                          "\" is not a valid host:port");
    }
}

std::string ensure_key(const Sysroot& root) {
    const auto path = root.webconfig_dir() / "wireguard.key";
    return io([&] {
        if (fs::exists(path)) return trim(read_file(path));
        make_dirs(path.parent_path());
        const std::string key = root.is_real_root() ? trim(run_cmd("wg", {"genkey"}))
                                                    : "TEST-PRIVATE-KEY-DO-NOT-USE";
        // Never readable by others, not even briefly.
        const auto old = ::umask(0077);
        try {
            write_file(path, key);
        } catch (...) {
            ::umask(old);
            throw;
        }
        ::umask(old);
        chmod_quietly(path, 0600);
        return key;
    });
}
}  // namespace

std::string render_wireguard(const Config& config, const std::string& private_key) {
    std::string s = "[Interface]\nPrivateKey = " + private_key + "\n";
    const auto& wg = config.security.wireguard;
    if (wg.port > 0) s += "ListenPort = " + std::to_string(wg.port) + "\n";
    for (const auto& p : wg.peers) {
        s += "\n[Peer]\nPublicKey = " + p.public_key + "\nAllowedIPs = " + p.allowed_ips + "\n";
        if (p.endpoint) s += "Endpoint = " + *p.endpoint + "\n";
    }
    return s;
}

void WireGuardApplier::validate(const Sysroot&, const Config& config) const {
    check_peers(config);
}

ApplyOutcome WireGuardApplier::apply(const Sysroot& root, const Config& config) const {
    check_peers(config);
    const auto path = root.join("/etc/wireguard/wg0.conf");
    const auto prior = FileBackup::capture(path);
    io([&] {
        make_dirs(path.parent_path());
        return 0;
    });
    const bool enabled = config.security.wireguard.enabled;
    write_with_parents(path, enabled ? render_wireguard(config, ensure_key(root))
                                     : std::string("# WireGuard disabled by WebConfig\n"));
    {
        const std::lock_guard<std::mutex> lock(mu_);
        netdev_ = prior;
    }
    if (root.is_real_root()) {
        try_cmd("wg-quick", {"down", "wg0"});  // ignore if already down
        if (enabled) run_cmd("wg-quick", {"up", path.string()});
    }
    return ApplyOutcome::committed();
}

void WireGuardApplier::rollback(const Sysroot& root) const {
    {
        const std::lock_guard<std::mutex> lock(mu_);
        if (netdev_) {
            const auto b = std::move(*netdev_);
            netdev_.reset();
            b.restore();
        }
    }
    if (root.is_real_root()) try_cmd("wg-quick", {"down", "wg0"});
}

}  // namespace wc
