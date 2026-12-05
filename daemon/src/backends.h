// systemd access and update-backend selection.
#pragma once
#include <memory>
#include <stdexcept>
#include <string>

#include "wc/json_util.h"
#include "wc/sysroot.h"
#include "wc/update.h"

namespace wcd {

struct SystemdError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct UnitState {
    std::string unit;
    std::string load;
    std::string active;
    std::string sub;
    bool enabled = false;
};
void to_json(wc::Json& j, const UnitState& v);

class Systemd {
public:
    virtual ~Systemd() = default;
    virtual UnitState status(const std::string& unit) = 0;
    virtual void start(const std::string& unit) = 0;
    virtual void stop(const std::string& unit) = 0;
    virtual void restart(const std::string& unit) = 0;
    virtual void enable(const std::string& unit) = 0;
    virtual void disable(const std::string& unit) = 0;
    virtual std::string journal_tail(const std::string& unit, std::size_t n) = 0;
};

class MockSystemd : public Systemd {
public:
    UnitState status(const std::string& unit) override {
        return {unit, "loaded", "active", "running", true};
    }
    void start(const std::string&) override {}
    void stop(const std::string&) override {}
    void restart(const std::string&) override {}
    void enable(const std::string&) override {}
    void disable(const std::string&) override {}
    std::string journal_tail(const std::string&, std::size_t) override { return {}; }
};

// The real client on a live root with a reachable system bus, else the mock.
std::unique_ptr<Systemd> make_systemd(const wc::Sysroot& root);
// RAUC on a live root that has it, else a mock with two example slots.
std::unique_ptr<wc::UpdateBackend> make_update_backend(const wc::Sysroot& root);

}  // namespace wcd
