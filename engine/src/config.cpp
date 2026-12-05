#include "wc/config.h"

namespace wc {

void to_json(Json& j, const TimeConfig& v) {
    j = Json::object();
    j["timezone"] = encode(v.timezone);
    j["ntp_enabled"] = encode(v.ntp_enabled);
    j["ptp_enabled"] = encode(v.ptp_enabled);
    j["ptp_interface"] = encode(v.ptp_interface);
    j["ptp_domain"] = encode(v.ptp_domain);
    j["gps_enabled"] = encode(v.gps_enabled);
    j["gps_device"] = encode(v.gps_device);
    j["gps_pps_device"] = encode(v.gps_pps_device);
    j["manual_datetime"] = encode(v.manual_datetime);
}
void from_json(const Json& j, TimeConfig& v) {
    expect_object(j);
    const TimeConfig d{};  // value of an absent section
    field(j, "timezone", v.timezone, d.timezone);
    field(j, "ntp_enabled", v.ntp_enabled, d.ntp_enabled);
    field(j, "ptp_enabled", v.ptp_enabled, d.ptp_enabled);
    field(j, "ptp_interface", v.ptp_interface, d.ptp_interface);
    field(j, "ptp_domain", v.ptp_domain, d.ptp_domain);
    field(j, "gps_enabled", v.gps_enabled, d.gps_enabled);
    field(j, "gps_device", v.gps_device, d.gps_device);
    field(j, "gps_pps_device", v.gps_pps_device, d.gps_pps_device);
    field(j, "manual_datetime", v.manual_datetime, d.manual_datetime);
}

void to_json(Json& j, const SshConfig& v) {
    j = Json::object();
    j["sshd_enabled"] = encode(v.sshd_enabled);
    j["serial_getty_enabled"] = encode(v.serial_getty_enabled);
    j["authorized_keys"] = encode(v.authorized_keys);
}
void from_json(const Json& j, SshConfig& v) {
    expect_object(j);
    const SshConfig d{};  // value of an absent section
    field(j, "sshd_enabled", v.sshd_enabled, d.sshd_enabled);
    field(j, "serial_getty_enabled", v.serial_getty_enabled, d.serial_getty_enabled);
    field(j, "authorized_keys", v.authorized_keys, d.authorized_keys);
}

void to_json(Json& j, const SystemConfig& v) {
    j = Json::object();
    j["hostname"] = encode(v.hostname);
    j["asset_tag"] = encode(v.asset_tag);
    j["hardware_revision"] = encode(v.hardware_revision);
    j["serial_number"] = encode(v.serial_number);
    j["time"] = encode(v.time);
    j["ssh"] = encode(v.ssh);
    j["ntp_servers"] = encode(v.ntp_servers);
}
void from_json(const Json& j, SystemConfig& v) {
    expect_object(j);
    const SystemConfig d{};  // value of an absent section
    field(j, "hostname", v.hostname, d.hostname);
    field(j, "asset_tag", v.asset_tag, d.asset_tag);
    field(j, "hardware_revision", v.hardware_revision, d.hardware_revision);
    field(j, "serial_number", v.serial_number, d.serial_number);
    field(j, "time", v.time, d.time);
    field(j, "ssh", v.ssh, d.ssh);
    field(j, "ntp_servers", v.ntp_servers, d.ntp_servers);
}

void to_json(Json& j, const OpenPort& v) {
    j = Json::object();
    j["port"] = encode(v.port);
    j["protocol"] = encode(v.protocol);
}
void from_json(const Json& j, OpenPort& v) {
    expect_object(j);
    const OpenPort d{};  // value of an absent section
    required(j, "port", v.port);
    required(j, "protocol", v.protocol);
}

void to_json(Json& j, const Interface& v) {
    j = Json::object();
    j["name"] = encode(v.name);
    j["mac_address"] = encode(v.mac_address);
    j["enabled"] = encode(v.enabled);
    j["dhcp"] = encode(v.dhcp);
    j["address"] = encode(v.address);
    j["prefix"] = encode(v.prefix);
    j["gateway"] = encode(v.gateway);
    j["mtu"] = encode(v.mtu);
    j["dns"] = encode(v.dns);
    j["open_services"] = encode(v.open_services);
    j["open_ports"] = encode(v.open_ports);
}
void from_json(const Json& j, Interface& v) {
    expect_object(j);
    const Interface d{};  // value of an absent section
    required(j, "name", v.name);
    field(j, "mac_address", v.mac_address, d.mac_address);
    field(j, "enabled", v.enabled, d.enabled);
    field(j, "dhcp", v.dhcp, true);
    field(j, "address", v.address, d.address);
    field(j, "prefix", v.prefix, d.prefix);
    field(j, "gateway", v.gateway, d.gateway);
    field(j, "mtu", v.mtu, d.mtu);
    field(j, "dns", v.dns, d.dns);
    field(j, "open_services", v.open_services, d.open_services);
    field(j, "open_ports", v.open_ports, d.open_ports);
}

void to_json(Json& j, const WifiNetwork& v) {
    j = Json::object();
    j["ssid"] = encode(v.ssid);
    j["psk"] = encode(v.psk);
    j["priority"] = encode(v.priority);
    j["hidden"] = encode(v.hidden);
}
void from_json(const Json& j, WifiNetwork& v) {
    expect_object(j);
    const WifiNetwork d{};  // value of an absent section
    required(j, "ssid", v.ssid);
    field(j, "psk", v.psk, d.psk);
    field(j, "priority", v.priority, d.priority);
    field(j, "hidden", v.hidden, d.hidden);
}

void to_json(Json& j, const FirewallConfig& v) {
    j = Json::object();
    j["enabled"] = encode(v.enabled);
    j["default_open"] = encode(v.default_open);
    j["default_open_ports"] = encode(v.default_open_ports);
}
void from_json(const Json& j, FirewallConfig& v) {
    expect_object(j);
    const FirewallConfig d{};  // value of an absent section
    field(j, "enabled", v.enabled, true);
    field(j, "default_open", v.default_open, d.default_open);
    field(j, "default_open_ports", v.default_open_ports, d.default_open_ports);
}

void to_json(Json& j, const ApMode& v) {
    j = Json::object();
    j["enabled"] = encode(v.enabled);
    j["trigger"] = encode(v.trigger);
    j["ssid"] = encode(v.ssid);
    j["passphrase"] = encode(v.passphrase);
}
void from_json(const Json& j, ApMode& v) {
    expect_object(j);
    const ApMode d{};  // value of an absent section
    field(j, "enabled", v.enabled, d.enabled);
    field(j, "trigger", v.trigger, "no-config");
    field(j, "ssid", v.ssid, "SoCcentric-Setup");
    field(j, "passphrase", v.passphrase, "change-me-now");
}

void to_json(Json& j, const NetworkConfig& v) {
    j = Json::object();
    j["interfaces"] = encode(v.interfaces);
    j["wifi"] = encode(v.wifi);
    j["regulatory_domain"] = encode(v.regulatory_domain);
    j["dns_servers"] = encode(v.dns_servers);
    j["firewall"] = encode(v.firewall);
    j["confirm_window_secs"] = encode(v.confirm_window_secs);
    j["ap_mode"] = encode(v.ap_mode);
    j["vlan"] = encode(v.vlan);
    j["bridges"] = encode(v.bridges);
    j["cellular"] = encode(v.cellular);
    j["cellular_5g"] = encode(v.cellular_5g);
}
void from_json(const Json& j, NetworkConfig& v) {
    expect_object(j);
    const NetworkConfig d{};  // value of an absent section
    field(j, "interfaces", v.interfaces, d.interfaces);
    field(j, "wifi", v.wifi, d.wifi);
    field(j, "regulatory_domain", v.regulatory_domain, d.regulatory_domain);
    field(j, "dns_servers", v.dns_servers, d.dns_servers);
    field(j, "firewall", v.firewall, d.firewall);
    field(j, "confirm_window_secs", v.confirm_window_secs, 90);
    field(j, "ap_mode", v.ap_mode, d.ap_mode);
    field(j, "vlan", v.vlan, d.vlan);
    field(j, "bridges", v.bridges, d.bridges);
    field(j, "cellular", v.cellular, d.cellular);
    field(j, "cellular_5g", v.cellular_5g, Json(nullptr));
}

void to_json(Json& j, const MqttConfig& v) {
    j = Json::object();
    j["enabled"] = encode(v.enabled);
    j["host"] = encode(v.host);
    j["port"] = encode(v.port);
    j["tls"] = encode(v.tls);
    j["username"] = encode(v.username);
    j["password"] = encode(v.password);
    j["client_cert_id"] = encode(v.client_cert_id);
    j["client_id"] = encode(v.client_id);
    j["base_topic"] = encode(v.base_topic);
}
void from_json(const Json& j, MqttConfig& v) {
    expect_object(j);
    const MqttConfig d{};  // value of an absent section
    field(j, "enabled", v.enabled, d.enabled);
    field(j, "host", v.host, d.host);
    field(j, "port", v.port, d.port);
    field(j, "tls", v.tls, d.tls);
    field(j, "username", v.username, d.username);
    field(j, "password", v.password, d.password);
    field(j, "client_cert_id", v.client_cert_id, d.client_cert_id);
    field(j, "client_id", v.client_id, d.client_id);
    field(j, "base_topic", v.base_topic, d.base_topic);
}

void to_json(Json& j, const ServicesConfig& v) {
    j = Json::object();
    j["mqtt"] = encode(v.mqtt);
    j["log_levels"] = encode(v.log_levels);
}
void from_json(const Json& j, ServicesConfig& v) {
    expect_object(j);
    const ServicesConfig d{};  // value of an absent section
    field(j, "mqtt", v.mqtt, d.mqtt);
    field(j, "log_levels", v.log_levels, d.log_levels);
}

void to_json(Json& j, const OtaConfig& v) {
    j = Json::object();
    j["enabled"] = encode(v.enabled);
    j["server_url"] = encode(v.server_url);
    j["auto_apply"] = encode(v.auto_apply);
    j["maintenance_window"] = encode(v.maintenance_window);
}
void from_json(const Json& j, OtaConfig& v) {
    expect_object(j);
    const OtaConfig d{};  // value of an absent section
    field(j, "enabled", v.enabled, d.enabled);
    field(j, "server_url", v.server_url, d.server_url);
    field(j, "auto_apply", v.auto_apply, d.auto_apply);
    field(j, "maintenance_window", v.maintenance_window, d.maintenance_window);
}

void to_json(Json& j, const BackupConfig& v) {
    j = Json::object();
    j["enabled"] = encode(v.enabled);
    j["server_url"] = encode(v.server_url);
    j["backup_enabled"] = encode(v.backup_enabled);
    j["restore_enabled"] = encode(v.restore_enabled);
}
void from_json(const Json& j, BackupConfig& v) {
    expect_object(j);
    const BackupConfig d{};  // value of an absent section
    field(j, "enabled", v.enabled, d.enabled);
    field(j, "server_url", v.server_url, d.server_url);
    field(j, "backup_enabled", v.backup_enabled, true);
    field(j, "restore_enabled", v.restore_enabled, true);
}

void to_json(Json& j, const UpdatesConfig& v) {
    j = Json::object();
    j["ota"] = encode(v.ota);
    j["backup"] = encode(v.backup);
    j["https_redirect"] = encode(v.https_redirect);
}
void from_json(const Json& j, UpdatesConfig& v) {
    expect_object(j);
    const UpdatesConfig d{};  // value of an absent section
    field(j, "ota", v.ota, d.ota);
    field(j, "backup", v.backup, d.backup);
    field(j, "https_redirect", v.https_redirect, d.https_redirect);
}

void to_json(Json& j, const TelemetryConfig& v) {
    j = Json::object();
    j["enabled"] = encode(v.enabled);
    j["server_url"] = encode(v.server_url);
    j["username"] = encode(v.username);
    j["password"] = encode(v.password);
    j["publish_interval_secs"] = encode(v.publish_interval_secs);
    j["include_diagnostics"] = encode(v.include_diagnostics);
}
void from_json(const Json& j, TelemetryConfig& v) {
    expect_object(j);
    const TelemetryConfig d{};  // value of an absent section
    field(j, "enabled", v.enabled, d.enabled);
    field(j, "server_url", v.server_url, d.server_url);
    field(j, "username", v.username, d.username);
    field(j, "password", v.password, d.password);
    field(j, "publish_interval_secs", v.publish_interval_secs, 30);
    field(j, "include_diagnostics", v.include_diagnostics, d.include_diagnostics);
}

void to_json(Json& j, const MonitoringConfig& v) {
    j = Json::object();
    j["poll_interval_secs"] = encode(v.poll_interval_secs);
    j["telemetry"] = encode(v.telemetry);
}
void from_json(const Json& j, MonitoringConfig& v) {
    expect_object(j);
    const MonitoringConfig d{};  // value of an absent section
    field(j, "poll_interval_secs", v.poll_interval_secs, 3);
    field(j, "telemetry", v.telemetry, d.telemetry);
}

void to_json(Json& j, const RemoteSyslog& v) {
    j = Json::object();
    j["enabled"] = encode(v.enabled);
    j["host"] = encode(v.host);
    j["port"] = encode(v.port);
    j["protocol"] = encode(v.protocol);
}
void from_json(const Json& j, RemoteSyslog& v) {
    expect_object(j);
    const RemoteSyslog d{};  // value of an absent section
    field(j, "enabled", v.enabled, d.enabled);
    required(j, "host", v.host);
    required(j, "port", v.port);
    required(j, "protocol", v.protocol);
}

void to_json(Json& j, const LogsConfig& v) {
    j = Json::object();
    j["storage"] = encode(v.storage);
    j["max_size_bytes"] = encode(v.max_size_bytes);
    j["retention_days"] = encode(v.retention_days);
    j["remote_syslog"] = encode(v.remote_syslog);
}
void from_json(const Json& j, LogsConfig& v) {
    expect_object(j);
    const LogsConfig d{};  // value of an absent section
    field(j, "storage", v.storage, "volatile");
    field(j, "max_size_bytes", v.max_size_bytes, 67108864);
    field(j, "retention_days", v.retention_days, 30);
    field(j, "remote_syslog", v.remote_syslog, d.remote_syslog);
}

void to_json(Json& j, const AlertRule& v) {
    j = Json::object();
    j["id"] = encode(v.id);
    j["enabled"] = encode(v.enabled);
    j["metric"] = encode(v.metric);
    j["comparison"] = encode(v.comparison);
    j["threshold"] = encode(v.threshold);
    j["duration_secs"] = encode(v.duration_secs);
    j["actions"] = encode(v.actions);
}
void from_json(const Json& j, AlertRule& v) {
    expect_object(j);
    const AlertRule d{};  // value of an absent section
    required(j, "id", v.id);
    field(j, "enabled", v.enabled, true);
    required(j, "metric", v.metric);
    required(j, "comparison", v.comparison);
    required(j, "threshold", v.threshold);
    field(j, "duration_secs", v.duration_secs, d.duration_secs);
    field(j, "actions", v.actions, d.actions);
}

void to_json(Json& j, const AlertsConfig& v) {
    j = Json::object();
    j["enabled"] = encode(v.enabled);
    j["rules"] = encode(v.rules);
    j["webhooks"] = encode(v.webhooks);
    j["mqtt_event_topic"] = encode(v.mqtt_event_topic);
}
void from_json(const Json& j, AlertsConfig& v) {
    expect_object(j);
    const AlertsConfig d{};  // value of an absent section
    field(j, "enabled", v.enabled, true);
    field(j, "rules", v.rules, d.rules);
    field(j, "webhooks", v.webhooks, d.webhooks);
    field(j, "mqtt_event_topic", v.mqtt_event_topic, d.mqtt_event_topic);
}

void to_json(Json& j, const WgPeer& v) {
    j = Json::object();
    j["public_key"] = encode(v.public_key);
    j["allowed_ips"] = encode(v.allowed_ips);
    j["endpoint"] = encode(v.endpoint);
}
void from_json(const Json& j, WgPeer& v) {
    expect_object(j);
    const WgPeer d{};  // value of an absent section
    required(j, "public_key", v.public_key);
    field(j, "allowed_ips", v.allowed_ips, d.allowed_ips);
    field(j, "endpoint", v.endpoint, d.endpoint);
}

void to_json(Json& j, const WireGuardConfig& v) {
    j = Json::object();
    j["enabled"] = encode(v.enabled);
    j["port"] = encode(v.port);
    j["peers"] = encode(v.peers);
}
void from_json(const Json& j, WireGuardConfig& v) {
    expect_object(j);
    const WireGuardConfig d{};  // value of an absent section
    field(j, "enabled", v.enabled, d.enabled);
    field(j, "port", v.port, d.port);
    field(j, "peers", v.peers, d.peers);
}

void to_json(Json& j, const CertMeta& v) {
    j = Json::object();
    j["id"] = encode(v.id);
    j["kind"] = encode(v.kind);
    j["subject"] = encode(v.subject);
    j["not_after"] = encode(v.not_after);
}
void from_json(const Json& j, CertMeta& v) {
    expect_object(j);
    const CertMeta d{};  // value of an absent section
    required(j, "id", v.id);
    required(j, "kind", v.kind);
    required(j, "subject", v.subject);
    required(j, "not_after", v.not_after);
}

void to_json(Json& j, const SecurityConfig& v) {
    j = Json::object();
    j["session_idle_timeout_secs"] = encode(v.session_idle_timeout_secs);
    j["allow_plain_http"] = encode(v.allow_plain_http);
    j["wireguard"] = encode(v.wireguard);
    j["certificates"] = encode(v.certificates);
}
void from_json(const Json& j, SecurityConfig& v) {
    expect_object(j);
    const SecurityConfig d{};  // value of an absent section
    field(j, "session_idle_timeout_secs", v.session_idle_timeout_secs, 900);
    field(j, "allow_plain_http", v.allow_plain_http, d.allow_plain_http);
    field(j, "wireguard", v.wireguard, d.wireguard);
    field(j, "certificates", v.certificates, d.certificates);
}

void to_json(Json& j, const SerialPort& v) {
    j = Json::object();
    j["device"] = encode(v.device);
    j["enabled"] = encode(v.enabled);
    j["baud"] = encode(v.baud);
    j["mode"] = encode(v.mode);
    j["owner"] = encode(v.owner);
}
void from_json(const Json& j, SerialPort& v) {
    expect_object(j);
    const SerialPort d{};  // value of an absent section
    required(j, "device", v.device);
    field(j, "enabled", v.enabled, true);
    field(j, "baud", v.baud, d.baud);
    field(j, "mode", v.mode, d.mode);
    field(j, "owner", v.owner, "unassigned");
}

void to_json(Json& j, const CanInterface& v) {
    j = Json::object();
    j["name"] = encode(v.name);
    j["enabled"] = encode(v.enabled);
    j["bitrate"] = encode(v.bitrate);
    j["fd"] = encode(v.fd);
    j["data_bitrate"] = encode(v.data_bitrate);
    j["listen_only"] = encode(v.listen_only);
    j["restart_ms"] = encode(v.restart_ms);
    j["up_on_boot"] = encode(v.up_on_boot);
}
void from_json(const Json& j, CanInterface& v) {
    expect_object(j);
    const CanInterface d{};  // value of an absent section
    required(j, "name", v.name);
    field(j, "enabled", v.enabled, true);
    field(j, "bitrate", v.bitrate, d.bitrate);
    field(j, "fd", v.fd, d.fd);
    field(j, "data_bitrate", v.data_bitrate, d.data_bitrate);
    field(j, "listen_only", v.listen_only, d.listen_only);
    field(j, "restart_ms", v.restart_ms, d.restart_ms);
    field(j, "up_on_boot", v.up_on_boot, d.up_on_boot);
}

void to_json(Json& j, const GpioPin& v) {
    j = Json::object();
    j["name"] = encode(v.name);
    j["enabled"] = encode(v.enabled);
    j["direction"] = encode(v.direction);
    j["active_low"] = encode(v.active_low);
    j["initial_state"] = encode(v.initial_state);
}
void from_json(const Json& j, GpioPin& v) {
    expect_object(j);
    const GpioPin d{};  // value of an absent section
    required(j, "name", v.name);
    field(j, "enabled", v.enabled, true);
    field(j, "direction", v.direction, d.direction);
    field(j, "active_low", v.active_low, d.active_low);
    field(j, "initial_state", v.initial_state, d.initial_state);
}

void to_json(Json& j, const CameraConfig& v) {
    j = Json::object();
    j["name"] = encode(v.name);
    j["enabled"] = encode(v.enabled);
}
void from_json(const Json& j, CameraConfig& v) {
    expect_object(j);
    const CameraConfig d{};  // value of an absent section
    required(j, "name", v.name);
    field(j, "enabled", v.enabled, true);
}

void to_json(Json& j, const McuConfig& v) {
    j = Json::object();
    j["kind"] = encode(v.kind);
    j["enabled"] = encode(v.enabled);
    j["firmware_version"] = encode(v.firmware_version);
    j["settings"] = encode(v.settings);
}
void from_json(const Json& j, McuConfig& v) {
    expect_object(j);
    const McuConfig d{};  // value of an absent section
    required(j, "kind", v.kind);
    field(j, "enabled", v.enabled, true);
    field(j, "firmware_version", v.firmware_version, d.firmware_version);
    field(j, "settings", v.settings, Json::object());
    expect_object(v.settings);
}

void to_json(Json& j, const AppLedConfig& v) {
    j = Json::object();
    j["enabled"] = encode(v.enabled);
    j["led"] = encode(v.led);
    j["service"] = encode(v.service);
}
void from_json(const Json& j, AppLedConfig& v) {
    expect_object(j);
    const AppLedConfig d{};  // value of an absent section
    field(j, "enabled", v.enabled, d.enabled);
    field(j, "led", v.led, d.led);
    field(j, "service", v.service, d.service);
}

void to_json(Json& j, const BoardLedConfig& v) {
    j = Json::object();
    j["enabled"] = encode(v.enabled);
    j["system_led"] = encode(v.system_led);
    j["os_led"] = encode(v.os_led);
    j["hardware_led"] = encode(v.hardware_led);
    j["app"] = encode(v.app);
}
void from_json(const Json& j, BoardLedConfig& v) {
    expect_object(j);
    const BoardLedConfig d{};  // value of an absent section
    field(j, "enabled", v.enabled, true);
    field(j, "system_led", v.system_led, d.system_led);
    field(j, "os_led", v.os_led, d.os_led);
    field(j, "hardware_led", v.hardware_led, d.hardware_led);
    field(j, "app", v.app, d.app);
}

void to_json(Json& j, const IoConfig& v) {
    j = Json::object();
    j["serial"] = encode(v.serial);
    j["serial_enabled"] = encode(v.serial_enabled);
    j["can"] = encode(v.can);
    j["can_enabled"] = encode(v.can_enabled);
    j["gpio"] = encode(v.gpio);
    j["gpio_enabled"] = encode(v.gpio_enabled);
    j["cameras"] = encode(v.cameras);
    j["cameras_enabled"] = encode(v.cameras_enabled);
    j["mcu"] = encode(v.mcu);
    j["board_leds"] = encode(v.board_leds);
}
void from_json(const Json& j, IoConfig& v) {
    expect_object(j);
    const IoConfig d{};  // value of an absent section
    field(j, "serial", v.serial, d.serial);
    field(j, "serial_enabled", v.serial_enabled, true);
    field(j, "can", v.can, d.can);
    field(j, "can_enabled", v.can_enabled, true);
    field(j, "gpio", v.gpio, d.gpio);
    field(j, "gpio_enabled", v.gpio_enabled, true);
    field(j, "cameras", v.cameras, d.cameras);
    field(j, "cameras_enabled", v.cameras_enabled, true);
    field(j, "mcu", v.mcu, d.mcu);
    field(j, "board_leds", v.board_leds, d.board_leds);
}

void to_json(Json& j, const Config& v) {
    j = Json::object();
    j["system"] = encode(v.system);
    j["network"] = encode(v.network);
    j["services"] = encode(v.services);
    j["updates"] = encode(v.updates);
    j["monitoring"] = encode(v.monitoring);
    j["logs"] = encode(v.logs);
    j["alerts"] = encode(v.alerts);
    j["security"] = encode(v.security);
    j["io"] = encode(v.io);
    j["app_settings"] = encode(v.app_settings);
}
void from_json(const Json& j, Config& v) {
    expect_object(j);
    const Config d{};  // value of an absent section
    field(j, "system", v.system, d.system);
    field(j, "network", v.network, d.network);
    field(j, "services", v.services, d.services);
    field(j, "updates", v.updates, d.updates);
    field(j, "monitoring", v.monitoring, d.monitoring);
    field(j, "logs", v.logs, d.logs);
    field(j, "alerts", v.alerts, d.alerts);
    field(j, "security", v.security, d.security);
    field(j, "io", v.io, d.io);
    field(j, "app_settings", v.app_settings, Json::object());
    expect_object(v.app_settings);
}

}  // namespace wc
