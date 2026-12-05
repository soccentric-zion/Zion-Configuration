#include "wc/monitoring.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <ctime>
#include <sstream>

#include "wc/applier.h"
#include "wc/process.h"

namespace wc {
namespace {

template <class T>
std::optional<T> number(const std::string& s, int base = 10) {
    T v{};
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v, base);
    if (ec != std::errc{} || end != s.data() + s.size() || s.empty()) return std::nullopt;
    return v;
}

std::vector<std::string> words(const std::string& line) {
    std::istringstream in(line);
    std::vector<std::string> out;
    for (std::string w; in >> w;) out.push_back(w);
    return out;
}

std::vector<std::string> lines(const std::string& text) {
    std::istringstream in(text);
    std::vector<std::string> out;
    for (std::string l; std::getline(in, l);) out.push_back(l);
    return out;
}

std::string content(const fs::path& p) { return try_read_file(p).value_or(""); }

std::vector<fs::path> entries(const fs::path& dir) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        out.push_back(it->path());
    return out;
}

bool starts_with(const std::string& s, const std::string& prefix) {
    return s.rfind(prefix, 0) == 0;
}

std::uint64_t read_u64_file(const fs::path& p) {
    return number<std::uint64_t>(trim(content(p))).value_or(0);
}

std::uint64_t saturating_kib_to_bytes(std::uint64_t kib) {
    return kib > UINT64_MAX / 1024 ? UINT64_MAX : kib * 1024;
}

std::array<double, 3> read_loadavg(const Sysroot& root) {
    std::array<double, 3> out{};
    const auto parts = words(content(root.join("/proc/loadavg")));
    for (std::size_t i = 0; i < out.size() && i < parts.size(); ++i) {
        double v = 0.0;
        const auto& s = parts[i];
        const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
        if (ec == std::errc{} && end == s.data() + s.size()) out[i] = v;
    }
    return out;
}

std::uint64_t read_meminfo_field(const Sysroot& root, const std::string& prefix) {
    for (const auto& line : lines(content(root.join("/proc/meminfo")))) {
        if (!starts_with(line, prefix)) continue;
        std::string rest = trim(line.substr(prefix.size()));
        while (rest.size() >= 2 && rest.compare(rest.size() - 2, 2, "kB") == 0)
            rest.resize(rest.size() - 2);
        return number<std::uint64_t>(trim(rest)).value_or(0);
    }
    return 0;
}

std::uint64_t read_uptime(const Sysroot& root) {
    const auto parts = words(content(root.join("/proc/uptime")));
    if (parts.empty()) return 0;
    return number<std::uint64_t>(parts[0].substr(0, parts[0].find('.'))).value_or(0);
}

bool is_physical_source(const std::string& s) {
    return starts_with(s, "/dev/") && !starts_with(s, "/dev/mapper/") &&
           !starts_with(s, "/dev/dm-") && !starts_with(s, "/dev/loop") &&
           !starts_with(s, "/dev/zram");
}

// {total, available} in bytes.
std::pair<std::uint64_t, std::uint64_t> fs_usage(const Sysroot& root, const std::string& target) {
    std::string key = target.substr(std::min(target.find_first_not_of('/'), target.size()));
    std::replace(key.begin(), key.end(), '/', '_');
    // Test hint file, used instead of the live filesystem when present.
    if (const auto raw = try_read_file(root.root() / "sys-block-usage" / key)) {
        const auto w = words(*raw);
        return {w.size() > 0 ? number<std::uint64_t>(w[0]).value_or(0) : 0,
                w.size() > 1 ? number<std::uint64_t>(w[1]).value_or(0) : 0};
    }
    if (!root.is_real_root()) return {0, 0};
    const auto res = run_process("df", {"-P", "-k", "--", target});
    if (!res.ok()) return {0, 0};
    const auto out = lines(res.out);
    if (out.size() < 2) return {0, 0};
    const auto f = words(out[1]);
    if (f.size() < 4) return {0, 0};
    const auto total = number<std::uint64_t>(f[1]);
    const auto avail = number<std::uint64_t>(f[3]);
    if (!total || !avail) return {0, 0};
    return {saturating_kib_to_bytes(*total), saturating_kib_to_bytes(*avail)};
}

std::vector<Mount> read_mounts(const Sysroot& root) {
    static const std::array<const char*, 9> kinds = {"ext4", "ext3",     "ext2",    "btrfs", "f2fs",
                                                     "vfat", "squashfs", "overlay", "tmpfs"};
    std::vector<Mount> out;
    for (const auto& line : lines(content(root.join("/proc/mounts")))) {
        const auto w = words(line);
        if (w.size() < 3 || std::find(kinds.begin(), kinds.end(), w[2]) == kinds.end()) continue;
        const auto [total, avail] = fs_usage(root, w[1]);
        out.push_back({w[0], w[1], w[2], is_physical_source(w[0]), total, avail});
    }
    return out;
}

// {total, free} in bytes, summed over all swap areas.
std::pair<std::uint64_t, std::uint64_t> read_swap(const Sysroot& root) {
    std::uint64_t total = 0;
    std::uint64_t used = 0;
    const auto add = [](std::uint64_t a, std::uint64_t b) {
        return a > UINT64_MAX - b ? UINT64_MAX : a + b;
    };
    const auto all = lines(content(root.join("/proc/swaps")));
    for (std::size_t i = 1; i < all.size(); ++i) {
        const auto f = words(all[i]);
        if (f.size() < 4) continue;
        const auto t = number<std::uint64_t>(f[2]);
        const auto u = number<std::uint64_t>(f[3]);
        if (!t || !u) continue;
        total = add(total, saturating_kib_to_bytes(*t));
        used = add(used, saturating_kib_to_bytes(*u));
    }
    return {total, total > used ? total - used : 0};
}

bool zone_throttled(const fs::path& zone) {
    for (const auto& c : entries(zone)) {
        if (starts_with(c.filename().string(), "cdev") && read_u64_file(c / "cur_state") > 0)
            return true;
    }
    return false;
}

std::int64_t millideg(const fs::path& p) {
    return number<std::int64_t>(trim(content(p))).value_or(0);
}

std::vector<TempZone> read_thermal(const Sysroot& root) {
    std::vector<TempZone> out;
    for (const auto& dir : entries(root.join("/sys/class/thermal"))) {
        const std::string name = dir.filename().string();
        if (!starts_with(name, "thermal_zone")) continue;
        out.push_back({name, millideg(dir / "temp"), zone_throttled(dir)});
    }
    for (const auto& dir : entries(root.join("/sys/class/hwmon"))) {
        const std::string hwmon = dir.filename().string();
        const std::string chip = trim(content(dir / "name"));
        for (const auto& file : entries(dir)) {
            std::string name = file.filename().string();
            const std::string suffix = "_input";
            if (!starts_with(name, "temp") || name.size() < suffix.size() ||
                name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0)
                continue;
            name.resize(name.size() - suffix.size());
            out.push_back({hwmon + ":" + chip + ":" + name, millideg(file), false});
        }
    }
    return out;
}

std::vector<NetStats> read_net_stats(const Sysroot& root) {
    std::vector<NetStats> out;
    for (const auto& dir : entries(root.join("/sys/class/net"))) {
        const std::string iface = dir.filename().string();
        if (iface == "lo") continue;
        out.push_back({iface, read_u64_file(dir / "statistics/rx_bytes"),
                       read_u64_file(dir / "statistics/tx_bytes")});
    }
    return out;
}

std::optional<std::uint64_t> read_boot_count(const Sysroot& root) {
    if (!root.is_real_root()) return std::nullopt;
    const auto res = run_process("journalctl", {"--list-boots", "--no-pager"});
    if (!res.ok()) return std::nullopt;
    std::uint64_t n = 0;
    for (const auto& l : lines(res.out))
        if (!trim(l).empty()) ++n;
    if (n == 0) return std::nullopt;
    return n;
}

std::optional<std::int64_t> parse_iso_date_to_secs(const std::string& text) {
    const std::string s = trim(text);
    if (s.size() < 10 || s[4] != '-' || s[7] != '-') return std::nullopt;
    const auto y = number<unsigned>(s.substr(0, 4));
    const auto m = number<unsigned>(s.substr(5, 2));
    const auto d = number<unsigned>(s.substr(8, 2));
    if (!y || !m || !d || *m < 1 || *m > 12 || *d < 1) return std::nullopt;
    const bool leap = (*y % 4 == 0 && *y % 100 != 0) || *y % 400 == 0;
    const std::array<unsigned, 12> days = {31, leap ? 29u : 28u, 31, 30, 31, 30, 31, 31, 30, 31, 30,
                                           31};
    if (*d > days[*m - 1]) return std::nullopt;
    std::tm tm{};
    tm.tm_year = static_cast<int>(*y) - 1900;
    tm.tm_mon = static_cast<int>(*m) - 1;
    tm.tm_mday = static_cast<int>(*d);
    return static_cast<std::int64_t>(timegm(&tm));
}

}  // namespace

std::vector<CertExpiry> cert_expiries(const std::vector<CertMeta>& certs, std::uint64_t now_secs) {
    std::vector<CertExpiry> out;
    for (const auto& c : certs) {
        if (const auto expiry = parse_iso_date_to_secs(c.not_after))
            out.push_back({c.id, (*expiry - static_cast<std::int64_t>(now_secs)) / 86400});
    }
    return out;
}

Vitals read_vitals(const Sysroot& root) {
    Vitals v;
    v.load = read_loadavg(root);
    v.mem_total_kb = read_meminfo_field(root, "MemTotal:");
    v.mem_available_kb = read_meminfo_field(root, "MemAvailable:");
    v.mounts = read_mounts(root);
    std::tie(v.swap_total_bytes, v.swap_free_bytes) = read_swap(root);
    v.temperatures = read_thermal(root);
    v.net = read_net_stats(root);
    v.uptime_secs = read_uptime(root);
    v.boot_count = read_boot_count(root);
    const std::string reason = trim(content(root.webconfig_dir() / "last-boot-reason"));
    if (!reason.empty()) v.last_boot_reason = reason;
    return v;
}

std::optional<std::uint8_t> parse_extcsd_life_time(const std::string& output) {
    std::optional<std::uint8_t> worst;
    for (const auto& line : lines(output)) {
        if (line.find("LIFE_TIME_EST_TYP") == std::string::npos) continue;
        const auto at = line.rfind("0x");
        const std::string hex = at == std::string::npos ? line : line.substr(at + 2);
        if (const auto v = number<std::uint8_t>(trim(hex), 16))
            worst = worst ? std::max(*worst, *v) : *v;
    }
    return worst;
}

std::optional<std::uint8_t> read_emmc_wear(const Sysroot& root, const std::string& dev) {
    for (const auto& path : {root.join("/sys/block/" + dev + "/device/life_time_estimate"),
                             root.root() / "fake-extcsd" / dev}) {
        if (const auto raw = try_read_file(path))
            if (const auto v = number<std::uint8_t>(trim(*raw))) return v;
    }
    if (root.is_real_root()) {
        const auto res = run_process("mmc", {"extcsd", "read", "/dev/" + dev});
        if (res.ok()) return parse_extcsd_life_time(res.out);
    }
    return std::nullopt;
}

void to_json(Json& j, const Mount& v) {
    j = Json{{"source", v.source},           {"target", v.target},
             {"fstype", v.fstype},           {"physical", v.physical},
             {"total_bytes", v.total_bytes}, {"avail_bytes", v.avail_bytes}};
}
void to_json(Json& j, const TempZone& v) {
    j = Json{{"zone", v.zone}, {"temp_millideg_c", v.temp_millideg_c}, {"throttled", v.throttled}};
}
void to_json(Json& j, const NetStats& v) {
    j = Json{{"iface", v.iface}, {"rx_bytes", v.rx_bytes}, {"tx_bytes", v.tx_bytes}};
}
void to_json(Json& j, const CertExpiry& v) {
    j = Json{{"id", v.id}, {"days_until_expiry", v.days_until_expiry}};
}
void to_json(Json& j, const Vitals& v) {
    j = Json{{"load", v.load},
             {"mem_total_kb", v.mem_total_kb},
             {"mem_available_kb", v.mem_available_kb},
             {"mounts", encode(v.mounts)},
             {"swap_total_bytes", v.swap_total_bytes},
             {"swap_free_bytes", v.swap_free_bytes},
             {"temperatures", encode(v.temperatures)},
             {"net", encode(v.net)},
             {"uptime_secs", v.uptime_secs},
             {"boot_count", encode(v.boot_count)},
             {"last_boot_reason", encode(v.last_boot_reason)},
             {"cert_expiries", encode(v.cert_expiries)}};
}

}  // namespace wc
