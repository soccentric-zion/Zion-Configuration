// Read-only vitals from /proc and /sys under a sysroot.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "wc/config.h"
#include "wc/sysroot.h"

namespace wc {

struct Mount {
    std::string source;
    std::string target;
    std::string fstype;
    bool physical = false;
    std::uint64_t total_bytes = 0;
    std::uint64_t avail_bytes = 0;
};

struct TempZone {
    std::string zone;
    std::int64_t temp_millideg_c = 0;
    bool throttled = false;
};

struct NetStats {
    std::string iface;
    std::uint64_t rx_bytes = 0;
    std::uint64_t tx_bytes = 0;
};

struct CertExpiry {
    std::string id;
    std::int64_t days_until_expiry = 0;
};

struct Vitals {
    std::array<double, 3> load{};
    std::uint64_t mem_total_kb = 0;
    std::uint64_t mem_available_kb = 0;
    std::vector<Mount> mounts;
    std::uint64_t swap_total_bytes = 0;
    std::uint64_t swap_free_bytes = 0;
    std::vector<TempZone> temperatures;
    std::vector<NetStats> net;
    std::uint64_t uptime_secs = 0;
    std::optional<std::uint64_t> boot_count;
    std::optional<std::string> last_boot_reason;
    std::vector<CertExpiry> cert_expiries;
};

void to_json(Json& j, const Mount& v);
void to_json(Json& j, const TempZone& v);
void to_json(Json& j, const NetStats& v);
void to_json(Json& j, const CertExpiry& v);
void to_json(Json& j, const Vitals& v);

Vitals read_vitals(const Sysroot& root);
// Certificates whose not_after does not start with a valid YYYY-MM-DD are skipped.
std::vector<CertExpiry> cert_expiries(const std::vector<CertMeta>& certs, std::uint64_t now_secs);
std::optional<std::uint8_t> read_emmc_wear(const Sysroot& root, const std::string& dev);
// Worst LIFE_TIME_EST_TYP value in `mmc extcsd read` output.
std::optional<std::uint8_t> parse_extcsd_life_time(const std::string& output);

}  // namespace wc
