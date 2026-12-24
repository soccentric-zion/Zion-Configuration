#include "jobs.h"

#include <algorithm>

#include "http.h"
#include "wc/log.h"
#include "wc/process.h"

namespace wcd {
namespace {

wc::fs::path stage_payload(const wc::Sysroot& root, const wc::AlertEvent& event,
                           const std::string& payload) {
    const auto dir = root.webconfig_dir() / "alert-out";
    wc::make_dirs(dir);
    std::string name = event.ts;
    for (char& c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '-' || c == '.';
        if (!ok) c = '_';
    }
    const auto path = dir / (name + ".json");
    wc::write_private_file(path, payload);
    return path;
}

void send(const std::string& cmd, const std::vector<std::string>& args, const std::string& what) {
    try {
        wc::run_cmd(cmd, args);
    } catch (const wc::CommandError& e) {
        spdlog::warn("{} failed: {}", what, e.what());
    }
}

}  // namespace

std::string event_payload(const wc::AlertEvent& event, const wc::AlertRule& rule) {
    return dump(Json{{"rule_id", event.rule_id},
                     {"state", Json(event.state)},
                     {"value", event.value},
                     {"ts", event.ts},
                     {"metric", rule.metric},
                     {"comparison", rule.comparison},
                     {"threshold", rule.threshold}});
}

std::vector<std::string> webhook_args(const std::string& url, const wc::fs::path& payload_file) {
    return {"-sS",
            "-m",
            "10",
            "-X",
            "POST",
            "-H",
            "Content-Type: application/json",
            "--data-binary",
            "@" + payload_file.string(),
            url};
}

void dispatch_event(const wc::Sysroot& root, const wc::AlertsConfig& alerts,
                    const wc::AlertRule& rule, const wc::AlertEvent& event) {
    if (!root.is_real_root()) return;
    if (std::find(rule.actions.begin(), rule.actions.end(), "webhook") == rule.actions.end() ||
        alerts.webhooks.empty())
        return;
    const std::string payload = event_payload(event, rule);
    try {
        const auto file = stage_payload(root, event, payload);
        for (const auto& url : alerts.webhooks)
            send("curl", webhook_args(url, file), "alert webhook POST to " + url);
    } catch (const std::exception& e) {
        spdlog::warn("alert dispatch failed: {}", e.what());
    }
}

}  // namespace wcd
