// Alert dispatch and the periodic alert evaluation.
#pragma once
#include <string>
#include <vector>

#include "wc/alert.h"
#include "wc/config.h"
#include "wc/sysroot.h"

namespace wcd {

std::string event_payload(const wc::AlertEvent& event, const wc::AlertRule& rule);
// The curl options that post `payload`.
std::string webhook_options(const std::string& payload);
// Sends the event to the actions the rule asks for. Does nothing off a live root.
void dispatch_event(const wc::Sysroot& root, const wc::AlertsConfig& alerts,
                    const wc::AlertRule& rule, const wc::AlertEvent& event);

}  // namespace wcd
