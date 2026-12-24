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

struct SystemConfig {
    OptString asset_tag;
};

struct ServicesConfig {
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
};

struct CertMeta {
    std::string id;
    std::string kind;
    std::string subject;
    std::string not_after;
};

struct SecurityConfig {
    std::uint64_t session_idle_timeout_secs = 0;
    std::vector<CertMeta> certificates;

    std::uint64_t idle_timeout_secs() const {
        return session_idle_timeout_secs == 0 ? 900 : session_idle_timeout_secs;
    }
};

struct Config {
    SystemConfig system;
    ServicesConfig services;
    UpdatesConfig updates;
    MonitoringConfig monitoring;
    AlertsConfig alerts;
    SecurityConfig security;
    Json app_settings = Json::object();
};

// Settings of older versions that the device service (istate) holds now or that
// are gone (MQTT), as JSON pointers, as far as `config` contains them.
std::vector<std::string> removed_settings(const Json& config);

#define WC_JSON(T)                     \
    void to_json(Json& j, const T& v); \
    void from_json(const Json& j, T& v);
WC_JSON(SystemConfig)
WC_JSON(ServicesConfig)
WC_JSON(OtaConfig)
WC_JSON(BackupConfig)
WC_JSON(UpdatesConfig)
WC_JSON(TelemetryConfig)
WC_JSON(MonitoringConfig)
WC_JSON(AlertRule)
WC_JSON(AlertsConfig)
WC_JSON(CertMeta)
WC_JSON(SecurityConfig)
WC_JSON(Config)
#undef WC_JSON

}  // namespace wc
