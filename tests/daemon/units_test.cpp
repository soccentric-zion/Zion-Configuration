// Helpers behind the daemon: dispatch, parsers, TLS, throttle, redirects.
#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <set>
#include <thread>

#include <openssl/pem.h>
#include <openssl/x509v3.h>

#include "harness.h"
#include "jobs.h"
#include "tls.h"
#include "wc/process.h"

using test::has;
using wc::Json;
namespace io = wcd::api::io;

namespace {
wc::AlertEvent event() { return {"t=60", "disk-full", wc::AlertState::Fired, 94.0}; }
wc::AlertRule rule(std::vector<std::string> actions) {
    return {"disk-full", true, "disk.pct", ">", 90.0, 60, std::move(actions)};
}

// Answers one HTTP request on a local port. While the client waits, looks for
// `needle` in the command lines of all processes.
class OneShotServer {
public:
    OneShotServer(std::string reply, std::string needle)
        : reply_(std::move(reply)), needle_(std::move(needle)) {
        fd_ = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t size = sizeof addr;
        bind(fd_, reinterpret_cast<sockaddr*>(&addr), size);
        listen(fd_, 1);
        getsockname(fd_, reinterpret_cast<sockaddr*>(&addr), &size);
        port_ = ntohs(addr.sin_port);
        thread_ = std::thread([this] { serve(); });
    }
    ~OneShotServer() {
        wait();
        close(fd_);
    }
    std::string url(const std::string& path) const {
        return "http://127.0.0.1:" + std::to_string(port_) + path;
    }
    std::string wait() {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
        return seen_;
    }
    bool contacted() { return !wait().empty(); }
    bool on_a_command_line() const { return exposed_; }

private:
    void serve() {
        pollfd p{fd_, POLLIN, 0};
        while (poll(&p, 1, 100) == 0)
            if (stop_) return;
        const int client = accept(fd_, nullptr, nullptr);
        char buf[4096];
        while (true) {
            const auto end = seen_.find("\r\n\r\n");
            const auto length = seen_.find("Content-Length: ");
            if (end != std::string::npos &&
                (length == std::string::npos ||
                 seen_.size() >= end + 4 + std::stoul(seen_.substr(length + 16))))
                break;
            const auto n = read(client, buf, sizeof buf);
            if (n <= 0) break;
            seen_.append(buf, static_cast<std::size_t>(n));
        }
        for (const auto& e : wc::fs::directory_iterator("/proc")) {
            const auto line = wc::try_read_file(e.path() / "cmdline");
            exposed_ = exposed_ || (line && has(*line, needle_));
        }
        const std::string head =
            "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(reply_.size()) + "\r\n\r\n";
        for (const std::string& part : {head, reply_})
            EXPECT_EQ(write(client, part.data(), part.size()), static_cast<ssize_t>(part.size()));
        close(client);
    }
    std::string reply_, needle_, seen_;
    std::atomic<bool> stop_{false};
    bool exposed_ = false;
    int fd_ = -1;
    std::uint16_t port_ = 0;
    std::thread thread_;
};
}  // namespace

TEST(Dispatch, PayloadCarriesEventAndRule) {
    const Json v = wc::parse_json(wcd::event_payload(event(), rule({"webhook"})));
    EXPECT_EQ(v["rule_id"], "disk-full");
    EXPECT_EQ(v["state"], "fired");
    EXPECT_EQ(v["value"], 94.0);
    EXPECT_EQ(v["metric"], "disk.pct");
    EXPECT_EQ(v["threshold"], 90.0);
}

TEST(Dispatch, WebhookIsPostedWithoutItsUrlOnACommandLine) {
    OneShotServer server("{\"ok\":true}", "planted-token");
    const std::string payload = R"({"a":"quote \" and \\ and [x]{1,2}"})";
    EXPECT_EQ(
        wc::run_curl(server.url("/hook?key=planted-token\"[1-2]"), wcd::webhook_options(payload)),
        "{\"ok\":true}");
    const std::string seen = server.wait();
    EXPECT_TRUE(has(seen, "POST /hook?key=planted-token\"[1-2] ")) << seen;
    EXPECT_TRUE(has(seen, "Content-Type: application/json")) << seen;
    EXPECT_TRUE(has(seen, "\r\n\r\n" + payload)) << seen;
    EXPECT_FALSE(server.on_a_command_line());
}

TEST(Dispatch, OnlyWebAddressesAreFetched) {
    EXPECT_THROW(wc::run_curl("file:///etc/hostname"), wc::CommandError);
    EXPECT_THROW(wc::run_curl("http://127.0.0.1:1/\nurl = \"file:///etc/hostname\""),
                 wc::CommandError);
}

TEST(Dispatch, DoesNothingOffALiveRoot) {
    test::TempDir dir;
    OneShotServer server("", "");
    wc::AlertsConfig alerts;
    alerts.enabled = true;
    alerts.webhooks = {server.url("/x")};
    wcd::dispatch_event(dir.sysroot(), alerts, rule({"webhook"}), event());
    wcd::dispatch_event(dir.sysroot(), alerts, rule({"ui"}), event());
    EXPECT_FALSE(server.contacted());
}

TEST(Connectivity, ResolvesNamesInProcess) {
    EXPECT_FALSE(wcd::api::network::resolve_error("localhost"));
    const auto error = wcd::api::network::resolve_error("no-such-name.invalid");
    ASSERT_TRUE(error);
    EXPECT_TRUE(has(*error, "no-such-name.invalid: ")) << *error;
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
