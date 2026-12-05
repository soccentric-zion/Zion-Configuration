#include "backends.h"

#include <systemd/sd-bus.h>

#include <cstring>

#include "wc/applier.h"
#include "wc/log.h"
#include "wc/process.h"

namespace wcd {
namespace {

struct BusClose {
    void operator()(sd_bus* b) const { sd_bus_flush_close_unref(b); }
};
using Bus = std::unique_ptr<sd_bus, BusClose>;

Bus open_bus() {
    sd_bus* raw = nullptr;
    const int rc = sd_bus_open_system(&raw);
    if (rc < 0) throw SystemdError(std::string("dbus error: ") + std::strerror(-rc));
    return Bus(raw);
}

std::string run(const std::string& cmd, const std::vector<std::string>& args) {
    try {
        return wc::run_cmd(cmd, args);
    } catch (const wc::ApplyError& e) {
        throw SystemdError(std::string("dbus error: ") + e.what());
    }
}

class DbusSystemd : public Systemd {
public:
    UnitState status(const std::string& unit) override {
        const std::string out = run(
            "systemctl", {"show", unit, "--property=LoadState,ActiveState,SubState,UnitFileState"});
        UnitState st;
        st.unit = unit;
        std::size_t pos = 0;
        while (pos < out.size()) {
            auto end = out.find('\n', pos);
            if (end == std::string::npos) end = out.size();
            const std::string line = out.substr(pos, end - pos);
            pos = end + 1;
            const auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = line.substr(0, eq);
            const std::string value = line.substr(eq + 1);
            if (key == "LoadState") st.load = value;
            if (key == "ActiveState") st.active = value;
            if (key == "SubState") st.sub = value;
            if (key == "UnitFileState") st.enabled = value == "enabled";
        }
        return st;
    }
    void start(const std::string& unit) override { manager("StartUnit", unit); }
    void stop(const std::string& unit) override { manager("StopUnit", unit); }
    void restart(const std::string& unit) override { manager("RestartUnit", unit); }
    void enable(const std::string& unit) override { run("systemctl", {"enable", unit}); }
    void disable(const std::string& unit) override { run("systemctl", {"disable", unit}); }
    std::string journal_tail(const std::string& unit, std::size_t n) override {
        return run("journalctl", {"-u", unit, "-n" + std::to_string(n), "--no-pager"});
    }

private:
    static void manager(const char* method, const std::string& unit) {
        const Bus bus = open_bus();
        sd_bus_error error = SD_BUS_ERROR_NULL;
        const int rc =
            sd_bus_call_method(bus.get(), "org.freedesktop.systemd1", "/org/freedesktop/systemd1",
                               "org.freedesktop.systemd1.Manager", method, &error, nullptr, "ss",
                               unit.c_str(), "replace");
        const std::string why = error.message ? error.message : std::strerror(-rc);
        sd_bus_error_free(&error);
        if (rc < 0) throw SystemdError("dbus error: " + why);
    }
};

}  // namespace

void to_json(wc::Json& j, const UnitState& v) {
    j = wc::Json{{"unit", v.unit},
                 {"load", v.load},
                 {"active", v.active},
                 {"sub", v.sub},
                 {"enabled", v.enabled}};
}

std::unique_ptr<Systemd> make_systemd(const wc::Sysroot& root) {
    if (root.is_real_root()) {
        try {
            open_bus();
            return std::make_unique<DbusSystemd>();
        } catch (const SystemdError& e) {
            spdlog::warn("system bus connect failed; using mock: {}", e.what());
        }
    }
    return std::make_unique<MockSystemd>();
}

std::unique_ptr<wc::UpdateBackend> make_update_backend(const wc::Sysroot& root) {
    const bool real = root.is_real_root();
    const bool rauc = wc::run_process("rauc", {"--version"}).started;
    if (real && rauc) return std::make_unique<wc::RaucUpdateBackend>();
    if (real)
        spdlog::warn(
            "real root but rauc is unavailable — falling back to a mock update backend "
            "with fabricated slot data; OS update status/install will not reflect reality");
    return std::make_unique<wc::MockUpdateBackend>(std::vector<wc::SlotStatus>{
        {"A", "1.0.0", true, true, "good"}, {"B", "0.9.0", false, false, "unknown"}});
}

}  // namespace wcd
