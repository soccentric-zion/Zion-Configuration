// Alert dispatch and the periodic alert evaluation.
#pragma once
#include <string>
#include <vector>

#include "wc/alert.h"
#include "wc/config.h"
#include "wc/sysroot.h"

namespace wcd {

std::string event_payload(const wc::AlertEvent& event, const wc::AlertRule& rule);
std::vector<std::string> webhook_args(const std::string& url, const wc::fs::path& payload_file);
std::string mqtt_topic(const std::string& base, const std::string& rule_id);
// Empty when no broker host is configured.
std::vector<std::string> mqtt_args(const wc::MqttConfig& cfg, const std::string& topic,
                                   const wc::fs::path& payload_file);
// Sends the event to the actions the rule asks for. Does nothing off a live root.
void dispatch_event(const wc::Sysroot& root, const wc::AlertsConfig& alerts,
                    const wc::MqttConfig& mqtt, const wc::AlertRule& rule,
                    const wc::AlertEvent& event);

}  // namespace wcd
