#include "wc/manifest.h"

#include <array>
#include <cerrno>
#include <cstdlib>

#include <yaml-cpp/yaml.h>

namespace wc {

namespace {

constexpr std::array<const char*, 12> kKinds = {"serial", "can",     "gpio",    "i2c",
                                                "spi",    "mcu",     "fpga",    "pru",
                                                "camera", "display", "thermal", "net"};

// YAML core-schema scalar resolution; quoted scalars stay strings.
Json yaml_scalar(const YAML::Node& n) {
    const std::string s = n.Scalar();
    if (n.Tag() == "!") return s;
    if (s.empty() || s == "~" || s == "null" || s == "Null" || s == "NULL") return nullptr;
    if (s == "true" || s == "True" || s == "TRUE") return true;
    if (s == "false" || s == "False" || s == "FALSE") return false;
    char* end = nullptr;
    errno = 0;
    const bool hex = s.rfind("0x", 0) == 0;
    const long long i = std::strtoll(s.c_str(), &end, hex ? 16 : 10);
    if (errno == 0 && end && *end == '\0') {
        if (i >= 0) return static_cast<std::uint64_t>(i);
        return static_cast<std::int64_t>(i);
    }
    if (s.find_first_not_of("0123456789+-.eE") == std::string::npos &&
        s.find_first_of("0123456789") != std::string::npos) {
        errno = 0;
        const double d = std::strtod(s.c_str(), &end);
        if (errno == 0 && end && *end == '\0') return d;
    }
    return s;
}

Json yaml_to_json(const YAML::Node& n, int depth) {
    if (depth > 64) throw ManifestError("manifest YAML parse error: nesting too deep");
    switch (n.Type()) {
        case YAML::NodeType::Map: {
            Json o = Json::object();
            for (const auto& kv : n) o[kv.first.Scalar()] = yaml_to_json(kv.second, depth + 1);
            return o;
        }
        case YAML::NodeType::Sequence: {
            Json a = Json::array();
            for (const auto& e : n) a.push_back(yaml_to_json(e, depth + 1));
            return a;
        }
        case YAML::NodeType::Scalar:
            return yaml_scalar(n);
        default:
            return nullptr;
    }
}

std::string read_manifest(const fs::path& path) {
    if (!fs::exists(path)) throw ManifestError("manifest not found at " + path.string());
    try {
        return read_file(path);
    } catch (const std::system_error& e) {
        throw ManifestError(std::string("manifest io error: ") + e.what());
    }
}

}  // namespace

void to_json(Json& j, const IoKind& v) { j = kKinds.at(static_cast<std::size_t>(v)); }
void from_json(const Json& j, IoKind& v) {
    std::string s;
    decode(j, s);
    for (std::size_t i = 0; i < kKinds.size(); ++i)
        if (s == kKinds[i]) {
            v = static_cast<IoKind>(i);
            return;
        }
    throw JsonError("unknown peripheral kind " + s);
}

void to_json(Json& j, const Peripheral& v) {
    j = {{"id", v.id},
         {"device", v.device},
         {"human_name", v.human_name},
         {"kind", v.kind},
         {"caps", v.caps}};
}
void from_json(const Json& j, Peripheral& v) {
    expect_object(j);
    required(j, "id", v.id);
    field(j, "device", v.device);
    field(j, "human_name", v.human_name);
    required(j, "kind", v.kind);
    field(j, "caps", v.caps, Json::object());
    expect_object(v.caps);
}
void to_json(Json& j, const DashboardTile& v) {
    j = {{"id", v.id}, {"title", v.title}, {"metrics", v.metrics}, {"render", v.render}};
}
void from_json(const Json& j, DashboardTile& v) {
    expect_object(j);
    required(j, "id", v.id);
    field(j, "title", v.title);
    field(j, "metrics", v.metrics);
    field(j, "render", v.render);
}
void to_json(Json& j, const WifiRadio& v) {
    j = {{"interface", v.interface}, {"hw_mode", v.hw_mode}, {"channel", v.channel}};
}
void from_json(const Json& j, WifiRadio& v) {
    expect_object(j);
    const WifiRadio d;
    field(j, "interface", v.interface, d.interface);
    field(j, "hw_mode", v.hw_mode, d.hw_mode);
    field(j, "channel", v.channel, d.channel);
}
void to_json(Json& j, const BoardManifest& v) {
    j = {{"platform", v.platform},
         {"model", v.model},
         {"board_name", v.board_name},
         {"peripherals", encode(v.peripherals)},
         {"dashboard_tiles", encode(v.dashboard_tiles)},
         {"service_allowlist", v.service_allowlist},
         {"has_rtc", v.has_rtc},
         {"has_tpm", v.has_tpm},
         {"secure_boot", v.secure_boot},
         {"config_defaults", encode(v.config_defaults)},
         {"default_alert_rules", encode(v.default_alert_rules)},
         {"wifi_radio", v.wifi_radio}};
}
void from_json(const Json& j, BoardManifest& v) {
    expect_object(j);
    required(j, "platform", v.platform);
    field(j, "model", v.model);
    field(j, "board_name", v.board_name);
    field(j, "peripherals", v.peripherals);
    field(j, "dashboard_tiles", v.dashboard_tiles);
    field(j, "service_allowlist", v.service_allowlist);
    field(j, "has_rtc", v.has_rtc);
    field(j, "has_tpm", v.has_tpm);
    field(j, "secure_boot", v.secure_boot);
    field(j, "config_defaults", v.config_defaults);
    field(j, "default_alert_rules", v.default_alert_rules);
    field(j, "wifi_radio", v.wifi_radio);
}

BoardManifest BoardManifest::from_yaml(const std::string& raw) {
    try {
        return parse_as<BoardManifest>(yaml_to_json(YAML::Load(raw), 0));
    } catch (const YAML::Exception& e) {
        throw ManifestError(std::string("manifest YAML parse error: ") + e.what());
    } catch (const JsonError& e) {
        throw ManifestError(std::string("manifest YAML parse error: ") + e.what());
    }
}

BoardManifest BoardManifest::load_yaml_path(const fs::path& path) {
    return from_yaml(read_manifest(path));
}

BoardManifest BoardManifest::load(const fs::path& share_dir) {
    const auto raw = read_manifest(share_dir / "board-manifest.json");
    try {
        return parse_as<BoardManifest>(parse_json(raw));
    } catch (const JsonError& e) {
        throw ManifestError(std::string("manifest parse error: ") + e.what());
    }
}

std::vector<const Peripheral*> BoardManifest::of_kind(IoKind kind) const {
    std::vector<const Peripheral*> out;
    for (const auto& p : peripherals)
        if (p.kind == kind) out.push_back(&p);
    return out;
}

bool BoardManifest::has(const std::string& id) const {
    for (const auto& p : peripherals)
        if (p.id == id) return true;
    return false;
}

}  // namespace wc
