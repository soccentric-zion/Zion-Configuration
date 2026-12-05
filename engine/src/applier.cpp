#include "wc/applier.h"

#include <system_error>

#include "wc/process.h"

namespace wc {

std::string ApplyOutcome::describe() const {
    if (!provisional) return "Committed";
    return "Provisional { confirm_window_secs: " + std::to_string(confirm_window_secs) + " }";
}

ApplyError ApplyError::validation(const std::string& m) {
    return {Kind::Validation, m, "validation failed at Validate: " + m};
}
ApplyError ApplyError::apply(const std::string& m) {
    return {Kind::Apply, m, "apply failed at Apply: " + m};
}
ApplyError ApplyError::rollback(const std::string& m) {
    return {Kind::Rollback, m, "rollback failed: " + m};
}
ApplyError ApplyError::io(const std::string& m) { return {Kind::Io, m, "io error: " + m}; }
ApplyError ApplyError::dbus(const std::string& m) { return {Kind::Dbus, m, "dbus error: " + m}; }
ApplyError ApplyError::command(const std::string& cmd, std::optional<int> code,
                               const std::string& err) {
    const std::string c = code ? "Some(" + std::to_string(*code) + ")" : "None";
    return {Kind::Command, err, "command `" + cmd + "` failed (exit " + c + "): " + err};
}

std::string run_cmd(const std::string& cmd, const std::vector<std::string>& args) {
    const auto r = run_process(cmd, args);
    if (!r.ok()) throw ApplyError::command(cmd, r.code, r.err);
    return r.out;
}

FileBackup FileBackup::capture(const fs::path& path) {
    FileBackup b{path, std::nullopt};
    try {
        if (fs::exists(path)) b.prior = read_file(path);
    } catch (const std::system_error& e) {
        throw ApplyError::io(e.what());
    }
    return b;
}

void FileBackup::restore() const {
    try {
        if (prior)
            write_file(path, *prior);
        else if (fs::exists(path))
            fs::remove(path);
    } catch (const std::system_error& e) {
        throw ApplyError::io(e.what());
    }
}

}  // namespace wc
