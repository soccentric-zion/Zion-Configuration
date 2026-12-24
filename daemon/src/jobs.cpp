#include "jobs.h"

#include <algorithm>

#include "http.h"
#include "wc/log.h"
#include "wc/process.h"

namespace wcd {

std::string event_payload(const wc::AlertEvent& event, const wc::AlertRule& rule) {
    return dump(Json{{"rule_id", event.rule_id},
                     {"state", Json(event.state)},
                     {"value", event.value},
                     {"ts", event.ts},
                     {"metric", rule.metric},
                     {"comparison", rule.comparison},
                     {"threshold", rule.threshold}});
}

std::string webhook_options(const std::string& payload) {
    return "header = \"Content-Type: application/json\"\ndata-raw = " + wc::curl_quote(payload) +
           "\n";
}

void dispatch_event(const wc::Sysroot& root, const wc::AlertsConfig& alerts,
                    const wc::AlertRule& rule, const wc::AlertEvent& event) {
    if (!root.is_real_root()) return;
    if (std::find(rule.actions.begin(), rule.actions.end(), "webhook") == rule.actions.end() ||
        alerts.webhooks.empty())
        return;
    const std::string options = webhook_options(event_payload(event, rule));
    for (std::size_t i = 0; i < alerts.webhooks.size(); ++i) {
        try {
            wc::run_curl(alerts.webhooks[i], options);
        } catch (const wc::CommandError& e) {
            // The URL can hold a token, so the log names only its place in the list.
            spdlog::warn("alert webhook {} failed: {}", i + 1, e.what());
        }
    }
}

}  // namespace wcd
