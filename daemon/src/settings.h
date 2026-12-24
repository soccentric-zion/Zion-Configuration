// The device settings held by istate (its "networkd" document): reading them
// for a browser, changing them, and confirming a change on trial.
#pragma once
#include <chrono>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "wc/istate.h"
#include "wc/json_util.h"

namespace wcd {

struct FieldError {
    std::string path;  // JSON pointer into the settings, e.g. /interfaces/0/name
    std::string message;
};

// Settings that were refused, sent as {"error", "fields": [{path, message}]}.
struct SettingsError : std::runtime_error {
    SettingsError(int s, const std::string& m, std::vector<FieldError> f = {})
        : std::runtime_error(m), status(s), fields(std::move(f)) {}
    int status;
    std::vector<FieldError> fields;
};

// A change istate reverts by itself unless it is confirmed in time.
struct PendingChange {
    std::string id;
    std::chrono::steady_clock::time_point deadline;
};

// What the browser gets, and sends back, in place of a stored secret.
inline constexpr const char* kKeepSecret = "********";

class Settings {
public:
    explicit Settings(wc::IstateClient& istate) : istate_(istate) {}

    // The settings the UI may change, with secrets replaced by kKeepSecret.
    wc::Json view() const;
    // The same with secrets, for an encrypted backup.
    wc::Json with_secrets() const;
    // Changes the given top-level sections. Lists replace the stored ones;
    // kKeepSecret keeps the stored secret of the same network or peer.
    // Returns the change on trial, if this one needs confirmation.
    std::optional<PendingChange> write(wc::Json patch, const std::string& actor);
    // As write, but leaves out what refers to a secret that is not stored.
    // The names of what was left out are added to `skipped`.
    std::optional<PendingChange> restore(wc::Json patch, const std::string& actor,
                                         std::vector<std::string>& skipped);

    std::optional<PendingChange> pending() const;
    void confirm(const std::string& change_id, const std::string& actor);
    // Undoes a change on trial now.
    void revert(const std::string& change_id, const std::string& actor);

private:
    wc::Json load() const;
    std::optional<PendingChange> send(const wc::Json& patch, const std::string& actor);

    wc::IstateClient& istate_;
    mutable std::mutex mu_;
    std::optional<PendingChange> pending_;
};

// {"change_id", "seconds_left"}, or null.
wc::Json pending_json(const std::optional<PendingChange>& p);
// Throws SettingsError if istate refused a change or a part of it.
void throw_if_refused(const instr::istate::SetConfigReply& reply);
// Splits "...: [/path] message; [/path] message;" into its parts.
std::vector<FieldError> parse_field_errors(const std::string& error);

}  // namespace wcd
