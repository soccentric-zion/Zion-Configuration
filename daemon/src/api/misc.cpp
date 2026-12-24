// Manifest, schemas, monitoring and alerts.
#include <set>

#include "api.h"
#include "wc/monitoring.h"

namespace wcd::api {

Response manifest(Ctx& c) { return json_response(Json(c.app.manifest)); }

Response schema_section(Ctx& c) {
    for (const auto& [id, d] : c.app.schema.descriptors())
        if (id == c.params[0]) return json_response({{"id", id}, {"descriptor", Json(d)}});
    throw ApiError::not_found();
}

namespace monitoring {

Response vitals(Ctx& c) { return json_response(Json(wc::read_vitals(c.root()))); }

Response emmc_wear(Ctx& c) {
    const auto& dev = c.params[0];
    // A device name, never a path.
    const bool plain =
        dev.find('/') == std::string::npos && dev != ".." && dev != "." && !starts_with(dev, "-");
    const auto wear = plain ? wc::read_emmc_wear(c.root(), dev) : std::nullopt;
    return json_response(
        {{"dev", dev}, {"life_time_estimate", wear ? Json(*wear) : Json(nullptr)}});
}

Response tiles(Ctx& c) { return json_response(wc::encode(c.app.manifest.dashboard_tiles)); }

Response get_telemetry(Ctx& c) {
    return json_response(Json(c.engine().load().monitoring.telemetry));
}

Response put_telemetry(Ctx& c) {
    const auto req = c.body_as<wc::TelemetryConfig>();
    c.require_admin("monitoring.telemetry.put");
    const auto cfg = c.engine().update([&](wc::Config& cur) { cur.monitoring.telemetry = req; });
    c.audit("monitoring.telemetry.put");
    return json_response(Json(cfg.monitoring.telemetry));
}

}  // namespace monitoring

namespace alerts {
namespace {

std::vector<wc::AlertEvent> read_history(const Ctx& c) {
    try {
        return c.app.alert_history().read_all();
    } catch (const std::exception&) {
        return {};
    }
}

void validate(const wc::AlertsConfig& cfg) {
    std::set<std::string> seen;
    for (const auto& r : cfg.rules) {
        if (r.id.empty()) throw ApiError::bad_request("rule id empty");
        if (r.metric.empty()) throw ApiError::bad_request("rule " + r.id + " metric empty");
        static const std::set<std::string> ops = {">", "<", ">=", "<=", "==", "!="};
        if (!ops.count(r.comparison))
            throw ApiError::bad_request("rule " + r.id + " bad comparison");
        for (const auto& a : r.actions)
            if (a != "ui" && a != "webhook" && a != "mqtt")
                throw ApiError::bad_request("rule " + r.id + " bad action " + a);
        if (!seen.insert(r.id).second)
            throw ApiError::bad_request("duplicate alert rule id " + r.id);
    }
    for (const auto& url : cfg.webhooks)
        if (!starts_with(url, "http://") && !starts_with(url, "https://"))
            throw ApiError::bad_request("webhook URL must be http(s): " + url);
}

}  // namespace

Response get(Ctx& c) {
    const auto cfg = c.engine().load();
    const Json alerts = Json(cfg.alerts);
    return json_response({{"enabled", cfg.alerts.enabled},
                          {"rules", alerts.at("rules")},
                          {"default_rules", wc::encode(c.app.manifest.default_alert_rules)},
                          {"webhooks", cfg.alerts.webhooks},
                          {"mqtt_event_topic", wc::encode(cfg.alerts.mqtt_event_topic)},
                          {"history", wc::encode(read_history(c))}});
}

Response put(Ctx& c) {
    const auto req = c.body_as<wc::AlertsConfig>();
    c.require_admin("alerts.put");
    validate(req);
    const auto cfg = c.engine().update([&](wc::Config& cur) { cur.alerts = req; });
    c.audit("alerts.put");
    return json_response(Json(cfg.alerts));
}

Response history(Ctx& c) { return json_response(wc::encode(read_history(c))); }

}  // namespace alerts
}  // namespace wcd::api
