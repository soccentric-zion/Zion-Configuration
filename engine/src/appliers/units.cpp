// CAN, serial and GPIO appliers: each writes systemd oneshot units.
#include <set>

#include "util.h"
#include "wc/appliers.h"

namespace wc {

using namespace detail;

namespace {
const char* kInstall = "[Install]\nWantedBy=multi-user.target\n";

void check_can(const CanInterface& c) {
    if (c.name.empty()) throw invalid("CAN interface with empty name");
    if (c.bitrate == 0) throw invalid("CAN " + c.name + " bitrate must be > 0");
    if (c.fd && c.data_bitrate == 0)
        throw invalid("CAN-FD " + c.name + " data_bitrate must be > 0");
}

void check_serial(const SerialPort& s) {
    if (s.device.empty()) throw invalid("serial port with empty device");
    if (s.baud == 0) throw invalid("serial " + s.device + " baud must be > 0");
    if (!s.mode.empty() && s.mode != "rs232" && s.mode != "rs485")
        throw invalid("serial " + s.device + " mode must be rs232|rs485, got " + s.mode);
    if (s.owner != "console" && s.owner != "customer" && s.owner != "modbus" &&
        s.owner != "unassigned")
        throw invalid("serial " + s.device +
                      " owner must be console|customer|modbus|unassigned, got " + s.owner);
}

std::string dev_name(const std::string& dev) {
    return starts_with(dev, "/dev/") ? dev.substr(5) : dev;
}

void check_gpio(const GpioPin& p) {
    if (p.name.empty()) throw invalid("GPIO pin with empty name");
    if (p.direction != "in" && p.direction != "out")
        throw invalid("GPIO " + p.name + " direction must be in|out");
}

void restore_all(const Sysroot& root, std::vector<FileBackup>& backups) {
    for (const auto& b : backups) b.restore();
    backups.clear();
    if (root.is_real_root()) try_cmd("systemctl", {"daemon-reload"});
}

fs::path unit_dir(const Sysroot& root) { return root.join("/etc/systemd/system"); }
}  // namespace

std::string render_can_unit(const CanInterface& c) {
    std::string args = "link set " + c.name + " up type can bitrate " +
                       std::to_string(c.bitrate);
    if (c.fd) args += " dbitrate " + std::to_string(c.data_bitrate) + " fd on";
    if (c.listen_only) args += " listen-only";
    if (c.restart_ms > 0) args += " restart-ms " + std::to_string(c.restart_ms);
    return "[Unit]\nDescription=CAN bring-up for " + c.name +
           "\nAfter=network-pre.target\n\n[Service]\nType=oneshot\nRemainAfterExit=yes\n"
           "ExecStart=/sbin/ip " +
           args + "\nExecStop=/sbin/ip link set " + c.name + " down\n\n" + kInstall;
}

std::string render_serial_unit(const SerialPort& s) {
    return "[Unit]\nDescription=Serial baud for " + dev_name(s.device) +
           "\nAfter=systemd-udevd.service\n\n[Service]\nType=oneshot\nRemainAfterExit=yes\n"
           "ExecStart=/bin/stty -F " +
           s.device + " " + std::to_string(s.baud) + "\n\n" + kInstall;
}

void CanApplier::validate(const Sysroot&, const Config& config) const {
    for (const auto& c : config.io.can) check_can(c);
}

ApplyOutcome CanApplier::apply(const Sysroot& root, const Config& config) const {
    const std::lock_guard<std::mutex> lock(mu_);
    backups_.clear();
    if (!config.io.can_enabled) return ApplyOutcome::committed();
    for (const auto& c : config.io.can) {
        const std::string unit = "can-" + c.name + ".service";
        if (!c.enabled) {
            if (root.is_real_root()) {
                try_cmd("systemctl", {"stop", unit});
                try_cmd("systemctl", {"disable", unit});
            }
            continue;
        }
        check_can(c);
        const auto path = unit_dir(root) / unit;
        const auto backup = FileBackup::capture(path);
        write_with_parents(path, render_can_unit(c));
        backups_.push_back(backup);
        if (root.is_real_root()) {
            if (c.up_on_boot) try_cmd("systemctl", {"enable", unit});
            try_cmd("systemctl", {"start", unit});
        }
    }
    return ApplyOutcome::committed();
}

void CanApplier::rollback(const Sysroot& root) const {
    const std::lock_guard<std::mutex> lock(mu_);
    restore_all(root, backups_);
}

void SerialApplier::validate(const Sysroot&, const Config& config) const {
    std::set<std::string> seen;
    for (const auto& s : config.io.serial) {
        check_serial(s);
        if (!seen.insert(s.device).second)
            throw invalid("serial device " + s.device + " claimed twice");
    }
}

ApplyOutcome SerialApplier::apply(const Sysroot& root, const Config& config) const {
    const std::lock_guard<std::mutex> lock(mu_);
    backups_.clear();
    if (!config.io.serial_enabled) return ApplyOutcome::committed();
    for (const auto& s : config.io.serial) {
        const auto dev = dev_name(s.device);
        const std::string unit = "webconfig-serial-" + dev + ".service";
        const std::string getty = "serial-getty@" + dev + ".service";
        const auto path = unit_dir(root) / unit;
        if (!s.enabled) {
            if (root.is_real_root()) {
                for (const auto& u : {getty, unit}) {
                    try_cmd("systemctl", {"stop", u});
                    try_cmd("systemctl", {"disable", u});
                }
            }
            std::error_code ignored;
            fs::remove(path, ignored);
            continue;
        }
        check_serial(s);
        const auto backup = FileBackup::capture(path);
        write_with_parents(path, render_serial_unit(s));
        backups_.push_back(backup);
        if (root.is_real_root()) {
            try_cmd("systemctl", {"enable", unit});
            try_cmd("systemctl", {"start", unit});
            const bool console = s.owner == "console";
            try_cmd("systemctl", {console ? "enable" : "stop", getty});
            try_cmd("systemctl", {console ? "start" : "disable", getty});
        }
    }
    return ApplyOutcome::committed();
}

void SerialApplier::rollback(const Sysroot& root) const {
    const std::lock_guard<std::mutex> lock(mu_);
    restore_all(root, backups_);
}

void GpioApplier::validate(const Sysroot&, const Config& config) const {
    for (const auto& p : config.io.gpio) {
        check_gpio(p);
        bool declared = false;
        for (const auto& m : peripherals_)
            declared = declared || (m.kind == IoKind::Gpio && m.id == p.name);
        if (p.enabled && !declared)
            throw invalid("GPIO " + p.name + " not declared in board manifest");
    }
}

ApplyOutcome GpioApplier::apply(const Sysroot& root, const Config& config) const {
    const std::lock_guard<std::mutex> lock(mu_);
    backups_.clear();
    if (!config.io.gpio_enabled) return ApplyOutcome::committed();
    for (const auto& p : config.io.gpio) {
        const std::string unit = "webconfig-gpio-" + p.name + ".service";
        if (!p.enabled || p.direction != "out") {
            if (root.is_real_root()) {
                try_cmd("systemctl", {"stop", unit});
                try_cmd("systemctl", {"disable", unit});
            }
            continue;
        }
        check_gpio(p);
        const Peripheral* declared = nullptr;
        for (const auto& m : peripherals_)
            if (m.kind == IoKind::Gpio && m.id == p.name) {
                declared = &m;
                break;
            }
        if (!declared) throw invalid("GPIO " + p.name + " not declared in board manifest");
        // Device string form: "gpiochip<N> line <M>".
        const auto parts = split_ws(declared->device);
        if (parts.size() != 3 || parts[1] != "line")
            throw invalid("GPIO " + p.name + " manifest device \"" + declared->device +
                          "\" malformed");
        const bool logical = p.initial_state.value_or(false);
        const int physical = logical != p.active_low ? 1 : 0;
        const auto path = unit_dir(root) / unit;
        const auto backup = FileBackup::capture(path);
        write_with_parents(path, "[Unit]\nDescription=GPIO bring-up for " + p.name +
                                     "\nAfter=sysinit.target\n\n[Service]\nType=simple\n"
                                     "ExecStart=/usr/bin/gpioset --mode=signal " +
                                     parts[0] + " " + parts[2] + "=" + std::to_string(physical) +
                                     "\nRestart=on-failure\n\n" + kInstall);
        backups_.push_back(backup);
        if (root.is_real_root()) {
            try_cmd("systemctl", {"enable", unit});
            try_cmd("systemctl", {"restart", unit});
        }
    }
    return ApplyOutcome::committed();
}

void GpioApplier::rollback(const Sysroot& root) const {
    const std::lock_guard<std::mutex> lock(mu_);
    restore_all(root, backups_);
}

}  // namespace wc
