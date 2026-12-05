// The applier interface: validate, apply, rollback against a sysroot.
#pragma once
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "wc/config.h"
#include "wc/sysroot.h"

namespace wc {

enum class ApplyStage { Validate, Apply, Rollback };

// Committed, or provisional with a confirm window that must be acknowledged.
struct ApplyOutcome {
    bool provisional = false;
    std::uint64_t confirm_window_secs = 0;

    static ApplyOutcome committed() { return {}; }
    static ApplyOutcome provisional_for(std::uint64_t secs) { return {true, secs}; }
    // Audit-log text, same as before.
    std::string describe() const;
};

class ApplyError : public std::runtime_error {
public:
    enum class Kind { Validation, Apply, Rollback, Io, Dbus, Command };

    ApplyError(Kind kind, const std::string& message, const std::string& what)
        : std::runtime_error(what), kind_(kind), message_(message) {}

    Kind kind() const { return kind_; }
    const std::string& message() const { return message_; }

    static ApplyError validation(const std::string& m);
    static ApplyError apply(const std::string& m);
    static ApplyError rollback(const std::string& m);
    static ApplyError io(const std::string& m);
    static ApplyError dbus(const std::string& m);
    static ApplyError command(const std::string& cmd, std::optional<int> code,
                              const std::string& err);

private:
    Kind kind_;
    std::string message_;
};

class Applier {
public:
    virtual ~Applier() = default;
    virtual const char* id() const = 0;
    virtual void validate(const Sysroot& root, const Config& config) const = 0;
    virtual ApplyOutcome apply(const Sysroot& root, const Config& config) const = 0;
    virtual void rollback(const Sysroot&) const {}
};

// Runs a command; throws ApplyError::Command on failure, returns stdout.
std::string run_cmd(const std::string& cmd, const std::vector<std::string>& args);

// Prior content of a file written by an applier (single undo level).
struct FileBackup {
    fs::path path;
    std::optional<std::string> prior;

    static FileBackup capture(const fs::path& path);
    void restore() const;
};

}  // namespace wc
