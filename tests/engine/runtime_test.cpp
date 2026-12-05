// Alerts, update backends and monitoring.
#include <gtest/gtest.h>

#include <cmath>
#include <map>

#include "support.h"
#include "wc/alert.h"
#include "wc/monitoring.h"
#include "wc/update.h"

using test::TempDir;
using S = wc::AlertState;

namespace {
wc::AlertRule rule(const std::string& id, const std::string& metric, const std::string& op,
                   double threshold, std::uint64_t duration) {
    return {id, true, metric, op, threshold, duration, {"ui"}};
}
wc::Vitals vitals(double temp_c) {
    wc::Vitals v;
    v.temperatures.push_back(
        {"thermal_zone0", static_cast<std::int64_t>(temp_c * 1000), false});
    return v;
}
wc::Vitals with_certs(std::vector<wc::CertExpiry> certs) {
    auto v = vitals(40);
    v.cert_expiries = std::move(certs);
    return v;
}
// The value a metric resolves to, observed through a rule that always matches.
std::optional<double> metric(const std::string& name, const wc::Vitals& v) {
    wc::AlertEngine e;
    const auto events = e.evaluate({rule("m", name, "<", 1e18, 0)}, v, 0);
    if (events.empty()) return std::nullopt;
    return events[0].value;
}
}  // namespace

TEST(Alert, CertWildcardResolvesToMinimumDays) {
    EXPECT_FALSE(metric("cert.*", vitals(40)));
    EXPECT_EQ(metric("cert.*", with_certs({{"ca", 120}, {"mqtt", 10}, {"old", -2}})), -2.0);
}
TEST(Alert, CertIdResolves) {
    const auto v = with_certs({{"ca-root", 120}, {"mqtt-client", 10}});
    EXPECT_EQ(metric("cert.ca-root", v), 120.0);
    EXPECT_EQ(metric("cert.mqtt-client", v), 10.0);
    EXPECT_FALSE(metric("cert.missing", v));
}
TEST(Alert, CertExpiryRuleFiresWithin30Days) {
    const std::vector<wc::AlertRule> rules = {rule("cert-expiry", "cert.*", "<", 30, 0)};
    EXPECT_TRUE(wc::AlertEngine{}.evaluate(rules, with_certs({{"ca", 120}}), 0).empty());
    for (const int days : {10, -5}) {
        const auto e = wc::AlertEngine{}.evaluate(rules, with_certs({{"ca", days}}), 0);
        ASSERT_EQ(e.size(), 1u);
        EXPECT_EQ(e[0].state, S::Fired);
    }
}
TEST(Alert, FiresOnlyAfterDurationHolds) {
    wc::AlertEngine eng;
    const std::vector<wc::AlertRule> rules = {rule("hot", "temp", ">", 85, 60)};
    EXPECT_TRUE(eng.evaluate(rules, vitals(90), 0).empty());
    EXPECT_FALSE(eng.is_firing("hot"));
    EXPECT_TRUE(eng.evaluate(rules, vitals(90), 30).empty());
    const auto e = eng.evaluate(rules, vitals(90), 60);
    ASSERT_EQ(e.size(), 1u);
    EXPECT_EQ(e[0].state, S::Fired);
    EXPECT_TRUE(eng.is_firing("hot"));
    const auto c = eng.evaluate(rules, vitals(40), 70);
    ASSERT_EQ(c.size(), 1u);
    EXPECT_EQ(c[0].state, S::Cleared);
    EXPECT_FALSE(eng.is_firing("hot"));
    EXPECT_TRUE(eng.evaluate(rules, vitals(90), 72).empty()) << "no immediate refire";
    ASSERT_EQ(eng.evaluate(rules, vitals(90), 132).size(), 1u);
}
TEST(Alert, DisabledRuleNeverFiresAndDisablingClears) {
    wc::AlertEngine eng;
    auto r = rule("hot", "temp", ">", 85, 0);
    r.enabled = false;
    EXPECT_TRUE(eng.evaluate({r}, vitals(90), 0).empty());
    EXPECT_TRUE(eng.evaluate({r}, vitals(90), 100).empty());
    r.enabled = true;
    eng.evaluate({r}, vitals(90), 101);
    EXPECT_TRUE(eng.is_firing("hot"));
    r.enabled = false;
    const auto e = eng.evaluate({r}, vitals(90), 105);
    ASSERT_EQ(e.size(), 1u);
    EXPECT_EQ(e[0].state, S::Cleared);
    EXPECT_TRUE(std::isnan(e[0].value));
    EXPECT_FALSE(eng.is_firing("hot"));
}
TEST(Alert, ClearAllFlushesFiringRules) {
    wc::AlertEngine eng;
    eng.evaluate({rule("hot", "temp", ">", 85, 0)}, vitals(90), 0);
    const auto clears = eng.clear_all(10);
    ASSERT_EQ(clears.size(), 1u);
    EXPECT_EQ(clears[0].state, S::Cleared);
    EXPECT_FALSE(eng.is_firing("hot"));
    EXPECT_TRUE(eng.clear_all(20).empty());
}
TEST(Alert, HistoryRecordsAndTrims) {
    TempDir d;
    const wc::AlertHistory lines(d / "alert.jsonl", 3);
    for (int i = 0; i < 10; ++i)
        lines.record({"t=" + std::to_string(i), "r", S::Fired, double(i)});
    EXPECT_EQ(lines.read_all().size(), 3u);
    const wc::AlertHistory db(d / "config.db", 2);
    for (int i = 0; i < 3; ++i) db.record({"t=" + std::to_string(i), "disk", S::Fired, double(i)});
    const auto events = db.read_all();
    ASSERT_EQ(events.size(), 2u);
    EXPECT_EQ(events[0].value, 1.0);
}
TEST(Alert, ThrottledAndWatchdogMetrics) {
    auto v = vitals(40);
    v.temperatures[0].throttled = true;
    EXPECT_EQ(metric("temp.throttled", v), 1.0);
    v.temperatures[0].throttled = false;
    EXPECT_EQ(metric("temp.throttled", v), 0.0);
    wc::Vitals w;
    EXPECT_EQ(metric("boot.watchdog", w), 0.0);
    w.last_boot_reason = "Power-on reset";
    EXPECT_EQ(metric("boot.watchdog", w), 0.0);
    w.last_boot_reason = "Watchdog timeout";
    EXPECT_EQ(metric("boot.watchdog", w), 1.0);
    w.last_boot_reason = "hardware reset";
    EXPECT_EQ(metric("boot.watchdog", w), 1.0);
}
TEST(Alert, MergeDefaultsRespectsUserOverrides) {
    const auto merged = wc::merge_defaults(
        {rule("disk-full", "disk.pct", ">", 90, 60), rule("watchdog-reset", "boot.watchdog", ">", 0, 0)},
        {rule("disk-full", "disk.pct", ">", 95, 30), rule("custom", "temp", ">", 80, 10)});
    std::map<std::string, double> by_id;
    for (const auto& r : merged) by_id[r.id] = r.threshold;
    EXPECT_EQ(by_id.size(), 3u);
    EXPECT_EQ(by_id["disk-full"], 95);
    EXPECT_TRUE(by_id.count("watchdog-reset") && by_id.count("custom"));
}
TEST(Alert, DefaultsEnabledAndTimestampsAreIso8601) {
    EXPECT_TRUE(wc::AlertsConfig{}.enabled);
    const auto e =
        wc::AlertEngine{}.evaluate({rule("hot", "temp", ">", 85, 0)}, vitals(90), 1767225600);
    ASSERT_EQ(e.size(), 1u);
    EXPECT_EQ(e[0].ts, "2026-01-01T00:00:00Z");
}

namespace {
wc::SlotStatus slot(const std::string& name, bool running, bool confirmed) {
    return {name, "2.3", running, confirmed, confirmed ? "good" : "unknown"};
}
wc::UpdateError::Kind kind_of(const wc::BundleManifest& m,
                              const std::optional<std::string>& variant) {
    try {
        wc::check_compatibility_against(m, "zion", variant);
    } catch (const wc::UpdateError& e) {
        return e.kind();
    }
    return wc::UpdateError::Kind::Other;
}
wc::fs::path bundle(const TempDir& d, const std::string& platform) {
    const auto path = d / "update.raucb";
    test::put(path, "FAKE");
    test::put(path.string() + ".manifest.json",
              wc::Json{{"platform", platform}, {"version", "1.0"}}.dump());
    return path;
}
}  // namespace

TEST(Update, MockReportsSlots) {
    wc::MockUpdateBackend b({slot("A", true, true), slot("B", false, false)});
    ASSERT_EQ(b.slots().size(), 2u);
    EXPECT_EQ(b.slots()[0].slot, "A");
    EXPECT_TRUE(b.slots()[0].running);
}
TEST(Update, Compatibility) {
    using K = wc::UpdateError::Kind;
    EXPECT_EQ(kind_of({"other", std::nullopt, "1.0", std::nullopt}, std::nullopt),
              K::Incompatible);
    EXPECT_EQ(kind_of({"zion", "pro", "1.0", std::nullopt}, "std"), K::IncompatibleVariant);
    EXPECT_NO_THROW(
        wc::check_compatibility_against({"zion", "std", "1", std::nullopt}, "zion", "std"));
    EXPECT_NO_THROW(wc::check_compatibility_against({"zion", "pro", "1", std::nullopt}, "zion",
                                                    std::nullopt));
    EXPECT_NO_THROW(wc::check_compatibility_against(
        {"zion", std::nullopt, "1", std::nullopt}, "zion", "std"));
}
TEST(Update, ParsesRaucInfo) {
    const auto m = wc::parse_manifest_from_rauc_info(
        "Compatible:  'zion'\nVersion:     '2.0.0'\nVariant:     'pro'\n"
        "Build:       '2026-01-01T00:00:00Z'\nDescription: 'Zion Reference update'\n");
    EXPECT_EQ(m.platform, "zion");
    EXPECT_EQ(m.version, "2.0.0");
    EXPECT_EQ(m.variant, "pro");
    EXPECT_EQ(m.description, "Zion Reference update");
    EXPECT_EQ(kind_of(m, "std"), wc::UpdateError::Kind::IncompatibleVariant);
    EXPECT_FALSE(
        wc::parse_manifest_from_rauc_info("Compatible:  'zion'\nVersion: '1'\n").variant);
}
TEST(Update, MockInstallStagesAndRecords) {
    TempDir d;
    const auto path = bundle(d, wc::build_platform()).string();
    wc::MockUpdateBackend b({slot("A", true, true)});
    EXPECT_EQ(b.verify_bundle(path).platform, wc::build_platform());
    std::vector<wc::InstallStage> stages;
    b.install(path, [&](const wc::InstallProgress& p) { stages.push_back(p.stage); });
    EXPECT_EQ(stages, (std::vector<wc::InstallStage>{wc::InstallStage::Write,
                                                     wc::InstallStage::Done}));
    EXPECT_EQ(b.installs().size(), 1u);
    b.reboot_to_apply();
    EXPECT_TRUE(b.rebooted());
    EXPECT_FALSE(b.marked_good());
    b.mark_good();
    EXPECT_TRUE(b.marked_good());
}
TEST(Update, MockRefusesIncompatibleBundle) {
    TempDir d;
    wc::MockUpdateBackend b;
    EXPECT_THROW(b.verify_bundle(bundle(d, "other-platform").string()), wc::UpdateError);
}

namespace {
void fake_proc(const TempDir& d) {
    test::put(d / "proc/loadavg", "0.10 0.20 0.30 1/100 1234\n");
    test::put(d / "proc/meminfo", "MemTotal:       1024000 kB\nMemAvailable:    512000 kB\n");
    test::put(d / "proc/uptime", "12345.67 67890.12\n");
    test::put(d / "proc/mounts",
              "rootfs / ext4 rw 0 0\ntmpfs /run tmpfs rw 0 0\n"
              "/dev/mmcblk0p1 /data ext4 rw 0 0\nproc /proc proc rw 0 0\n");
    test::put(d / "proc/swaps",
              "Filename\tType\tSize\tUsed\tPriority\n/dev/zram0\tpartition\t1024\t256\t5\n");
    test::put(d / "sys-block-usage/_", "1000000 400000\n");
    test::put(d / "sys/class/thermal/thermal_zone0/temp", "55000\n");
    test::put(d / "sys/class/net/eth0/statistics/rx_bytes", "1024\n");
    test::put(d / "sys/class/net/eth0/statistics/tx_bytes", "2048\n");
}
}  // namespace

TEST(Monitoring, ReadsVitals) {
    TempDir d;
    fake_proc(d);
    const auto v = wc::read_vitals(d.sysroot());
    EXPECT_DOUBLE_EQ(v.load[0], 0.10);
    EXPECT_DOUBLE_EQ(v.load[2], 0.30);
    EXPECT_EQ(v.mem_total_kb, 1024000u);
    EXPECT_EQ(v.mem_available_kb, 512000u);
    EXPECT_EQ(v.uptime_secs, 12345u);
    ASSERT_EQ(v.temperatures.size(), 1u);
    EXPECT_EQ(v.temperatures[0].temp_millideg_c, 55000);
    ASSERT_EQ(v.net.size(), 1u);
    EXPECT_EQ(v.net[0].rx_bytes, 1024u);
    EXPECT_EQ(v.net[0].tx_bytes, 2048u);
    ASSERT_EQ(v.mounts.size(), 3u);
    EXPECT_TRUE(v.mounts[2].physical);
    EXPECT_EQ(v.swap_total_bytes, 1024u * 1024);
    EXPECT_EQ(v.swap_free_bytes, 768u * 1024);
    EXPECT_FALSE(v.boot_count);
    EXPECT_FALSE(v.last_boot_reason);
    test::put(d.sysroot().webconfig_dir() / "last-boot-reason", "watchdog\n");
    EXPECT_EQ(wc::read_vitals(d.sysroot()).last_boot_reason, "watchdog");
}
TEST(Monitoring, HwmonAndThrottle) {
    TempDir d;
    fake_proc(d);
    test::put(d / "sys/class/hwmon/hwmon0/name", "mock_thlm\n");
    test::put(d / "sys/class/hwmon/hwmon0/temp1_input", "47000\n");
    test::put(d / "sys/class/hwmon/hwmon0/temp2_input", "52000\n");
    test::put(d / "sys/class/thermal/thermal_zone0/cdev0/cur_state", "3\n");
    auto v = wc::read_vitals(d.sysroot());
    int hwmon = 0;
    bool hot = false;
    bool throttled = false;
    for (const auto& z : v.temperatures) {
        if (z.zone.rfind("hwmon0:mock_thlm:", 0) == 0) ++hwmon;
        hot = hot || z.temp_millideg_c == 52000;
        if (z.zone == "thermal_zone0") throttled = z.throttled;
    }
    EXPECT_EQ(hwmon, 2);
    EXPECT_TRUE(hot);
    EXPECT_TRUE(throttled);
    test::put(d / "sys/class/thermal/thermal_zone0/cdev0/cur_state", "0\n");
    for (const auto& z : wc::read_vitals(d.sysroot()).temperatures)
        EXPECT_FALSE(z.throttled);
}
TEST(Monitoring, EmmcWear) {
    TempDir d;
    test::put(d / "fake-extcsd/mmcblk0", "8\n");
    EXPECT_EQ(wc::read_emmc_wear(d.sysroot(), "mmcblk0"), 8);
    EXPECT_FALSE(wc::read_emmc_wear(d.sysroot(), "mmcblk9"));
    EXPECT_EQ(wc::parse_extcsd_life_time(
                  "Extended CSD rev 1.7 (MMC 5.0)\n"
                  "life time A [EXT_CSD_DEVICE_LIFE_TIME_EST_TYP_A]: 0x02\n"
                  "life time B [EXT_CSD_DEVICE_LIFE_TIME_EST_TYP_B]: 0x04\n"
                  "Pre EOL information [EXT_CSD_PRE_EOL_INFO]: 0x01\n"),
              4);
    EXPECT_FALSE(wc::parse_extcsd_life_time("Extended CSD rev 1.7 (MMC 5.0)\n"));
}
TEST(Monitoring, CertExpiries) {
    const auto out = wc::cert_expiries({{"far", "ca", "x", "2026-12-31"},
                                        {"near", "client", "x", "2026-01-20T12:00:00Z"},
                                        {"past", "ca", "x", "2025-12-01"},
                                        {"bad", "ca", "x", "not-a-date"},
                                        {"slashes", "ca", "x", "2026/08/23"}},
                                       1767225600);
    ASSERT_EQ(out.size(), 3u);
    EXPECT_EQ(out[0].days_until_expiry, 364);
    EXPECT_EQ(out[1].days_until_expiry, 19);
    EXPECT_LT(out[2].days_until_expiry, 0);
}
