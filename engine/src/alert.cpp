#include "wc/alert.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>
#include <system_error>

#include "wc/sqlite.h"

namespace wc {
namespace {

std::string ts_from_secs(std::uint64_t secs) {
    const auto t = static_cast<std::time_t>(secs);
    std::tm tm{};
    char buf[32];
    if (!gmtime_r(&t, &tm) || std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm) == 0)
        return "t=" + std::to_string(secs);
    return buf;
}

std::optional<double> finite(double v) {
    return std::isfinite(v) ? std::optional<double>(v) : std::nullopt;
}

double used_pct(const Mount& m) {
    if (m.total_bytes == 0) return 0.0;
    const auto used = m.total_bytes > m.avail_bytes ? m.total_bytes - m.avail_bytes : 0;
    return static_cast<double>(used) * 100.0 / static_cast<double>(m.total_bytes);
}

std::optional<double> resolve_metric(const std::string& metric, const Vitals& v) {
    constexpr double inf = std::numeric_limits<double>::infinity();
    if (metric == "temp") {
        double best = -inf;
        for (const auto& z : v.temperatures)
            best = std::max(best, static_cast<double>(z.temp_millideg_c) / 1000.0);
        return finite(best);
    }
    if (metric == "temp.throttled") {
        const bool any = std::any_of(v.temperatures.begin(), v.temperatures.end(),
                                     [](const TempZone& z) { return z.throttled; });
        return any ? 1.0 : 0.0;
    }
    if (metric.rfind("temp.", 0) == 0) {
        const std::string zone = metric.substr(5);
        for (const auto& z : v.temperatures)
            if (z.zone == zone) return static_cast<double>(z.temp_millideg_c) / 1000.0;
        return std::nullopt;
    }
    if (metric == "disk.pct") {
        double best = 0.0;
        for (const auto& m : v.mounts) best = std::max(best, used_pct(m));
        return finite(best);
    }
    if (metric == "memory.pct") {
        if (v.mem_total_kb == 0) return std::nullopt;
        const auto used =
            v.mem_total_kb > v.mem_available_kb ? v.mem_total_kb - v.mem_available_kb : 0;
        return static_cast<double>(used) * 100.0 / static_cast<double>(v.mem_total_kb);
    }
    if (metric == "boot.watchdog") {
        std::string reason = v.last_boot_reason.value_or("");
        std::transform(reason.begin(), reason.end(), reason.begin(),
                       [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
        const bool hit = reason.find("watchdog") != std::string::npos ||
                         reason.find("hardware") != std::string::npos;
        return hit ? 1.0 : 0.0;
    }
    if (metric == "cert.*") {
        double best = inf;
        for (const auto& c : v.cert_expiries)
            best = std::min(best, static_cast<double>(c.days_until_expiry));
        return finite(best);
    }
    if (metric.rfind("cert.", 0) == 0) {
        const std::string id = metric.substr(5);
        for (const auto& c : v.cert_expiries)
            if (c.id == id) return static_cast<double>(c.days_until_expiry);
    }
    return std::nullopt;
}

bool compare(double value, const std::string& op, double threshold) {
    constexpr double eps = std::numeric_limits<double>::epsilon();
    if (op == ">") return value > threshold;
    if (op == "<") return value < threshold;
    if (op == ">=") return value >= threshold;
    if (op == "<=") return value <= threshold;
    if (op == "==") return std::fabs(value - threshold) < eps;
    if (op == "!=") return std::fabs(value - threshold) >= eps;
    return false;
}

constexpr double kNoValue = std::numeric_limits<double>::quiet_NaN();

}  // namespace

std::vector<AlertEvent> AlertEngine::evaluate(const std::vector<AlertRule>& rules,
                                              const Vitals& vitals, std::uint64_t now_secs) {
    std::vector<AlertEvent> out;
    for (const auto& rule : rules) {
        if (!rule.enabled) {
            auto& st = states_[rule.id];
            if (st.firing) {
                st = {};
                out.push_back({ts_from_secs(now_secs), rule.id, AlertState::Cleared, kNoValue});
            }
            continue;
        }
        const auto value = resolve_metric(rule.metric, vitals);
        if (!value) continue;  // metric not available this tick
        const bool cond = compare(*value, rule.comparison, rule.threshold);
        auto& st = states_[rule.id];
        if (cond) {
            if (!st.held_since) st.held_since = now_secs;
            const auto held = now_secs > *st.held_since ? now_secs - *st.held_since : 0;
            if (!st.firing && held >= rule.duration_secs) {
                st.firing = true;
                out.push_back({ts_from_secs(now_secs), rule.id, AlertState::Fired, *value});
            }
        } else if (st.firing) {
            st = {};
            out.push_back({ts_from_secs(now_secs), rule.id, AlertState::Cleared, *value});
        } else {
            st.held_since.reset();
        }
    }
    return out;
}

bool AlertEngine::is_firing(const std::string& rule_id) const {
    const auto it = states_.find(rule_id);
    return it != states_.end() && it->second.firing;
}

std::vector<AlertEvent> AlertEngine::clear_all(std::uint64_t now_secs) {
    std::vector<AlertEvent> out;
    for (const auto& [id, st] : states_)
        if (st.firing) out.push_back({ts_from_secs(now_secs), id, AlertState::Cleared, kNoValue});
    states_.clear();
    return out;
}

std::vector<AlertRule> merge_defaults(const std::vector<AlertRule>& defaults,
                                      const std::vector<AlertRule>& user) {
    std::vector<AlertRule> out = user;
    std::set<std::string> ids;
    for (const auto& r : user) ids.insert(r.id);
    for (const auto& d : defaults)
        if (!ids.count(d.id)) out.push_back(d);
    return out;
}

void to_json(Json& j, AlertState v) { j = v == AlertState::Fired ? "fired" : "cleared"; }

void from_json(const Json& j, AlertState& v) {
    if (j == "fired")
        v = AlertState::Fired;
    else if (j == "cleared")
        v = AlertState::Cleared;
    else
        throw JsonError("unknown alert state");
}

void to_json(Json& j, const AlertEvent& v) {
    j = Json{{"ts", v.ts}, {"rule_id", v.rule_id}, {"state", Json(v.state)}, {"value", v.value}};
}

void from_json(const Json& j, AlertEvent& v) {
    expect_object(j);
    required(j, "ts", v.ts);
    required(j, "rule_id", v.rule_id);
    if (!j.contains("state")) throw JsonError("missing field `state`");
    from_json(j.at("state"), v.state);
    required(j, "value", v.value);
}

std::vector<AlertEvent> AlertHistory::read_lines() const {
    std::vector<AlertEvent> out;
    std::istringstream in(try_read_file(path_).value_or(""));
    for (std::string line; std::getline(in, line);) {
        if (trim(line).empty()) continue;
        try {
            out.push_back(parse_as<AlertEvent>(parse_json(line)));
        } catch (const JsonError&) {
            // unreadable lines are skipped
        }
    }
    return out;
}

namespace {

sql::Connection open_history(const fs::path& path) {
    if (path.has_parent_path()) make_dirs(path.parent_path());
    sql::Connection conn(path);
    conn.exec(
        "CREATE TABLE IF NOT EXISTS alert_history ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT, "
        "ts TEXT NOT NULL, rule_id TEXT NOT NULL, state TEXT NOT NULL, value REAL NOT NULL);");
    return conn;
}

}  // namespace

void AlertHistory::record(const AlertEvent& event) const {
    const std::lock_guard disk(disk_);
    {
        const std::lock_guard lock(mu_);
        if (events_) {
            events_->push_back(event);
            if (events_->size() > max_entries_)
                events_->erase(events_->begin(),
                               events_->end() - static_cast<std::ptrdiff_t>(max_entries_));
        }
    }
    store(event);
}

std::vector<AlertEvent> AlertHistory::read_all() const {
    const auto known = [&] {
        const std::lock_guard lock(mu_);
        return events_;
    };
    if (auto events = known()) return *std::move(events);
    const std::lock_guard disk(disk_);
    if (auto events = known()) return *std::move(events);
    auto events = read_disk();
    const std::lock_guard lock(mu_);
    events_ = events;
    return events;
}

void AlertHistory::forget() const {
    const std::lock_guard disk(disk_);
    const std::lock_guard lock(mu_);
    events_.reset();
}

void AlertHistory::store(const AlertEvent& event) const {
    if (is_sqlite()) {
        auto conn = open_history(path_);
        conn.exec("PRAGMA synchronous = NORMAL;");  // the last events may be lost
        // `state` is stored JSON-quoted, as the previous implementation did.
        conn.prepare(
                "INSERT INTO alert_history (ts, rule_id, state, value) VALUES (?1, ?2, ?3, ?4)")
            .bind(1, event.ts)
            .bind(2, event.rule_id)
            .bind(3, Json(event.state).dump())
            .bind_real(4, event.value)
            .run();
        conn.prepare(
                "DELETE FROM alert_history WHERE id NOT IN "
                "(SELECT id FROM alert_history ORDER BY id DESC LIMIT ?1)")
            .bind(1, static_cast<std::int64_t>(max_entries_))
            .run();
        return;
    }
    if (path_.has_parent_path()) make_dirs(path_.parent_path());
    {
        std::ofstream f(path_, std::ios::app | std::ios::binary);
        f << Json(event).dump() << '\n';
        if (!f.flush())
            throw std::system_error(std::make_error_code(std::errc::io_error), path_.string());
    }
    auto all = read_lines();
    if (all.size() <= max_entries_) return;
    std::string text;
    for (auto i = all.size() - max_entries_; i < all.size(); ++i)
        text += Json(all[i]).dump() + "\n";
    write_file(path_, text);
}

std::vector<AlertEvent> AlertHistory::read_disk() const {
    if (!is_sqlite()) return read_lines();
    auto conn = open_history(path_);
    auto st = conn.prepare("SELECT ts, rule_id, state, value FROM alert_history ORDER BY id");
    std::vector<AlertEvent> out;
    while (st.step()) {
        AlertEvent e;
        e.ts = st.text(0);
        e.rule_id = st.text(1);
        from_json(parse_json(st.text(2)), e.state);
        e.value = st.real(3);
        out.push_back(std::move(e));
    }
    return out;
}

}  // namespace wc
