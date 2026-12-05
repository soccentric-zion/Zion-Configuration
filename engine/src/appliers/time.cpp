#include "util.h"
#include "wc/appliers.h"

namespace wc {

using namespace detail;

namespace {
const char* kDropin = "/etc/systemd/timesyncd.conf.d/webconfig.conf";

void check_ntp_server(const std::string& server) {
    const auto s = trim(server);
    if (s.empty()) throw invalid("ntp_servers contains an empty entry");
    if (!only(s, ".:-")) throw invalid("ntp_servers entry has invalid characters: " + server);
}

void check_timezone(const Sysroot& root, const std::string& tz) {
    if (tz.empty() || !only(tz, "/_-")) throw invalid("invalid timezone characters: " + tz);
    if (root.is_real_root() && !fs::exists(root.join("/usr/share/zoneinfo/" + tz)))
        throw invalid("unknown timezone: " + tz);
}

void check_manual(const std::string& s) {
    const auto t = trim(s);
    if (t.size() < 19 || t[4] != '-' || t[7] != '-' || t[10] != ' ' || t[13] != ':' || t[16] != ':')
        throw invalid("manual_datetime must be 'YYYY-MM-DD HH:MM:SS', got \"" + s + "\"");
}

const char* tf(bool b) { return b ? "true" : "false"; }
}  // namespace

void TimeApplier::validate(const Sysroot& root, const Config& config) const {
    const auto& t = config.system.time;
    for (const auto& s : config.system.ntp_servers) check_ntp_server(s);
    if (t.timezone) check_timezone(root, *t.timezone);
    if (t.manual_datetime) {
        check_manual(*t.manual_datetime);
        if (t.ntp_enabled || t.ptp_enabled || t.gps_enabled)
            throw invalid(
                "manual_datetime requires NTP, PTP, and GPS synchronization to be disabled");
    }
    if (int(t.ntp_enabled) + int(t.ptp_enabled) + int(t.gps_enabled) > 1)
        throw invalid("NTP, PTP, and GPS cannot be enabled together");
    if (t.ptp_enabled) {
        const auto iface = t.ptp_interface.value_or("");
        if (iface.empty() || !only(iface, "_-."))
            throw invalid("PTP requires a valid network interface");
        if (t.ptp_domain && *t.ptp_domain > 127)
            throw invalid("PTP domain must be between 0 and 127");
    }
    if (t.gps_enabled) {
        const std::pair<const char*, const OptString*> devices[] = {{"GPS", &t.gps_device},
                                                                    {"GPS PPS", &t.gps_pps_device}};
        for (const auto& [label, path] : devices)
            if (*path && ((*path)->empty() || !only(**path, "/_-.:")))
                throw invalid(std::string(label) + " device path is invalid");
        if (!t.gps_device) throw invalid("GPS requires a device path");
    }
}

ApplyOutcome TimeApplier::apply(const Sysroot& root, const Config& config) const {
    const auto& t = config.system.time;
    const bool live = root.is_real_root();
    if (t.timezone) {
        check_timezone(root, *t.timezone);
        if (live) run_cmd("timedatectl", {"set-timezone", *t.timezone});
    }
    if (t.manual_datetime) {
        check_manual(*t.manual_datetime);
        if (live) {
            run_cmd("timedatectl", {"set-ntp", "false"});
            run_cmd("timedatectl", {"set-time", *t.manual_datetime});
        }
    }
    if (t.ptp_enabled) {
        if (t.ptp_interface && live) {
            run_cmd("systemctl", {"restart", "ptp4l@" + *t.ptp_interface + ".service"});
            run_cmd("systemctl", {"restart", "phc2sys.service"});
        }
    } else if (live) {
        try_cmd("systemctl", {"stop", "phc2sys.service"});
    }
    if (t.gps_enabled) {
        if (live) {
            run_cmd("systemctl", {"restart", "gpsd.service"});
            run_cmd("systemctl", {"restart", "chrony.service"});
        }
    } else if (live) {
        try_cmd("systemctl", {"stop", "gpsd.service"});
    }

    // NTP server drop-in.
    for (const auto& s : config.system.ntp_servers) check_ntp_server(s);
    const auto path = root.join(kDropin);
    const auto backup = FileBackup::capture(path);
    if (config.system.ntp_servers.empty()) {
        remove_if_exists(path);
    } else {
        std::vector<std::string> servers;
        for (const auto& s : config.system.ntp_servers) servers.push_back(trim(s));
        write_with_parents(path, "[Time]\nNTP=" + join(servers, " ") + "\n");
    }
    {
        const std::lock_guard<std::mutex> lock(mu_);
        dropin_ = backup;
    }

    if (live) {
        if (t.ntp_enabled && !t.ptp_enabled)
            try_cmd("systemctl", {"restart", "systemd-timesyncd.service"});
        run_cmd("timedatectl", {"set-ntp", tf(t.ntp_enabled && !t.ptp_enabled)});
    }
    const std::lock_guard<std::mutex> lock(mu_);
    last_ = Snapshot{t.timezone, t.ntp_enabled, t.ptp_enabled, t.ptp_interface, t.gps_enabled};
    return ApplyOutcome::committed();
}

void TimeApplier::rollback(const Sysroot& root) const {
    const std::lock_guard<std::mutex> lock(mu_);
    const bool live = root.is_real_root();
    if (dropin_) {
        const auto b = std::move(*dropin_);
        dropin_.reset();
        b.restore();
        if (live) try_cmd("systemctl", {"restart", "systemd-timesyncd.service"});
    }
    if (!last_) return;
    const auto prev = std::move(*last_);
    last_.reset();
    if (!live) return;
    if (prev.timezone) run_cmd("timedatectl", {"set-timezone", *prev.timezone});
    run_cmd("timedatectl", {"set-ntp", tf(prev.ntp)});
    if (prev.ptp) {
        if (prev.ptp_interface)
            try_cmd("systemctl", {"restart", "ptp4l@" + *prev.ptp_interface + ".service"});
        try_cmd("systemctl", {"restart", "phc2sys.service"});
    } else {
        try_cmd("systemctl", {"stop", "phc2sys.service"});
    }
    if (prev.gps) {
        try_cmd("systemctl", {"restart", "gpsd.service"});
        try_cmd("systemctl", {"restart", "chrony.service"});
    } else {
        try_cmd("systemctl", {"stop", "gpsd.service"});
    }
}

}  // namespace wc
