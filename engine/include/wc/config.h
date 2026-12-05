// The root config tree. Member initializers are the value used when a whole
// section is absent; from_json supplies the per-field defaults used when the
// section is present but a field is missing. The two differ on purpose and
// match the original on-disk behaviour.
#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "wc/json_util.h"

namespace wc {

inline constexpr std::uint32_t kConfigSchemaVersion = 1;

using OptString = std::optional<std::string>;

struct TimeConfig {
    OptString timezone;
    bool ntp_enabled = false;
    bool ptp_enabled = false;
    OptString ptp_interface;
    std::optional<std::uint8_t> ptp_domain;
    bool gps_enabled = false;
    OptString gps_device;
    OptString gps_pps_device;
    OptString manual_datetime;
};

struct SshConfig {
    bool sshd_enabled = false;
    bool serial_getty_enabled = false;
    std::string authorized_keys;
};

struct SystemConfig {
    OptString hostname;
    OptString asset_tag;
    OptString hardware_revision;
    OptString serial_number;
    TimeConfig time;
    SshConfig ssh;
    std::vector<std::string> ntp_servers;
};

struct OpenPort {
    std::uint16_t port = 0;
    std::string protocol = "tcp";
};

struct Interface {
    std::string name;
    OptString mac_address;
    bool enabled = false;
    bool dhcp = false;
    OptString address;
    std::optional<std::uint8_t> prefix;
    OptString gateway;
    std::optional<std::uint32_t> mtu;
    std::vector<std::string> dns;
    std::vector<std::string> open_services;
    std::vector<OpenPort> open_ports;
};

struct WifiNetwork {
    std::string ssid;
    OptString psk;
    std::int32_t priority = 0;
    bool hidden = false;
};

struct FirewallConfig {
    bool enabled = true;
    std::vector<std::string> default_open;
    std::vector<OpenPort> default_open_ports;
};

struct ApMode {
    bool enabled = false;
    std::string trigger;
    std::string ssid;
    std::string passphrase;
};

struct NetworkConfig {
    std::vector<Interface> interfaces;
    std::vector<WifiNetwork> wifi;
    OptString regulatory_domain;
    std::vector<std::string> dns_servers;
    FirewallConfig firewall;
    std::uint64_t confirm_window_secs = 0;
    ApMode ap_mode;
    std::vector<Json> vlan;
    std::vector<Json> bridges;
    std::vector<Json> cellular;
    Json cellular_5g = nullptr;
};

struct MqttConfig {
    bool enabled = false;
    OptString host;
    std::optional<std::uint16_t> port;
    bool tls = false;
    OptString username;
    OptString password;
    OptString client_cert_id;
    OptString client_id;
    OptString base_topic;
};

struct ServicesConfig {
    MqttConfig mqtt;
    std::map<std::string, std::string> log_levels;
};

struct OtaConfig {
    bool enabled = false;
    OptString server_url;
    bool auto_apply = false;
    std::optional<Json> maintenance_window;
};

struct BackupConfig {
    bool enabled = false;
    OptString server_url;
    bool backup_enabled = false;
    bool restore_enabled = false;
};

struct UpdatesConfig {
    OtaConfig ota;
    BackupConfig backup;
    bool https_redirect = false;
};

struct TelemetryConfig {
    bool enabled = false;
    std::string server_url;
    std::string username;
    std::string password;
    std::uint64_t publish_interval_secs = 0;
    bool include_diagnostics = false;
};

struct MonitoringConfig {
    std::uint64_t poll_interval_secs = 0;
    TelemetryConfig telemetry;
};

struct RemoteSyslog {
    bool enabled = false;
    std::string host;
    std::uint16_t port = 0;
    std::string protocol;
};

struct LogsConfig {
    std::string storage;
    std::uint64_t max_size_bytes = 0;
    std::uint32_t retention_days = 0;
    std::optional<RemoteSyslog> remote_syslog;
};

struct AlertRule {
    std::string id;
    bool enabled = false;
    std::string metric;
    std::string comparison;
    double threshold = 0.0;
    std::uint64_t duration_secs = 0;
    std::vector<std::string> actions;
};

struct AlertsConfig {
    bool enabled = true;
    std::vector<AlertRule> rules;
    std::vector<std::string> webhooks;
    OptString mqtt_event_topic;
};

struct WgPeer {
    std::string public_key;
    std::string allowed_ips;
    OptString endpoint;
};

struct WireGuardConfig {
    bool enabled = false;
    std::uint16_t port = 0;
    std::vector<WgPeer> peers;
};

struct CertMeta {
    std::string id;
    std::string kind;
    std::string subject;
    std::string not_after;
};

struct SecurityConfig {
    std::uint64_t session_idle_timeout_secs = 0;
    bool allow_plain_http = false;
    WireGuardConfig wireguard;
    std::vector<CertMeta> certificates;

    std::uint64_t idle_timeout_secs() const {
        return session_idle_timeout_secs == 0 ? 900 : session_idle_timeout_secs;
    }
};

struct SerialPort {
    std::string device;
    bool enabled = false;
    std::uint32_t baud = 0;
    std::string mode;
    std::string owner;
};

struct CanInterface {
    std::string name;
    bool enabled = false;
    std::uint32_t bitrate = 0;
    bool fd = false;
    std::uint32_t data_bitrate = 0;
    bool listen_only = false;
    std::uint32_t restart_ms = 0;
    bool up_on_boot = false;
};

struct GpioPin {
    std::string name;
    bool enabled = false;
    std::string direction;
    bool active_low = false;
    std::optional<bool> initial_state;
};

struct CameraConfig {
    std::string name;
    bool enabled = false;
};

struct McuConfig {
    std::string kind;
    bool enabled = false;
    OptString firmware_version;
    Json settings = Json::object();
};

struct AppLedConfig {
    bool enabled = false;
    OptString led;
    OptString service;
};

struct BoardLedConfig {
    bool enabled = false;
    OptString system_led;
    OptString os_led;
    OptString hardware_led;
    AppLedConfig app;
};

struct IoConfig {
    std::vector<SerialPort> serial;
    bool serial_enabled = false;
    std::vector<CanInterface> can;
    bool can_enabled = false;
    std::vector<GpioPin> gpio;
    bool gpio_enabled = false;
    std::vector<CameraConfig> cameras;
    bool cameras_enabled = false;
    std::optional<McuConfig> mcu;
    BoardLedConfig board_leds;
};

struct Config {
    SystemConfig system;
    NetworkConfig network;
    ServicesConfig services;
    UpdatesConfig updates;
    MonitoringConfig monitoring;
    LogsConfig logs;
    AlertsConfig alerts;
    SecurityConfig security;
    IoConfig io;
    Json app_settings = Json::object();
};

#define WC_JSON(T)                     \
    void to_json(Json& j, const T& v); \
    void from_json(const Json& j, T& v);
WC_JSON(TimeConfig)
WC_JSON(SshConfig)
WC_JSON(SystemConfig)
WC_JSON(OpenPort)
WC_JSON(Interface)
WC_JSON(WifiNetwork)
WC_JSON(FirewallConfig)
WC_JSON(ApMode)
WC_JSON(NetworkConfig)
WC_JSON(MqttConfig)
WC_JSON(ServicesConfig)
WC_JSON(OtaConfig)
WC_JSON(BackupConfig)
WC_JSON(UpdatesConfig)
WC_JSON(TelemetryConfig)
WC_JSON(MonitoringConfig)
WC_JSON(RemoteSyslog)
WC_JSON(LogsConfig)
WC_JSON(AlertRule)
WC_JSON(AlertsConfig)
WC_JSON(WgPeer)
WC_JSON(WireGuardConfig)
WC_JSON(CertMeta)
WC_JSON(SecurityConfig)
WC_JSON(SerialPort)
WC_JSON(CanInterface)
WC_JSON(GpioPin)
WC_JSON(CameraConfig)
WC_JSON(McuConfig)
WC_JSON(AppLedConfig)
WC_JSON(BoardLedConfig)
WC_JSON(IoConfig)
WC_JSON(Config)
#undef WC_JSON

}  // namespace wc
