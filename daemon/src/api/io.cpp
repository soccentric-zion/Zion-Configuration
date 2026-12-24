#include <algorithm>

#include "api.h"
#include "wc/process.h"

namespace wcd::api::io {
namespace {

constexpr const char* kFakeSysroot = "hardware discovery unavailable in a fake sysroot";

bool is_hex_id(const std::string& s) {
    return s.size() == 4 && s.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos;
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return s;
}

std::string command_error(const std::string& cmd, const wc::ProcessResult& r) {
    if (!r.started) return cmd + ": " + wc::trim(r.err);
    const std::string err = wc::trim(r.err);
    if (!err.empty()) return err;
    return cmd + (r.code ? " exited with exit status: " + std::to_string(*r.code)
                         : std::string(" was killed by a signal"));
}

Json discovery(bool available, const std::optional<std::string>& error, const Json& devices) {
    return {{"available", available}, {"error", wc::encode(error)}, {"devices", devices}};
}

Response list_bus(Ctx& c, const std::string& cmd, const std::vector<std::string>& args,
                  Json (*parse)(const std::string&)) {
    if (!c.root().is_real_root())
        return json_response(discovery(false, kFakeSysroot, Json::array()));
    const auto r = wc::run_process(cmd, args);
    if (r.ok()) return json_response(discovery(true, std::nullopt, parse(r.out)));
    return json_response(discovery(false, command_error(cmd, r), Json::array()));
}

}  // namespace

Json parse_lsusb(const std::string& output) {
    Json out = Json::array();
    for (const auto& line : split_lines(output)) {
        const auto f = split_words(line);
        if (f.size() < 6 || f[0] != "Bus" || f[2] != "Device" || f[4] != "ID") continue;
        std::string device = f[3];
        while (!device.empty() && device.back() == ':') device.pop_back();
        const auto colon = f[5].find(':');
        if (colon == std::string::npos) continue;
        const auto vendor = f[5].substr(0, colon);
        const auto product = f[5].substr(colon + 1);
        if (!is_hex_id(vendor) || !is_hex_id(product)) continue;
        std::string description;
        for (std::size_t i = 6; i < f.size(); ++i) description += (i > 6 ? " " : "") + f[i];
        out.push_back({{"bus", f[1]},
                       {"device", device},
                       {"vendor_id", lower(vendor)},
                       {"product_id", lower(product)},
                       {"description", description}});
    }
    return out;
}

Json parse_lspci(const std::string& output) {
    Json out = Json::array();
    for (const auto& line : split_lines(output)) {
        const auto space = line.find(' ');
        if (space == std::string::npos) continue;
        const std::string details = line.substr(space + 1);
        const auto open = details.find(" [");
        if (open == std::string::npos) continue;
        const std::string after = details.substr(open + 2);
        const auto close = after.find(']');
        if (close == std::string::npos) continue;
        const std::string rest = after.substr(close + 1);
        std::string vendor, product;
        for (auto at = rest.find('['); at != std::string::npos; at = rest.find('[', at + 1)) {
            const auto end = rest.find(']', at + 1);
            if (end == std::string::npos) continue;
            const auto id = rest.substr(at + 1, end - at - 1);
            const auto colon = id.find(':');
            if (colon == std::string::npos || !is_hex_id(id.substr(0, colon)) ||
                !is_hex_id(id.substr(colon + 1)))
                continue;
            vendor = id.substr(0, colon);
            product = id.substr(colon + 1);
            break;
        }
        if (vendor.empty()) continue;
        std::string revision = "-";
        if (const auto rev = details.find("(rev "); rev != std::string::npos) {
            const auto value = details.substr(rev + 5);
            revision = value.substr(0, value.find(')'));
        }
        out.push_back({{"address", line.substr(0, space)},
                       {"class", details.substr(0, open)},
                       {"vendor_id", lower(vendor)},
                       {"product_id", lower(product)},
                       {"revision", revision},
                       {"description", details}});
    }
    return out;
}

Response get(Ctx& c) {
    return json_response({{"manifest", wc::encode(c.app.manifest.peripherals)},
                          {"tiles", wc::encode(c.app.manifest.dashboard_tiles)}});
}

Response usb_devices(Ctx& c) { return list_bus(c, "lsusb", {}, parse_lsusb); }
Response pci_devices(Ctx& c) { return list_bus(c, "lspci", {"-D", "-nn"}, parse_lspci); }

// GPIO lines and LEDs of the hardware service, with the level of each line.
Response pins(Ctx& c) {
    Json out = Json::array();
    for (const auto& d : relay_json(c, "hardware", "list-devices")) {
        const std::string kind = d.value("kind", "");
        if (kind != "gpio" && kind != "led") continue;
        const std::string name = d.value("name", "");
        const Json controls = d.value("controls", Json::array());
        const char* control = kind == "led" ? "led_set" : "gpio_set";
        Json row = {
            {"name", name},
            {"kind", kind},
            {"settable", std::find(controls.begin(), controls.end(), control) != controls.end()},
            {"value", nullptr},
            {"error", nullptr}};
        if (kind == "gpio") {
            try {
                row["value"] =
                    relay_json(c, "hardware", "gpio-get", {{"device", name}}).at("value");
            } catch (const std::exception& e) {
                row["error"] = e.what();
            }
        }
        out.push_back(row);
    }
    return json_response(out);
}

Response set_pin(Ctx& c) {
    const Json body = c.body_json();
    c.require_mutate_apps("io.pins.set");
    if (!body.is_object() || !body.contains("value") || !body["value"].is_boolean())
        throw ApiError::bad_request("expected a boolean `value`");
    const auto& name = c.params[0];
    const char* value = body["value"].get<bool>() ? "true" : "false";
    std::string kind;
    for (const auto& d : relay_json(c, "hardware", "list-devices"))
        if (d.value("name", "") == name) kind = d.value("kind", "");
    if (kind == "gpio")
        relay_json(c, "hardware", "gpio-set", {{"device", name}, {"value", value}});
    else if (kind == "led")
        relay_json(c, "hardware", "led-set", {{"device", name}, {"on", value}});
    else
        throw ApiError::not_found();
    c.audit("io.pins.set", name + "=" + value);
    return json_response({{"name", name}, {"value", body["value"]}});
}

Response platform_panel(Ctx& c) {
    const auto& m = c.app.manifest;
    Json cameras = Json::array();
    for (const auto* p : m.of_kind(wc::IoKind::Camera)) cameras.push_back(Json(*p));
    return json_response({{"platform", m.platform},
                          {"model", m.model},
                          {"board_name", m.board_name},
                          {"cameras", cameras}});
}

}  // namespace wcd::api::io
