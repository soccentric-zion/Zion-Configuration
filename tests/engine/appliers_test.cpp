#include <gtest/gtest.h>

#include "support.h"
#include "wc/appliers.h"

using test::has;
using test::slurp;
using test::TempDir;
using wc::Config;

namespace {
const wc::Sysroot kNever("/tmp/never");

bool valid(const wc::Applier& a, const Config& c) {
    try {
        a.validate(kNever, c);
        return true;
    } catch (const wc::ApplyError&) {
        return false;
    }
}
std::string why(const wc::Applier& a, const Config& c) {
    try {
        a.validate(kNever, c);
        return "";
    } catch (const wc::ApplyError& e) {
        return e.what();
    }
}
}  // namespace

// ---- access point
namespace {
Config ap_config(bool enabled) {
    Config c;
    c.network.ap_mode = {enabled, "no-config", "SoCcentric-Setup", "change-me-now"};
    return c;
}
}  // namespace

TEST(Ap, Validation) {
    const wc::ApApplier a{wc::WifiRadio{}};
    auto c = ap_config(true);
    c.network.ap_mode.passphrase = "short";
    EXPECT_FALSE(valid(a, c));
    c = ap_config(true);
    c.network.ap_mode.trigger = "magic";
    EXPECT_FALSE(valid(a, c));
}
TEST(Ap, EnableDisableAndRollback) {
    TempDir d;
    const wc::ApApplier a{wc::WifiRadio{}};
    const auto hostapd = d / "etc/hostapd/hostapd.conf";
    const auto dnsmasq = d / "etc/dnsmasq.d/webconfig-ap.conf";
    const auto net = d / "etc/systemd/network/20-ap.network";
    a.apply(d.sysroot(), ap_config(true));
    EXPECT_TRUE(has(slurp(hostapd), "interface=wlan0"));
    EXPECT_TRUE(has(slurp(hostapd), "ssid=SoCcentric-Setup"));
    EXPECT_TRUE(has(slurp(hostapd), "wpa_passphrase=change-me-now"));
    EXPECT_TRUE(has(slurp(dnsmasq), "dhcp-range=192.168.4.10,192.168.4.50"));
    EXPECT_TRUE(has(slurp(net), "Address=192.168.4.1/24"));
    EXPECT_TRUE(has(slurp(net), "DHCPServer=yes"));
    a.apply(d.sysroot(), ap_config(false));
    EXPECT_FALSE(wc::fs::exists(hostapd) || wc::fs::exists(dnsmasq) || wc::fs::exists(net));
    TempDir fresh;
    const wc::ApApplier b{wc::WifiRadio{}};
    b.apply(fresh.sysroot(), ap_config(true));
    b.rollback(fresh.sysroot());
    EXPECT_FALSE(wc::fs::exists(fresh / "etc/hostapd/hostapd.conf"));
}
TEST(Ap, ManifestRadioOverridesDefaults) {
    TempDir d;
    const wc::ApApplier a{wc::WifiRadio{"wlan1", "a", 36}};
    a.apply(d.sysroot(), ap_config(true));
    const auto h = slurp(d / "etc/hostapd/hostapd.conf");
    EXPECT_TRUE(has(h, "interface=wlan1") && has(h, "hw_mode=a") && has(h, "channel=36"));
    EXPECT_FALSE(has(h, "interface=wlan0"));
    EXPECT_TRUE(has(slurp(d / "etc/dnsmasq.d/webconfig-ap.conf"), "interface=wlan1"));
    EXPECT_TRUE(has(slurp(d / "etc/systemd/network/20-ap.network"), "Name=wlan1"));
}

// ---- CAN
namespace {
wc::CanInterface can(std::uint32_t bitrate, bool fd, std::uint32_t data) {
    wc::CanInterface c;
    c.name = "can0";
    c.enabled = true;
    c.bitrate = bitrate;
    c.fd = fd;
    c.data_bitrate = data;
    c.restart_ms = 100;
    c.up_on_boot = true;
    return c;
}
Config can_config(bool subsystem, wc::CanInterface entry) {
    Config c;
    c.io.can_enabled = subsystem;
    c.io.can.push_back(std::move(entry));
    return c;
}
}  // namespace

TEST(Can, RendersUnits) {
    const auto fd = wc::render_can_unit(can(500000, true, 2000000));
    for (const char* s : {"bitrate 500000", "dbitrate 2000000", "fd on", "restart-ms 100",
                          "WantedBy=multi-user.target"})
        EXPECT_TRUE(has(fd, s)) << s;
    const auto classic = wc::render_can_unit(can(500000, false, 0));
    EXPECT_TRUE(has(classic, "bitrate 500000"));
    EXPECT_FALSE(has(classic, "dbitrate") || has(classic, "fd on"));
}
TEST(Can, Validation) {
    const wc::CanApplier a;
    EXPECT_FALSE(valid(a, can_config(true, can(0, false, 0))));
    EXPECT_FALSE(valid(a, can_config(true, can(500000, true, 0))));
}
TEST(Can, ApplyRollbackAndDisabled) {
    TempDir d;
    const wc::CanApplier a;
    const auto unit = d / "etc/systemd/system/can-can0.service";
    a.apply(d.sysroot(), can_config(true, can(500000, false, 0)));
    EXPECT_TRUE(wc::fs::exists(unit));
    a.rollback(d.sysroot());
    EXPECT_FALSE(wc::fs::exists(unit));
    a.apply(d.sysroot(), can_config(false, can(500000, false, 0)));
    EXPECT_FALSE(wc::fs::exists(unit));
    auto off = can(500000, false, 0);
    off.enabled = false;
    a.apply(d.sysroot(), can_config(true, off));
    EXPECT_FALSE(wc::fs::exists(unit));
}

// ---- firewall
namespace {
Config iface_config(const std::vector<std::string>& services) {
    Config c;
    wc::Interface i;
    i.name = "eth0";
    i.enabled = true;
    i.dhcp = true;
    i.open_services = services;
    c.network.interfaces.push_back(i);
    return c;
}
}  // namespace

TEST(Firewall, DefaultDenyKeepsUiOpen) {
    const auto r = wc::render_nftables(iface_config({}));
    EXPECT_TRUE(has(r, "policy drop"));
    EXPECT_TRUE(has(r, "tcp dport 443 accept"));
}
TEST(Firewall, PlainHttpPortFollowsEnvironment) {
    unsetenv("WEBCONFIG_PLAIN_HTTP");
    EXPECT_TRUE(has(wc::render_nftables(Config{}), "tcp dport 80 drop"));
    setenv("WEBCONFIG_PLAIN_HTTP", "1", 1);
    EXPECT_TRUE(has(wc::render_nftables(Config{}), "tcp dport 80 accept"));
    unsetenv("WEBCONFIG_PLAIN_HTTP");
}
TEST(Firewall, OpensServicesAndCustomPorts) {
    const auto r = wc::render_nftables(iface_config({"ssh", "mqtt"}));
    EXPECT_TRUE(has(r, "iifname \"eth0\" tcp dport 22 accept"));
    EXPECT_TRUE(has(r, "iifname \"eth0\" tcp dport 1883 accept"));
    Config c;
    c.network.firewall.default_open_ports = {{9000, "tcp"}};
    EXPECT_TRUE(has(wc::render_nftables(c), "tcp dport 9000 accept"));
}
TEST(Firewall, Validation) {
    const wc::FirewallApplier a;
    Config c;
    c.network.firewall.default_open_ports = {{9000, "icmp"}};
    EXPECT_FALSE(valid(a, c));
    EXPECT_FALSE(valid(a, iface_config({"no-such-svc"})));
    EXPECT_TRUE(wc::FirewallConfig{}.enabled);
}
TEST(Firewall, ApplyRollbackAndDisable) {
    TempDir d;
    const wc::FirewallApplier a;
    const auto file = d / "etc/nftables.d/webconfig.nft";
    auto c = iface_config({"ssh"});
    a.apply(d.sysroot(), c);
    EXPECT_TRUE(wc::fs::exists(file));
    a.rollback(d.sysroot());
    EXPECT_FALSE(wc::fs::exists(file));
    a.apply(d.sysroot(), c);
    c.network.firewall.enabled = false;
    a.apply(d.sysroot(), c);
    EXPECT_FALSE(wc::fs::exists(file));
}

// ---- GPIO
namespace {
wc::Peripheral gpio_peripheral(const std::string& id, const std::string& device) {
    wc::Peripheral p;
    p.id = id;
    p.device = device;
    p.human_name = id;
    p.kind = wc::IoKind::Gpio;
    return p;
}
Config gpio_config(const std::string& name, const std::string& direction, bool active_low,
                   std::optional<bool> initial, bool subsystem = true, bool enabled = true) {
    Config c;
    c.io.gpio_enabled = subsystem;
    wc::GpioPin p;
    p.name = name;
    p.enabled = enabled;
    p.direction = direction;
    p.active_low = active_low;
    p.initial_state = initial;
    c.io.gpio.push_back(p);
    return c;
}
const std::vector<wc::Peripheral> kLed = {gpio_peripheral("led0", "gpiochip1 line 7")};
}  // namespace

TEST(Gpio, Validation) {
    EXPECT_FALSE(valid(wc::GpioApplier{{}}, gpio_config("", "out", false, std::nullopt)));
    EXPECT_FALSE(
        valid(wc::GpioApplier{kLed}, gpio_config("led0", "sideways", false, std::nullopt)));
    EXPECT_FALSE(valid(wc::GpioApplier{{}}, gpio_config("led0", "out", false, true)));
}
TEST(Gpio, UnitDrivesPinAndRollsBack) {
    for (const bool active_low : {false, true}) {
        TempDir d;
        const wc::GpioApplier a{kLed};
        const auto unit = d / "etc/systemd/system/webconfig-gpio-led0.service";
        a.apply(d.sysroot(), gpio_config("led0", "out", active_low, true));
        EXPECT_TRUE(has(slurp(unit), "gpiochip1"));
        EXPECT_TRUE(has(slurp(unit), active_low ? "7=0" : "7=1")) << slurp(unit);
        a.rollback(d.sysroot());
        EXPECT_FALSE(wc::fs::exists(unit));
    }
}
TEST(Gpio, NoUnitForInputsOrDisabled) {
    TempDir d;
    const auto dir = d / "etc/systemd/system";
    wc::GpioApplier{{gpio_peripheral("btn0", "gpiochip1 line 3")}}.apply(
        d.sysroot(), gpio_config("btn0", "in", false, std::nullopt));
    const wc::GpioApplier a{kLed};
    a.apply(d.sysroot(), gpio_config("led0", "out", false, true, false));
    a.apply(d.sysroot(), gpio_config("led0", "out", false, true, true, false));
    EXPECT_FALSE(wc::fs::exists(dir / "webconfig-gpio-btn0.service"));
    EXPECT_FALSE(wc::fs::exists(dir / "webconfig-gpio-led0.service"));
}

// ---- hostname
TEST(Hostname, WritesAndRollsBack) {
    TempDir d;
    const wc::HostnameApplier a;
    Config c;
    c.system.hostname = "zion-07";
    a.apply(d.sysroot(), c);
    EXPECT_EQ(slurp(d / "etc/hostname"), "zion-07\n");
    a.rollback(d.sysroot());
    EXPECT_FALSE(wc::fs::exists(d / "etc/hostname"));
}
TEST(Hostname, Validation) {
    const wc::HostnameApplier a;
    Config c;
    for (const char* bad : {"-bad", "has space"}) {
        c.system.hostname = bad;
        EXPECT_FALSE(valid(a, c)) << bad;
    }
    c.system.hostname = "ok-host";
    EXPECT_TRUE(valid(a, c));
}

// ---- journald
namespace {
Config syslog_config(const std::string& host, std::uint16_t port, const std::string& protocol,
                     bool enabled) {
    Config c;
    c.logs.remote_syslog = wc::RemoteSyslog{enabled, host, port, protocol};
    return c;
}
}  // namespace

TEST(Journald, Render) {
    const auto r = wc::render_journald(Config{});
    EXPECT_TRUE(has(r, "Storage=volatile"));
    EXPECT_FALSE(has(r, "SystemMaxUse"));
    Config c;
    c.logs.storage = "persistent";
    c.logs.max_size_bytes = 128 * 1024 * 1024;
    c.logs.retention_days = 30;
    const auto p = wc::render_journald(c);
    for (const char* s : {"Storage=persistent", "SystemMaxUse=134217728",
                          "SystemMaxFileSize=134217728", "MaxRetentionSec=30d"})
        EXPECT_TRUE(has(p, s)) << s;
}
TEST(Journald, Validation) {
    const wc::JournaldApplier a;
    Config c;
    c.logs.storage = "ramdisk";
    EXPECT_FALSE(valid(a, c));
    EXPECT_FALSE(valid(a, syslog_config("logs.example", 514, "icmp", true)));
    EXPECT_FALSE(valid(a, syslog_config("logs; rm -rf /", 514, "tcp", true)));
    EXPECT_FALSE(valid(a, syslog_config("-e", 514, "tcp", true)));
}
TEST(Journald, Forwarder) {
    const auto tcp =
        wc::render_syslog_forwarder(syslog_config("logs.example.com", 514, "tcp", true));
    ASSERT_TRUE(tcp);
    EXPECT_TRUE(has(*tcp, "nc logs.example.com 514"));
    EXPECT_FALSE(has(*tcp, "nc -u"));
    const auto udp = wc::render_syslog_forwarder(syslog_config("10.0.0.5", 601, "udp", true));
    ASSERT_TRUE(udp);
    EXPECT_TRUE(has(*udp, "nc -u 10.0.0.5 601"));
    EXPECT_FALSE(wc::render_syslog_forwarder(syslog_config("logs.example", 514, "tcp", false)));
    EXPECT_FALSE(wc::render_syslog_forwarder(Config{}));
}
TEST(Journald, ApplyRemovesAndRestoresForwarder) {
    TempDir d;
    const wc::JournaldApplier a;
    const auto unit = d / "etc/systemd/system/webconfig-syslog-forward.service";
    auto c = syslog_config("logs.example", 514, "tcp", true);
    a.apply(d.sysroot(), c);
    EXPECT_TRUE(has(slurp(unit), "nc logs.example 514"));
    c.logs.remote_syslog->enabled = false;
    a.apply(d.sysroot(), c);
    EXPECT_FALSE(wc::fs::exists(unit));
    a.rollback(d.sysroot());
    EXPECT_TRUE(wc::fs::exists(unit));
}

// ---- networkd
namespace {
wc::Interface eth(const std::string& name, bool dhcp, const char* address = nullptr,
                  int prefix = -1, const char* gateway = nullptr) {
    wc::Interface i;
    i.name = name;
    i.enabled = true;
    i.dhcp = dhcp;
    if (address) i.address = address;
    if (prefix >= 0) i.prefix = static_cast<std::uint8_t>(prefix);
    if (gateway) i.gateway = gateway;
    return i;
}
Config net(std::vector<wc::Interface> list) {
    Config c;
    c.network.interfaces = std::move(list);
    return c;
}
std::string unit_for(const Config& c) {
    TempDir d;
    wc::NetworkdApplier{}.apply(d.sysroot(), c);
    return slurp(d / "etc/systemd/network/10-eth0.network");
}
}  // namespace

TEST(Networkd, RendersStaticMacAndDhcp) {
    const auto s = unit_for(net({eth("eth0", false, "192.168.1.10", 24, "192.168.1.1")}));
    for (const char* x :
         {"Name=eth0", "Address=192.168.1.10/24", "Gateway=192.168.1.1", "RequiredForOnline=yes"})
        EXPECT_TRUE(has(s, x)) << x;
    auto i = eth("eth0", true);
    i.mac_address = "AA:BB:CC:DD:EE:FF";
    const auto m = unit_for(net({i}));
    EXPECT_TRUE(has(m, "MACAddress=AA:BB:CC:DD:EE:FF"));
    EXPECT_TRUE(has(m, "DHCP=ipv4"));
}
TEST(Networkd, Validation) {
    const wc::NetworkdApplier a;
    auto bad_mac = eth("eth0", true);
    bad_mac.mac_address = "not-a-mac";
    EXPECT_TRUE(has(why(a, net({bad_mac})), "invalid MAC address"));
    EXPECT_TRUE(
        has(why(a, net({eth("eth0", false, "192.168.1.10", 24, "10.0.0.1")})), "not in subnet"));
    EXPECT_TRUE(has(why(a, net({eth("eth0", false, "192.168.1.10", 24),
                                eth("eth1", false, "192.168.1.10", 24)})),
                    "duplicate IP"));
    EXPECT_TRUE(has(why(a, net({eth("eth0", false, "192.168.1.10", 33)})), "> 32"));
    EXPECT_TRUE(has(why(a, net({eth("eth0", false, "fd00::10", 129)})), "> 128"));
    EXPECT_TRUE(valid(a, net({eth("eth0", false, "fd00:1:2:3::10", 64, "fd00:1:2:3::1")})));
    EXPECT_TRUE(valid(a, net({eth("eth0", false, "10.0.0.1", 8, "10.255.255.254")})));
    EXPECT_FALSE(valid(a, net({eth("eth0", false, "192.168.1.10", 24, "192.168.2.1")})));
    EXPECT_TRUE(valid(a, net({eth("eth0", false, "fd00::1", 64, "fd00::fffe")})));
    EXPECT_FALSE(valid(a, net({eth("eth0", false, "fd00::1", 64, "fd01::1")})));
    Config dns;
    dns.network.dns_servers = {"not-an-ip"};
    EXPECT_FALSE(valid(a, dns));
}
TEST(Networkd, StaticIsProvisionalAndRollsBack) {
    TempDir d;
    const wc::NetworkdApplier a;
    auto c = net({eth("eth0", false, "192.168.1.10", 24, "192.168.1.1")});
    c.network.confirm_window_secs = 30;
    const auto outcome = a.apply(d.sysroot(), c);
    EXPECT_TRUE(outcome.provisional);
    EXPECT_EQ(outcome.confirm_window_secs, 30u);
    const auto file = d / "etc/systemd/network/10-eth0.network";
    EXPECT_TRUE(wc::fs::exists(file));
    a.rollback(d.sysroot());
    EXPECT_FALSE(wc::fs::exists(file));
}
TEST(Networkd, DhcpIsCommittedAndWritesDns) {
    TempDir d;
    auto c = net({eth("eth0", true)});
    c.network.dns_servers = {"1.1.1.1", "2606:4700:4700::1111"};
    EXPECT_FALSE(wc::NetworkdApplier{}.apply(d.sysroot(), c).provisional);
    const auto dns = slurp(d / "etc/systemd/resolved.conf.d/webconfig.conf");
    EXPECT_TRUE(has(dns, "[Resolve]"));
    EXPECT_TRUE(has(dns, "DNS=1.1.1.1 2606:4700:4700::1111"));
}

// ---- serial
namespace {
wc::SerialPort port(const std::string& device, std::uint32_t baud, const std::string& owner,
                    const std::string& mode = "rs232", bool enabled = true) {
    wc::SerialPort p;
    p.device = device;
    p.enabled = enabled;
    p.baud = baud;
    p.mode = mode;
    p.owner = owner;
    return p;
}
Config serial(std::vector<wc::SerialPort> ports, bool subsystem = true) {
    Config c;
    c.io.serial_enabled = subsystem;
    c.io.serial = std::move(ports);
    return c;
}
}  // namespace

TEST(Serial, RenderAndValidation) {
    const auto u = wc::render_serial_unit(port("/dev/ttyTHS0", 115200, "customer"));
    EXPECT_TRUE(has(u, "stty -F /dev/ttyTHS0 115200"));
    EXPECT_TRUE(has(u, "WantedBy=multi-user.target"));
    const wc::SerialApplier a;
    EXPECT_FALSE(valid(a, serial({port("/dev/ttyTHS0", 0, "unassigned")})));
    EXPECT_FALSE(valid(a, serial({port("/dev/ttyTHS0", 115200, "unassigned", "ttl")})));
    EXPECT_FALSE(valid(a, serial({port("/dev/ttyTHS0", 115200, "debug")})));
    EXPECT_FALSE(valid(a, serial({port("/dev/ttyTHS0", 115200, "console"),
                                  port("/dev/ttyTHS0", 9600, "customer")})));
    EXPECT_TRUE(valid(a, serial({port("/dev/ttyS0", 9600, "unassigned", "")})));
}
TEST(Serial, ApplyRollbackAndDisabled) {
    TempDir d;
    const wc::SerialApplier a;
    const auto unit = d / "etc/systemd/system/webconfig-serial-ttyTHS0.service";
    const auto on = serial({port("/dev/ttyTHS0", 115200, "customer")});
    a.apply(d.sysroot(), on);
    EXPECT_TRUE(wc::fs::exists(unit));
    a.rollback(d.sysroot());
    EXPECT_FALSE(wc::fs::exists(unit));
    a.apply(d.sysroot(), serial({port("/dev/ttyTHS0", 115200, "console")}, false));
    EXPECT_FALSE(wc::fs::exists(unit));
    a.apply(d.sysroot(), on);
    a.apply(d.sysroot(), serial({port("/dev/ttyTHS0", 115200, "customer", "rs232", false)}));
    EXPECT_FALSE(wc::fs::exists(unit));
}

// ---- SSH
namespace {
Config keys(const std::string& text) {
    Config c;
    c.system.ssh.authorized_keys = text;
    return c;
}
}  // namespace

TEST(Ssh, Validation) {
    const wc::SshApplier a;
    EXPECT_FALSE(valid(a, keys("-----BEGIN OPENSSH PRIVATE KEY-----\n...")));
    EXPECT_FALSE(valid(a, keys("not-a-key")));
    EXPECT_TRUE(
        valid(a, keys("# admin laptop\nssh-ed25519 "
                      "AAAAC3NzaC1lZDI1NTE5AAAAIILd+yzrE8pXGzqE8pXGzqE8pXGzqE8pX "
                      "admin@laptop\nssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAAAgQ== ops@host\n")));
}
TEST(Ssh, WritesRemovesAndRollsBack) {
    TempDir d;
    const auto path = d / "root/.ssh/authorized_keys";
    const wc::SshApplier a;
    const auto c = keys("ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIILd+yzrE8pXGzq second");
    a.apply(d.sysroot(), c);
    EXPECT_TRUE(has(slurp(path), "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5"));
    a.apply(d.sysroot(), keys(""));
    EXPECT_FALSE(wc::fs::exists(path));
    test::put(path, "ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAAAgQ== first\n");
    a.apply(d.sysroot(), c);
    EXPECT_TRUE(has(slurp(path), "second"));
    a.rollback(d.sysroot());
    EXPECT_TRUE(has(slurp(path), "first"));
}

// ---- time
TEST(Time, Validation) {
    const wc::TimeApplier a;
    Config c;
    c.system.time.timezone = "Europe/Berlin";
    EXPECT_TRUE(valid(a, c));
    c.system.time.timezone = "../etc/passwd";
    EXPECT_FALSE(valid(a, c));

    c = {};
    c.system.time.ntp_enabled = true;
    c.system.time.manual_datetime = "2026-01-02 03:04:05";
    EXPECT_FALSE(valid(a, c));
    c.system.time.ntp_enabled = false;
    EXPECT_TRUE(valid(a, c));
    c.system.time.manual_datetime = "not a date";
    EXPECT_FALSE(valid(a, c));

    c = {};
    c.system.time.ntp_enabled = false;
    c.system.time.ptp_enabled = true;
    EXPECT_FALSE(valid(a, c)) << "PTP without interface";
    c.system.time.ptp_interface = "eth0";
    c.system.time.ntp_enabled = true;
    EXPECT_FALSE(valid(a, c)) << "NTP with PTP";

    c = {};
    c.system.time.ntp_enabled = false;
    c.system.time.gps_enabled = true;
    EXPECT_FALSE(valid(a, c)) << "GPS without device";
    c.system.time.gps_device = "/dev/ttyUSB0";
    c.system.time.ptp_enabled = true;
    c.system.time.ptp_interface = "eth0";
    EXPECT_FALSE(valid(a, c)) << "GPS with PTP";

    c = {};
    c.system.ntp_servers = {"server; rm -rf /"};
    EXPECT_FALSE(valid(a, c));
}
TEST(Time, NtpDropInWrittenAndRemoved) {
    TempDir d;
    const wc::TimeApplier a;
    const auto path = d / "etc/systemd/timesyncd.conf.d/webconfig.conf";
    Config c;
    c.system.time.ntp_enabled = true;
    c.system.ntp_servers = {"pool.ntp.org", "time.example.com"};
    a.apply(d.sysroot(), c);
    EXPECT_TRUE(has(slurp(path), "[Time]"));
    EXPECT_TRUE(has(slurp(path), "NTP=pool.ntp.org time.example.com"));
    c.system.ntp_servers.clear();
    a.apply(d.sysroot(), c);
    EXPECT_FALSE(wc::fs::exists(path));
}

// ---- Wi-Fi
TEST(Wifi, Render) {
    const auto out = wc::render_wpa_supplicant(
        {{"Home", "passphrase-8", 5, false}, {"Secret", "passphrase-8", 10, true}});
    EXPECT_LT(out.find("ssid=\"Secret\""), out.find("ssid=\"Home\""));
    EXPECT_TRUE(has(out, "priority=10") && has(out, "scan_ssid=1") &&
                has(out, "psk=\"passphrase-8\""));
    const auto open = wc::render_wpa_supplicant({{"OpenNet", std::nullopt, 1, false}});
    EXPECT_TRUE(has(open, "key_mgmt=NONE"));
    EXPECT_FALSE(has(open, "psk="));
    const std::string hex = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    const auto raw = wc::render_wpa_supplicant({{"Hex", hex, 1, false}});
    EXPECT_TRUE(has(raw, "psk=" + hex));
    EXPECT_FALSE(has(raw, "psk=\"" + hex + "\""));
}
TEST(Wifi, ValidationApplyAndRollback) {
    const wc::WifiApplier a;
    Config c;
    c.network.wifi = {{"", "passphrase-8", 1, false}};
    EXPECT_FALSE(valid(a, c));
    c.network.wifi = {{"Short", "short", 1, false}};
    EXPECT_FALSE(valid(a, c));
    c = {};
    c.network.regulatory_domain = "USA";
    EXPECT_FALSE(valid(a, c));
    c.network.regulatory_domain = "DE";
    EXPECT_TRUE(valid(a, c));
    TempDir d;
    c = {};
    c.network.wifi = {{"Home", "passphrase-8", 1, false}};
    a.apply(d.sysroot(), c);
    const auto file = d / "etc/wpa_supplicant/wpa_supplicant.conf";
    EXPECT_TRUE(has(slurp(file), "ssid=\"Home\""));
    a.rollback(d.sysroot());
    EXPECT_FALSE(wc::fs::exists(file));
}

// ---- WireGuard
namespace {
Config wg(const std::string& key, const std::string& ips,
          std::optional<std::string> endpoint = std::nullopt) {
    Config c;
    c.security.wireguard.enabled = true;
    c.security.wireguard.peers = {{key, ips, std::move(endpoint)}};
    return c;
}
}  // namespace

TEST(WireGuard, Render) {
    auto c = wg("PUBKEY1", "10.0.0.2/32");
    c.security.wireguard.port = 51820;
    const auto r = wc::render_wireguard(c, "SECRET");
    for (const char* s : {"PrivateKey = SECRET", "ListenPort = 51820", "PublicKey = PUBKEY1",
                          "AllowedIPs = 10.0.0.2/32"})
        EXPECT_TRUE(has(r, s)) << s;
}
TEST(WireGuard, Validation) {
    const wc::WireGuardApplier a;
    EXPECT_FALSE(valid(a, wg("", "10.0.0.2/32")));
    for (const char* ok : {"10.0.0.2/32", "10.0.0.0/24, 10.0.1.5/32", "fd00::/64"})
        EXPECT_TRUE(valid(a, wg("PUB1", ok))) << ok;
    for (const char* bad : {"10.0.0.2", "not-an-ip/32", "10.0.0.2/33", "10.0.0.2/32,", ""})
        EXPECT_FALSE(valid(a, wg("PUB1", bad))) << bad;
    for (const char* ok : {"vpn.example.com:51820", "203.0.113.5:51820", "[fd00::1]:51820"})
        EXPECT_TRUE(valid(a, wg("PUB1", "10.0.0.2/32", ok))) << ok;
    for (const char* bad : {"vpn.example.com", "vpn.example.com:0", "vpn.example.com:not-a-port",
                            "[not-ipv6]:51820", "vpn.example.com; rm -rf /:51820"})
        EXPECT_FALSE(valid(a, wg("PUB1", "10.0.0.2/32", bad))) << bad;
}
TEST(WireGuard, WritesConfigWithTestKeyOffRealRoot) {
    TempDir d;
    wc::WireGuardApplier{}.apply(d.sysroot(), wg("PUB1", "10.0.0.2/32"));
    EXPECT_TRUE(has(slurp(d / "etc/wireguard/wg0.conf"), "TEST-PRIVATE-KEY-DO-NOT-USE"));
    EXPECT_EQ(slurp(d.sysroot().webconfig_dir() / "wireguard.key"), "TEST-PRIVATE-KEY-DO-NOT-USE");
}
