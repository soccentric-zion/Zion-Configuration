// Helpers behind the daemon: dispatch, parsers, TLS, throttle, redirects.
#include <gtest/gtest.h>

#include <atomic>
#include <set>
#include <thread>

#include <openssl/pem.h>
#include <openssl/x509v3.h>

#include "harness.h"
#include "jobs.h"
#include "tls.h"

using test::has;
using wc::Json;
namespace io = wcd::api::io;

namespace {
wc::AlertEvent event() { return {"t=60", "disk-full", wc::AlertState::Fired, 94.0}; }
wc::AlertRule rule(std::vector<std::string> actions) {
    return {"disk-full", true, "disk.pct", ">", 90.0, 60, std::move(actions)};
}
bool contains(const std::vector<std::string>& v, const std::string& s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}
}  // namespace

TEST(Dispatch, PayloadCarriesEventAndRule) {
    const Json v = wc::parse_json(wcd::event_payload(event(), rule({"webhook"})));
    EXPECT_EQ(v["rule_id"], "disk-full");
    EXPECT_EQ(v["state"], "fired");
    EXPECT_EQ(v["value"], 94.0);
    EXPECT_EQ(v["metric"], "disk.pct");
    EXPECT_EQ(v["threshold"], 90.0);
}

TEST(Dispatch, WebhookAndMqttArguments) {
    const auto web = wcd::webhook_args("https://hook.example/x", "/tmp/p.json");
    for (const char* a : {"-X", "POST", "@/tmp/p.json", "https://hook.example/x"})
        EXPECT_TRUE(contains(web, a)) << a;
    EXPECT_EQ(wcd::mqtt_topic("soccentric/events", "disk-full"), "soccentric/events/disk-full");
    EXPECT_EQ(wcd::mqtt_topic("soccentric/events/", "disk-full"), "soccentric/events/disk-full");

    wc::MqttConfig cfg;
    EXPECT_TRUE(wcd::mqtt_args(cfg, "t", "/p").empty());
    cfg.host = "broker.local";
    cfg.port = 8883;
    cfg.tls = true;
    cfg.username = "user";
    cfg.password = "pass";
    const auto args = wcd::mqtt_args(cfg, "soccentric/events/disk-full", "/p.json");
    for (const char* a :
         {"-h", "broker.local", "8883", "--cafile", "-u", "user", "-P", "pass", "@/p.json"})
        EXPECT_TRUE(contains(args, a)) << a;
}

TEST(Dispatch, DoesNothingOffALiveRoot) {
    test::TempDir dir;
    wc::AlertsConfig alerts;
    alerts.enabled = true;
    alerts.webhooks = {"https://hook.example/x"};
    alerts.mqtt_event_topic = "soccentric/events";
    wc::MqttConfig mqtt;
    mqtt.enabled = true;
    mqtt.host = "broker.local";
    wcd::dispatch_event(dir.sysroot(), alerts, mqtt, rule({"webhook", "mqtt"}), event());
    wcd::dispatch_event(dir.sysroot(), alerts, mqtt, rule({"ui"}), event());
    EXPECT_FALSE(wc::fs::exists(dir.sysroot().webconfig_dir() / "alert-out"));
}

TEST(IoParsers, Lsusb) {
    const Json d = io::parse_lsusb(
        "Bus 001 Device 004: ID 0b1f:03ee Insyde Software Corp. RNDIS/Ethernet Gadget\n");
    ASSERT_EQ(d.size(), 1u);
    EXPECT_EQ(d[0]["bus"], "001");
    EXPECT_EQ(d[0]["device"], "004");
    EXPECT_EQ(d[0]["vendor_id"], "0b1f");
    EXPECT_EQ(d[0]["product_id"], "03ee");
    EXPECT_EQ(d[0]["description"], "Insyde Software Corp. RNDIS/Ethernet Gadget");
}

TEST(IoParsers, LspciAndMalformedLines) {
    const Json d = io::parse_lspci(
        "0000:00:01.0 Host bridge [0600]: Advanced Micro Devices, Inc. [AMD] Device "
        "[1022:14da] (rev 01)\n");
    ASSERT_EQ(d.size(), 1u);
    EXPECT_EQ(d[0]["address"], "0000:00:01.0");
    EXPECT_EQ(d[0]["class"], "Host bridge");
    EXPECT_EQ(d[0]["vendor_id"], "1022");
    EXPECT_EQ(d[0]["product_id"], "14da");
    EXPECT_EQ(d[0]["revision"], "01");
    EXPECT_TRUE(io::parse_lsusb("not a usb line\nBus 001 Device 002: ID invalid nope\n").empty());
    EXPECT_TRUE(io::parse_lspci("not a pci line\n0000:00:00.0 Host bridge [0600]: Unknown Device\n")
                    .empty());
}

TEST(IoParsers, I2cSpiGpio) {
    const Json d = io::parse_i2cdetect(
        1,
        "     0 1 2 3 4 5 6 7 8 9 a b c d e f\n00: -- -- 03 UU -- -- -- -- -- -- -- -- -- "
        "-- -- --\n");
    ASSERT_GE(d.size(), 2u);
    EXPECT_EQ(d[0]["address"], "0x02");
    EXPECT_EQ(d[0]["status"], "responding");
    EXPECT_EQ(d[1]["address"], "0x03");
    EXPECT_EQ(d[1]["status"], "in-use");
    EXPECT_EQ(io::parse_spidev_name("spidev0.1"), std::make_pair(0u, 1u));
    EXPECT_FALSE(io::parse_spidev_name("spi0.0"));
    const auto gpio = io::parse_gpio_device("gpiochip1 line 7");
    ASSERT_TRUE(gpio);
    EXPECT_EQ(gpio->first, "gpiochip1");
    EXPECT_EQ(gpio->second, "7");
    EXPECT_FALSE(io::parse_gpio_device("gpiochip1"));
    EXPECT_FALSE(io::parse_gpio_device("gpiochip1 offset 7"));
    EXPECT_FALSE(io::parse_gpio_device(""));
}

TEST(Network, LiveStateTellsWirelessAndPhysicalLinks) {
    test::TempDir d;
    wc::make_dirs(d / "sys/class/net/end0/device");
    wc::make_dirs(d / "sys/class/net/wlan0/device");
    wc::make_dirs(d / "sys/class/net/wlan0/phy80211");
    wc::make_dirs(d / "sys/class/net/eth-vlan10");
    wc::make_dirs(d / "sys/class/net/lo");
    test::put(d / "sys/class/net/end0/operstate", "up\n");
    std::map<std::string, wc::Json> live;
    for (const auto& i : wcd::api::network::enumerate_live(d.sysroot())) live[i["name"]] = i;
    ASSERT_EQ(live.size(), 3u);
    EXPECT_EQ(live["end0"]["operstate"], "up");
    EXPECT_EQ(live["end0"]["wireless"], false);
    EXPECT_EQ(live["end0"]["physical"], true);
    EXPECT_EQ(live["wlan0"]["wireless"], true);
    EXPECT_EQ(live["eth-vlan10"]["physical"], false);
}

TEST(Network, DefaultGatewayFromTheRouteTable) {
    const std::string head = "Iface Destination Gateway Flags RefCnt Use Metric Mask MTU\n";
    const std::string subnet = "end0\t0001A8C0\t00000000\t0001\t0\t0\t100\t00FFFFFF\t0\t0\t0\n";
    const std::string route = "end0\t00000000\t0101A8C0\t0003\t0\t0\t100\t00000000\t0\t0\t0\n";
    EXPECT_EQ(wcd::api::network::parse_default_gateway(head + subnet + route), "192.168.1.1");
    EXPECT_FALSE(wcd::api::network::parse_default_gateway(head + subnet));
    EXPECT_FALSE(wcd::api::network::parse_default_gateway(""));
}

TEST(Time, NowIsoIsRfc3339Utc) {
    const std::string ts = wcd::now_iso();
    ASSERT_EQ(ts.size(), 20u) << ts;
    EXPECT_EQ(ts[4], '-');
    EXPECT_EQ(ts[7], '-');
    EXPECT_EQ(ts[10], 'T');
    EXPECT_EQ(ts[13], ':');
    EXPECT_EQ(ts[16], ':');
    EXPECT_EQ(ts.back(), 'Z');
}

TEST(Throttle, LocksAtThresholdPerUserAndClearsOnSuccess) {
    wcd::LoginThrottle t;
    int allowed = 0;
    while (allowed < 1000 && t.begin_attempt("alice")) ++allowed;
    EXPECT_GT(allowed, 1);
    EXPECT_FALSE(t.begin_attempt("alice"));
    EXPECT_TRUE(t.begin_attempt("bob"));
    t.record_success("alice");
    EXPECT_TRUE(t.begin_attempt("alice"));
}

TEST(Throttle, ConcurrentAttemptsCannotRacePastLockout) {
    wcd::LoginThrottle serial;
    int threshold = 0;
    while (threshold < 1000 && serial.begin_attempt("alice")) ++threshold;

    wcd::LoginThrottle t;
    std::atomic<int> allowed{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < threshold * 3; ++i)
        threads.emplace_back([&] {
            if (t.begin_attempt("alice")) ++allowed;
        });
    for (auto& th : threads) th.join();
    EXPECT_EQ(allowed.load(), threshold);
}

TEST(Throttle, TrackedNamesAreBoundedOldestFirst) {
    wcd::LoginThrottle t;
    int threshold = 0;
    while (threshold < 1000 && t.begin_attempt("victim")) ++threshold;
    // Enough other names push the oldest entry (and its lockout) out.
    for (int i = 0; i < 20000; ++i) t.begin_attempt("user-" + std::to_string(i));
    EXPECT_TRUE(t.begin_attempt("victim"));
}

TEST(Server, HttpsRedirectLocation) {
    const auto to = [](const std::string& host, const std::string& path) {
        return wcd::https_redirect_location(host, path, 8443, "192.0.2.7");
    };
    EXPECT_EQ(to("device.local:8080", "/api/v1/system"), "https://device.local:8443/api/v1/system");
    EXPECT_EQ(to("10.0.0.5:8080", "/"), "https://10.0.0.5:8443/");
    EXPECT_EQ(to("device.local", "/logs?unit=webconfig&limit=50"),
              "https://device.local:8443/logs?unit=webconfig&limit=50");
    EXPECT_EQ(to("[fd00::1]", "/"), "https://[fd00::1]:8443/");
    EXPECT_EQ(to("[fd00::1]:80", "/"), "https://[fd00::1]:8443/");
}

TEST(Server, RedirectIgnoresUnsafeHostAndPath) {
    const auto to = [](const std::string& host, const std::string& path = "/") {
        return wcd::https_redirect_location(host, path, 8443, "192.0.2.7");
    };
    for (const char* host :
         {"", ":80", "a@evil.example", "user:pw@evil.example", "evil.example/x", "evil.example#",
          "evil.example?", "a b", "a\r\nset-cookie: id=1", "[evil.example]", "[::1", "::1",
          "device:80:80", "device:80x", "\"><script>", "device%2eevil"})
        EXPECT_EQ(to(host), "https://192.0.2.7:8443/") << host;
    EXPECT_EQ(to(std::string(254, 'a')), "https://192.0.2.7:8443/");
    EXPECT_EQ(to("device", "@evil.example/"), "https://device:8443/");
    EXPECT_EQ(to("device", "http://evil.example/"), "https://device:8443/");
    EXPECT_EQ(to("device", ""), "https://device:8443/");
    EXPECT_EQ(wcd::https_redirect_location("", "/", 8443, "fd00::1"), "https://[fd00::1]:8443/");
}

TEST(Sse, ParsesJournalFollowOutput) {
    const auto [lines, cursor] = wcd::parse_journal_follow(
        "{\"MESSAGE\":\"hello\",\"__CURSOR\":\"s=abc\"}\n"
        "{\"MESSAGE\":\"world\",\"__CURSOR\":\"s=def\"}\n-- cursor: s=def\n");
    ASSERT_EQ(lines.size(), 2u);
    EXPECT_TRUE(has(lines[0], "hello"));
    EXPECT_EQ(cursor, "s=def");
    const auto empty = wcd::parse_journal_follow("");
    EXPECT_TRUE(empty.first.empty());
    EXPECT_FALSE(empty.second);
    const auto only = wcd::parse_journal_follow("-- cursor: s=def\n");
    EXPECT_TRUE(only.first.empty());
    EXPECT_EQ(only.second, "s=def");
}

TEST(Tls, SelfSignedOnFirstBootOnly) {
    test::TempDir d;
    wcd::ensure_self_signed(d / "cert.pem", d / "key.pem", "zion-01");
    const std::string cert = test::slurp(d / "cert.pem");
    const std::string key = test::slurp(d / "key.pem");
    wcd::ensure_self_signed(d / "cert.pem", d / "key.pem", "zion-01");
    EXPECT_EQ(test::slurp(d / "cert.pem"), cert) << "existing cert must not be overwritten";
    EXPECT_NO_THROW(wcd::check_identity(cert, key));
    EXPECT_THROW(wcd::check_identity(key, key), wcd::TlsError);
    EXPECT_NO_THROW(wcd::check_pem_certificates(cert));
    EXPECT_THROW(wcd::check_pem_certificates(key), wcd::TlsError);
    EXPECT_THROW(wcd::check_pem_certificates("not a pem at all"), wcd::TlsError);

    wcd::ensure_self_signed(d / "b.pem", d / "b.key", "");
    EXPECT_THROW(wcd::check_identity(cert, test::slurp(d / "b.key")), wcd::TlsError);
}

namespace {

struct Pair {
    test::TempDir dir;
    wc::fs::path cert = dir / "cert.pem";
    wc::fs::path key = dir / "key.pem";
    bool ensure(const wcd::Clock& clock) {
        return wcd::ensure_self_signed(cert, key, "zion-01", clock);
    }
    std::unique_ptr<X509, void (*)(X509*)> x509() const {
        const std::string pem = test::slurp(cert);
        BIO* b = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
        std::unique_ptr<X509, void (*)(X509*)> c(PEM_read_bio_X509(b, nullptr, nullptr, nullptr),
                                                 X509_free);
        BIO_free(b);
        return c;
    }
    bool valid_at(std::int64_t t) const {
        const auto c = x509();
        std::time_t when = static_cast<std::time_t>(t);
        return X509_cmp_time(X509_get0_notBefore(c.get()), &when) < 0 &&
               X509_cmp_time(X509_get0_notAfter(c.get()), &when) > 0;
    }
};

constexpr std::int64_t kDay = 24 * 3600;
constexpr std::int64_t kYear = 365 * kDay;

}  // namespace

TEST(Tls, SelfSignedHasUsualLifetimeNamesAndUsage) {
    Pair p;
    ASSERT_TRUE(p.ensure({wcd::build_epoch() + kDay, true}));
    const auto c = p.x509();
    int days = 0, seconds = 0;
    ASSERT_EQ(
        ASN1_TIME_diff(&days, &seconds, X509_get0_notBefore(c.get()), X509_get0_notAfter(c.get())),
        1);
    EXPECT_LE(days, 825);
    EXPECT_GE(days, 397);
    for (const char* name : {"zion-01", "zion-01.local", "localhost"})
        EXPECT_EQ(X509_check_host(c.get(), name, 0, 0, nullptr), 1) << name;
    EXPECT_EQ(X509_check_ip_asc(c.get(), "127.0.0.1", 0), 1);
    EXPECT_EQ(X509_check_ip_asc(c.get(), "::1", 0), 1);
    EXPECT_NE(X509_check_host(c.get(), "evil.example", 0, 0, nullptr), 1);
    EXPECT_EQ(X509_check_purpose(c.get(), X509_PURPOSE_SSL_SERVER, 0), 1);
    for (const auto& f : {p.cert, p.key})
        EXPECT_EQ(wc::fs::status(f).permissions(),
                  wc::fs::perms::owner_read | wc::fs::perms::owner_write);
}

TEST(Tls, WrongClockStillGivesAValidCertificate) {
    const std::int64_t built = wcd::build_epoch();
    // No RTC battery: the epoch, or a garbage date far ahead.
    for (const std::int64_t wrong : {std::int64_t{0}, built - 5 * kYear, built + 60 * kYear}) {
        Pair p;
        ASSERT_TRUE(p.ensure({wrong, false}));
        EXPECT_TRUE(p.valid_at(built + 60)) << wrong;
        EXPECT_TRUE(p.valid_at(built + 2 * kYear)) << wrong;
        const std::string key = test::slurp(p.key);

        // The clock is set, long after the image was built.
        const std::int64_t real = built + 3 * kYear;
        EXPECT_TRUE(p.ensure({real, true}));
        EXPECT_TRUE(p.valid_at(real));
        EXPECT_EQ(test::slurp(p.key), key) << "renewal keeps the key";
        const std::string cert = test::slurp(p.cert);

        // A restart brings the wrong clock back; the good certificate stays.
        EXPECT_FALSE(p.ensure({0, false}));
        EXPECT_FALSE(p.ensure({real + kDay, true}));
        EXPECT_EQ(test::slurp(p.cert), cert);
    }
}

TEST(Tls, MadeTooFarAheadIsReplacedOnceTheClockIsSet) {
    Pair p;
    const std::int64_t built = wcd::build_epoch();
    ASSERT_TRUE(p.ensure({built + 5 * kYear, false}));
    EXPECT_FALSE(p.ensure({built + kDay, false})) << "an unsynchronised clock proves nothing";
    EXPECT_TRUE(p.ensure({built + kDay, true}));
    EXPECT_TRUE(p.valid_at(built + kDay));
}

TEST(Tls, UploadedCertificateIsNeverRenewed) {
    Pair own, uploaded;
    ASSERT_TRUE(own.ensure({wcd::build_epoch(), true}));
    // Any certificate without our organisation counts as uploaded.
    auto cert = own.x509();
    X509_NAME* name = X509_NAME_new();
    X509_set_subject_name(cert.get(), name);
    X509_NAME_free(name);
    BIO* b = BIO_new(BIO_s_mem());
    PEM_write_bio_X509(b, cert.get());
    char* data = nullptr;
    const long n = BIO_get_mem_data(b, &data);
    test::put(uploaded.cert, std::string(data, static_cast<std::size_t>(n)));
    BIO_free(b);
    test::put(uploaded.key, test::slurp(own.key));
    EXPECT_FALSE(uploaded.ensure({wcd::build_epoch() + 20 * kYear, true}));
}

TEST(Tls, DamagedPairIsReplacedAndInterruptedUploadFinished) {
    Pair p, next;
    ASSERT_TRUE(p.ensure({wcd::build_epoch(), true}));
    test::put(p.key, "");  // power cut
    EXPECT_TRUE(p.ensure({wcd::build_epoch(), true}));
    EXPECT_NO_THROW(wcd::check_identity(test::slurp(p.cert), test::slurp(p.key)));

    ASSERT_TRUE(next.ensure({wcd::build_epoch(), true}));
    test::put(p.key, test::slurp(next.key));
    test::put(p.dir / "cert.pem.new", test::slurp(next.cert));
    EXPECT_TRUE(p.ensure({wcd::build_epoch(), true}));
    EXPECT_EQ(test::slurp(p.cert), test::slurp(next.cert));
}

TEST(Tls, CsrReturnsPemPair) {
    const auto [csr, key] = wcd::generate_csr("zion-01");
    EXPECT_TRUE(has(csr, "BEGIN CERTIFICATE REQUEST"));
    EXPECT_TRUE(has(key, "BEGIN PRIVATE KEY"));
}
