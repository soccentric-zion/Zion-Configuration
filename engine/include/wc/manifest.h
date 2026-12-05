// Board manifest: what hardware and services a platform exposes.
#pragma once
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "wc/config.h"
#include "wc/fs.h"

namespace wc {

struct ManifestError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

enum class IoKind { Serial, Can, Gpio, I2c, Spi, Mcu, Fpga, Pru, Camera, Display, Thermal, Net };

struct Peripheral {
    std::string id;
    std::string device;
    std::string human_name;
    IoKind kind = IoKind::Serial;
    Json caps = Json::object();
};

struct DashboardTile {
    std::string id;
    std::string title;
    std::vector<std::string> metrics;
    std::string render;
};

struct WifiRadio {
    std::string interface = "wlan0";
    std::string hw_mode = "g";
    std::uint8_t channel = 7;
};

struct BoardManifest {
    std::string platform;
    std::string model;
    std::string board_name;
    std::vector<Peripheral> peripherals;
    std::vector<DashboardTile> dashboard_tiles;
    std::vector<std::string> service_allowlist;
    bool has_rtc = false;
    bool has_tpm = false;
    bool secure_boot = false;
    std::optional<Config> config_defaults;
    std::vector<AlertRule> default_alert_rules;
    WifiRadio wifi_radio;

    static BoardManifest from_yaml(const std::string& text);
    static BoardManifest load_yaml_path(const fs::path& path);
    static BoardManifest load(const fs::path& share_dir);  // board-manifest.json

    std::vector<const Peripheral*> of_kind(IoKind kind) const;
    bool has(const std::string& id) const;
};

void to_json(Json& j, const IoKind& v);
void from_json(const Json& j, IoKind& v);
void to_json(Json& j, const Peripheral& v);
void from_json(const Json& j, Peripheral& v);
void to_json(Json& j, const DashboardTile& v);
void from_json(const Json& j, DashboardTile& v);
void to_json(Json& j, const WifiRadio& v);
void from_json(const Json& j, WifiRadio& v);
void to_json(Json& j, const BoardManifest& v);
void from_json(const Json& j, BoardManifest& v);

}  // namespace wc
