// Threshold rules evaluated against vitals, plus the fired/cleared history.
#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "wc/config.h"
#include "wc/monitoring.h"

namespace wc {

enum class AlertState { Fired, Cleared };

struct AlertEvent {
    std::string ts;
    std::string rule_id;
    AlertState state = AlertState::Fired;
    double value = 0.0;  // NaN (JSON null) when a rule is cleared without a reading
};

void to_json(Json& j, AlertState v);
void from_json(const Json& j, AlertState& v);
void to_json(Json& j, const AlertEvent& v);
void from_json(const Json& j, AlertEvent& v);

class AlertEngine {
public:
    std::vector<AlertEvent> evaluate(const std::vector<AlertRule>& rules, const Vitals& vitals,
                                     std::uint64_t now_secs);
    bool is_firing(const std::string& rule_id) const;
    std::vector<AlertEvent> clear_all(std::uint64_t now_secs);

private:
    struct RuleState {
        std::optional<std::uint64_t> held_since;
        bool firing = false;
    };
    std::map<std::string, RuleState> states_;
};

// User rules, followed by the defaults whose id the user did not override.
std::vector<AlertRule> merge_defaults(const std::vector<AlertRule>& defaults,
                                      const std::vector<AlertRule>& user);

// A path ending in ".db" is SQLite, anything else is JSON lines. Throws on I/O errors.
// Thread-safe. Kept in memory once read, so that reading never waits for the
// disk; an event is listed before it is stored.
class AlertHistory {
public:
    AlertHistory(fs::path path, std::size_t max_entries)
        : path_(std::move(path)), max_entries_(max_entries) {}

    void record(const AlertEvent& event) const;
    std::vector<AlertEvent> read_all() const;
    void forget() const;  // the file was changed by others: read it again
    const fs::path& path() const { return path_; }

private:
    bool is_sqlite() const { return path_.extension() == ".db"; }
    std::vector<AlertEvent> read_lines() const;
    std::vector<AlertEvent> read_disk() const;
    void store(const AlertEvent& event) const;
    mutable std::mutex disk_;  // held while reading or changing the file
    mutable std::mutex mu_;    // guards `events_`, never held during disk access
    mutable std::optional<std::vector<AlertEvent>> events_;
    fs::path path_;
    std::size_t max_entries_;
};

}  // namespace wc
