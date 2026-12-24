// Logs of the device, kept by its log service, and the audit log of this UI.
#include <algorithm>
#include <iterator>

#include "../settings.h"
#include "api.h"
#include "wc/yaml.h"

namespace wcd::api::logs {
namespace {

constexpr const char* kDaemon = "logmanager";
constexpr const char* kLevels[] = {"TRACE", "DEBUG", "INFO", "WARNING", "ERROR", "CRITICAL"};
constexpr std::size_t kMaxLines = 1000;  // the log service returns no more
constexpr auto kFollowTime = std::chrono::minutes(10);
constexpr int kIdlePerKeepAlive = 25;  // istate reports idle about 5 times a second

// Position in kLevels, or its size for an unknown name.
std::size_t level_index(const std::string& name) {
    return static_cast<std::size_t>(std::find(std::begin(kLevels), std::end(kLevels), name) -
                                    std::begin(kLevels));
}

Json line_json(const std::string& source, const std::string& level, const std::string& message,
               std::uint64_t mono_ns) {
    return {{"source", source},
            {"level", level},
            {"message", message},
            {"uptime_ms", mono_ns / 1'000'000}};
}

// What the browser sees of the log service's settings. Kind and path stay out:
// a path from the browser could make the service read any file.
Json shown_config(const Json& doc) {
    Json sources = Json::array();
    for (const auto& s : doc.value("sources", Json::array())) {
        Json row = {{"name", s.value("name", "")}};
        for (const char* key : {"level", "rotate_size_bytes", "retention_files", "retention_age_s"})
            if (s.contains(key)) row[key] = s[key];
        sources.push_back(row);
    }
    return {{"budget_bytes", doc.value("budget_bytes", Json(nullptr))}, {"sources", sources}};
}

Json load_config(const Ctx& c) {
    const Json doc = wc::yaml_to_json(c.app.istate->get_config(kDaemon).yaml());
    if (!doc.is_object())
        throw wc::IstateError(wc::IstateError::Kind::Internal,
                              "the device service sent unreadable log settings");
    return doc;
}

// The live stream has severities, not levels; ERROR is sent as minor or major.
const char* level_name(instr::common::Severity s) {
    switch (s) {
        case instr::common::SEV_CRITICAL:
            return "CRITICAL";
        case instr::common::SEV_MAJOR:
        case instr::common::SEV_MINOR:
            return "ERROR";
        case instr::common::SEV_WARNING:
            return "WARNING";
        default:
            return "INFO";
    }
}

// The `level` of the query, INFO when absent.
std::string wanted_level(const Ctx& c) {
    std::string level = c.query("level");
    if (level.empty()) level = "INFO";
    if (level_index(level) == std::size(kLevels)) throw ApiError::bad_request("unknown level");
    return level;
}

}  // namespace

Json tail(const Ctx& c, const std::string& source, const std::string& min_level,
          std::size_t limit) {
    Json args = {{"min_level", min_level}};
    if (!source.empty()) args["sources"] = source;
    const Json reply = relay_json(c, kDaemon, "tail", args);
    std::vector<Json> lines;
    for (const auto& l : reply) {
        const std::string level = l.value("level", "");
        const auto index = level_index(level);
        if (index < level_index(min_level)) continue;
        lines.push_back(line_json(l.value("source", ""), level, l.value("message", ""),
                                  static_cast<std::uint64_t>(l.value("mono_ns", 0.0))));
    }
    if (lines.size() > limit)
        lines.erase(lines.begin(), lines.end() - static_cast<std::ptrdiff_t>(limit));
    return lines;
}

Response read(Ctx& c) {
    std::size_t limit = 200;
    if (const std::string s = c.query("limit"); !s.empty()) {
        if (s.size() > 6 || s.find_first_not_of("0123456789") != std::string::npos)
            throw Rejection(400, "Failed to deserialize query string: limit");
        limit = std::min<std::size_t>(std::stoul(s), kMaxLines);
    }
    return json_response({{"lines", tail(c, c.query("source"), wanted_level(c), limit)}});
}

Response sources(Ctx& c) { return json_response(relay_json(c, kDaemon, "sources")); }

// New lines as they are written, until the browser leaves.
Response follow(Ctx& c) {
    instr::istate::TailSpec spec;
    if (const std::string source = c.query("source"); !source.empty()) spec.add_sources(source);
    spec.set_min_level(wanted_level(c));
    return event_stream(c, [&istate = *c.app.istate, spec](const SendEvent& send) {
        int idle = 0;
        const auto on_line = [&](const instr::logmanager::TailLine& l) {
            return send(
                "event: line\ndata: " +
                dump(line_json(l.source(), level_name(l.level()), l.message(), l.ts().mono_ns())) +
                "\n\n");
        };
        const auto on_idle = [&] {
            if (++idle % kIdlePerKeepAlive != 0) return true;
            return send(": keep-alive\n\n");
        };
        try {
            istate.stream_logs(spec, kFollowTime, on_line, on_idle);
        } catch (const wc::IstateError& e) {
            send("event: failure\ndata: " + dump(Json(e.what())) + "\n\n");
        }
    });
}

Response get_config(Ctx& c) {
    Json out = shown_config(load_config(c));
    out["apply"] = apply_json(progress_of(*c.app.istate, kDaemon));
    return json_response(out);
}

Response put_config(Ctx& c) {
    const Json req = c.body_json();
    c.require_admin("logs.put");
    if (!req.is_object()) throw ApiError::bad_request("expected an object");
    Json patch = Json::object();
    for (const auto& [key, value] : req.items()) {
        if (key == "budget_bytes")
            patch[key] = value;
        else if (key != "sources" || !value.is_array())
            throw ApiError::bad_request("unknown log setting: " + key);
    }
    if (req.contains("sources")) {
        // Lists are replaced as a whole: start from the stored one.
        Json stored = load_config(c).value("sources", Json::array());
        for (const auto& change : req["sources"]) {
            if (!change.is_object()) throw ApiError::bad_request("a log source must be an object");
            const auto entry = std::find_if(stored.begin(), stored.end(), [&](const Json& s) {
                return s.contains("name") && change.contains("name") && s["name"] == change["name"];
            });
            if (entry == stored.end()) throw ApiError::bad_request("unknown log source");
            for (const auto& [key, value] : change.items()) {
                if (key == "name") continue;
                if (key != "level" && key != "rotate_size_bytes" && key != "retention_files" &&
                    key != "retention_age_s")
                    throw ApiError::bad_request("cannot change " + key + " of a log source");
                (*entry)[key] = value;
            }
        }
        patch["sources"] = stored;
    }
    throw_if_refused(c.app.istate->set_config(kDaemon, dump(patch), c.user));
    const Progress p = wait_applied(*c.app.istate, kDaemon);
    c.audit("logs.put", p.state == "applied" ? "" : "stored, " + p.state);
    if (p.state == "failed") throw ApiError(502, not_in_effect(p));
    Json out = shown_config(load_config(c));
    out["apply"] = apply_json(p);
    return json_response(out, p.state == "applied" ? 200 : 202);
}

Response audit_log(Ctx& c) {
    std::vector<wc::AuditEntry> entries;
    try {
        entries = c.app.audit->read_all();
    } catch (const std::exception&) {
        // reported as empty
    }
    return json_response(wc::encode(entries));
}

}  // namespace wcd::api::logs
