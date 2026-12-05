#include <algorithm>
#include <charconv>
#include <set>

#include "../tls.h"
#include "api.h"
#include "wc/crypto.h"
#include "wc/process.h"

namespace wcd::api::io {
namespace {

constexpr std::size_t kMaxFirmwareBytes = 4 * 1024 * 1024;
constexpr const char* kFakeSysroot = "hardware discovery unavailable in a fake sysroot";

std::optional<unsigned> parse_unsigned(const std::string& s, int base = 10) {
    unsigned v = 0;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v, base);
    if (s.empty() || ec != std::errc{} || end != s.data() + s.size()) return std::nullopt;
    return v;
}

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

std::string io_version(const wc::IoConfig& cfg) {
    return wc::hex_encode(wc::sha256(dump(Json(cfg))).substr(0, 8));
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

std::string safe_name(const std::string& s) {
    std::string out;
    for (const char ch : s)
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
            ch == '.' || ch == '-' || ch == '_')
            out += ch;
    return out;
}

const wc::Peripheral* first_mcu(const Ctx& c) {
    const auto list = c.app.manifest.of_kind(wc::IoKind::Mcu);
    return list.empty() ? nullptr : list.front();
}

std::optional<std::string> cap_string(const wc::Peripheral& p, const char* key) {
    if (!p.caps.is_object() || !p.caps.contains(key) || !p.caps[key].is_string())
        return std::nullopt;
    return p.caps[key].get<std::string>();
}

std::optional<std::string> from_hex(const std::string& s) {
    if (s.size() % 2) return std::nullopt;
    std::string out;
    for (std::size_t i = 0; i < s.size(); i += 2) {
        const auto b = parse_unsigned(s.substr(i, 2), 16);
        if (!b) return std::nullopt;
        out += static_cast<char>(*b);
    }
    return out;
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

Json parse_i2cdetect(unsigned bus, const std::string& output) {
    Json out = Json::array();
    for (const auto& line : split_lines(output)) {
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        const auto row = parse_unsigned(wc::trim(line.substr(0, colon)), 16);
        if (!row || *row > 0xff) continue;
        const auto cells = split_words(line.substr(colon + 1));
        for (std::size_t col = 0; col < cells.size(); ++col) {
            const unsigned address = *row * 16 + static_cast<unsigned>(col);
            if (address > 0x7f || cells[col] == "--") continue;
            const std::string hex = wc::hex_encode(std::string(1, static_cast<char>(address)));
            out.push_back({{"bus", bus},
                           {"address", "0x" + hex},
                           {"status", cells[col] == "UU" ? "in-use" : "responding"}});
        }
    }
    return out;
}

std::optional<std::pair<unsigned, unsigned>> parse_spidev_name(const std::string& name) {
    if (!starts_with(name, "spidev")) return std::nullopt;
    const auto value = name.substr(6);
    const auto dot = value.find('.');
    if (dot == std::string::npos) return std::nullopt;
    const auto bus = parse_unsigned(value.substr(0, dot));
    const auto cs = parse_unsigned(value.substr(dot + 1));
    if (!bus || !cs) return std::nullopt;
    return std::pair{*bus, *cs};
}

std::optional<std::pair<std::string, std::string>> parse_gpio_device(const std::string& device) {
    const auto parts = split_words(device);
    if (parts.size() != 3 || parts[1] != "line") return std::nullopt;
    return std::pair{parts[0], parts[2]};
}

Response get(Ctx& c) {
    const auto cfg = c.engine().load().io;
    return json_response({{"manifest", wc::encode(c.app.manifest.peripherals)},
                          {"config", Json(cfg)},
                          {"tiles", wc::encode(c.app.manifest.dashboard_tiles)},
                          {"io_version", io_version(cfg)}});
}

Response put(Ctx& c) {
    const auto req = c.body_as<wc::IoConfig>();
    c.require_admin("io.put");
    const auto match = c.req.headers.find("if-match");
    if (match != c.req.headers.end() && match->second != io_version(c.engine().load().io))
        throw ApiError::conflict("io config changed since you loaded it — reload and retry");
    std::set<std::string> owners;
    std::set<std::string> devices;
    for (const auto& s : req.serial) {
        if (s.owner != "unassigned" && !owners.insert(s.owner).second)
            throw ApiError::conflict("serial owner " + s.owner + " claimed twice");
        if (!devices.insert(s.device).second)
            throw ApiError::conflict("serial device " + s.device + " claimed twice");
        std::string id = s.device;
        for (auto at = id.find("/dev/"); at != std::string::npos; at = id.find("/dev/"))
            id.erase(at, 5);
        const auto& all = c.app.manifest.peripherals;
        if (!c.app.manifest.has(id) &&
            std::none_of(all.begin(), all.end(),
                         [&](const wc::Peripheral& p) { return p.device == s.device; }))
            throw ApiError::bad_request("serial " + s.device + " not in manifest");
    }
    const auto cfg = c.engine().update([&](wc::Config& cur) { cur.io = req; });
    c.audit("io.put");
    return json_response(Json(cfg.io));
}

Response usb_devices(Ctx& c) { return list_bus(c, "lsusb", {}, parse_lsusb); }
Response pci_devices(Ctx& c) { return list_bus(c, "lspci", {"-D", "-nn"}, parse_lspci); }

Response i2c_devices(Ctx& c) {
    if (!c.root().is_real_root())
        return json_response(discovery(false, kFakeSysroot, Json::array()));
    const auto class_dir = c.root().join("/sys/class/i2c-dev");
    std::error_code ec;
    wc::fs::directory_iterator probe(class_dir, ec);
    if (ec) return json_response(discovery(false, ec.message(), Json::array()));
    Json devices = Json::array();
    std::string errors;
    for (const auto& name : dir_names(class_dir)) {
        if (!starts_with(name, "i2c-")) continue;
        const auto bus = parse_unsigned(name.substr(4));
        if (!bus) continue;
        const auto r = wc::run_process("i2cdetect", {"-y", std::to_string(*bus)});
        if (r.ok()) {
            for (const auto& d : parse_i2cdetect(*bus, r.out)) devices.push_back(d);
        } else {
            errors += (errors.empty() ? "" : "; ") + command_error("i2cdetect", r);
        }
    }
    return json_response(discovery(
        true, errors.empty() ? std::nullopt : std::optional<std::string>(errors), devices));
}

Response spi_devices(Ctx& c) {
    if (!c.root().is_real_root())
        return json_response(discovery(false, kFakeSysroot, Json::array()));
    const auto class_dir = c.root().join("/sys/class/spidev");
    std::error_code ec;
    wc::fs::directory_iterator probe(class_dir, ec);
    if (ec) return json_response(discovery(false, ec.message(), Json::array()));
    auto names = dir_names(class_dir);
    std::sort(names.begin(), names.end());
    Json devices = Json::array();
    for (const auto& name : names) {
        const auto id = parse_spidev_name(name);
        if (!id) continue;
        const auto device = class_dir / name / "device";
        const auto modalias = wc::trim(wc::try_read_file(device / "modalias").value_or(""));
        std::error_code link_ec;
        const auto driver = wc::fs::read_symlink(device / "driver", link_ec);
        devices.push_back({{"name", name},
                           {"bus", id->first},
                           {"chip_select", id->second},
                           {"device_path", "/dev/" + name},
                           {"modalias", modalias.empty() ? "-" : modalias},
                           {"driver", link_ec ? "-" : driver.filename().string()}});
    }
    return json_response(discovery(true, std::nullopt, devices));
}

Response apply_can(Ctx& c) {
    c.require_admin("io.can.apply");
    c.engine().validate("can");
    c.apply_and_audit("can");
    return json_response({{"applied", {"can"}}});
}

Response apply_serial(Ctx& c) {
    c.require_admin("io.serial.apply");
    c.engine().validate("serial");
    c.apply_and_audit("serial");
    return json_response({{"applied", {"serial"}}});
}

Response toggle_gpio(Ctx& c) {
    c.require_mutate_apps("io.gpio.toggle");
    const auto& name = c.params[0];
    const wc::Peripheral* pin = nullptr;
    for (const auto& p : c.app.manifest.peripherals) {
        if (p.id != name || p.kind != wc::IoKind::Gpio) continue;
        pin = &p;
        break;
    }
    if (!pin) throw ApiError::bad_request("gpio not in manifest");
    if (cap_string(*pin, "direction").value_or("") != "out")
        throw ApiError::bad_request("gpio " + name + " is not an output");
    const auto device = parse_gpio_device(pin->device);
    if (!device) throw ApiError::bad_request("gpio " + name + " device malformed");
    unsigned value = 1;
    if (c.root().is_real_root()) {
        const auto cur = wc::run_process("gpioget", {device->first, device->second});
        const bool high = cur.ok() && parse_unsigned(wc::trim(cur.out)) == 1u;
        value = high ? 0 : 1;
        wc::run_process("gpioset",
                        {device->first, device->second + "=" + std::to_string(value)});
    }
    c.audit("io.gpio.toggle", name);
    return json_response({{"pin", name}, {"value", value}});
}

Response i2c_scan(Ctx& c) {
    const auto bus = c.required_query("bus");
    c.require_admin("io.i2c.scan");
    const auto& all = c.app.manifest.peripherals;
    if (std::none_of(all.begin(), all.end(), [&](const wc::Peripheral& p) {
            return p.kind == wc::IoKind::I2c && p.id == bus;
        }))
        throw ApiError::bad_request("i2c bus not in manifest");
    Json addresses = Json::array();
    if (c.root().is_real_root()) {
        const auto r = wc::run_process("i2cdetect", {"-y", bus});
        for (const auto& line : split_lines(r.ok() ? r.out : "")) {
            const auto words = split_words(line);
            for (std::size_t i = 1; i < words.size(); ++i) {
                std::string t = words[i];
                while (!t.empty() && t.back() == ':') t.pop_back();
                const auto v = parse_unsigned(t, 16);
                if (v && *v <= 0xffff) addresses.push_back(*v);
            }
        }
    }
    return json_response({{"bus", bus}, {"addresses", addresses}});
}

Response mcu(Ctx& c) {
    const wc::Peripheral* m = first_mcu(c);
    const Json io = Json(c.engine().load().io);
    return json_response({{"manifest", m ? Json(*m) : Json(nullptr)},
                          {"config", io.contains("mcu") ? io.at("mcu") : Json(nullptr)}});
}

Response mcu_firmware(Ctx& c) {
    const auto version = c.required_query("version");
    const auto signature_hex = c.required_query("signature");
    c.require_admin("io.mcu.firmware");
    const std::string body(c.req.body);
    if (body.empty()) throw ApiError::bad_request("firmware body is empty");
    if (body.size() > kMaxFirmwareBytes)
        throw ApiError::bad_request("firmware body exceeds " +
                                    std::to_string(kMaxFirmwareBytes) + " bytes");
    const wc::Peripheral* m = first_mcu(c);
    if (!m) throw ApiError::bad_request("no MCU peripheral declared in board manifest");
    const auto pubkey_hex = cap_string(*m, "firmware_pubkey_ed25519");
    if (!pubkey_hex)
        throw ApiError::conflict(
            "no firmware_pubkey_ed25519 configured for this platform's MCU — firmware upload "
            "is refused rather than accepted unverified");
    const auto pubkey = from_hex(*pubkey_hex);
    if (!pubkey)
        throw ApiError::engine("manifest firmware_pubkey_ed25519 is not valid hex");
    const auto signature = from_hex(signature_hex);
    if (!signature) throw ApiError::bad_request("signature is not valid hex");
    if (!ed25519_verify(*pubkey, body, *signature)) {
        c.audit("io.mcu.firmware", version + ": signature rejected");
        throw ApiError::bad_request("firmware signature verification failed");
    }
    const auto dir = c.root().webconfig_dir() / "mcu-firmware";
    wc::make_dirs(dir);
    const auto safe = safe_name(version);
    if (safe.empty()) throw ApiError::bad_request("version must be non-empty and safe");
    const auto path = dir / (safe + ".bin");
    wc::write_file(path, body);

    bool flashed = false;
    std::string reason;
    if (!c.root().is_real_root()) {
        reason = "simulated (fake sysroot, no real hardware)";
    } else if (const auto cmd = cap_string(*m, "flash_command")) {
        try {
            wc::run_cmd(*cmd, {path.string()});
            flashed = true;
            reason = "ok";
        } catch (const wc::ApplyError& e) {
            reason = std::string("flash command failed: ") + e.what();
        }
    } else {
        reason = "not implemented: no flash_command declared for this platform";
    }
    c.audit("io.mcu.firmware", version + ": signature ok, " + std::to_string(body.size()) +
                                   " bytes, flashed=" + (flashed ? "true" : "false") + " (" +
                                   reason + ")");
    return json_response({{"flashed", flashed},
                          {"reason", reason},
                          {"version", version},
                          {"bytes_written", body.size()}});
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
