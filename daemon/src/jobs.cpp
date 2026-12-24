#include "jobs.h"

#include "backends.h"
#include "http.h"
#include "wc/applier.h"
#include "wc/log.h"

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
    } catch (const wc::ApplyError& e) {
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

std::string mqtt_topic(const std::string& base, const std::string& rule_id) {
    std::string b = base;
    while (!b.empty() && b.back() == '/') b.pop_back();
    return b + "/" + rule_id;
}

std::vector<std::string> mqtt_args(const wc::MqttConfig& cfg, const std::string& topic,
                                   const wc::fs::path& payload_file) {
    const std::string host = cfg.host.value_or("");
    if (host.empty()) return {};
    std::vector<std::string> args = {"-h", host,  "-p", std::to_string(cfg.port.value_or(1883)),
                                     "-t", topic, "-f", "@" + payload_file.string()};
    if (cfg.tls) {
        args.push_back("--cafile");
        args.push_back("/etc/ssl/certs/ca-certificates.crt");
    }
    if (cfg.username) {
        args.push_back("-u");
        args.push_back(*cfg.username);
    }
    if (cfg.password) {
        args.push_back("-P");
        args.push_back(*cfg.password);
    }
    return args;
}

void dispatch_event(const wc::Sysroot& root, const wc::AlertsConfig& alerts,
                    const wc::MqttConfig& mqtt, const wc::AlertRule& rule,
                    const wc::AlertEvent& event) {
    if (!root.is_real_root()) return;
    bool webhook = false;
    bool publish = false;
    for (const auto& a : rule.actions) {
        webhook = webhook || a == "webhook";
        publish = publish || a == "mqtt";
    }
    if (!webhook && !publish) return;
    const std::string payload = event_payload(event, rule);
    try {
        if (webhook && !alerts.webhooks.empty()) {
            const auto file = stage_payload(root, event, payload);
            for (const auto& url : alerts.webhooks)
                send("curl", webhook_args(url, file), "alert webhook POST to " + url);
        }
        const std::string base = alerts.mqtt_event_topic.value_or("");
        if (publish && !base.empty() && mqtt.enabled) {
            const auto file = stage_payload(root, event, payload);
            const auto topic = mqtt_topic(base, event.rule_id);
            const auto args = mqtt_args(mqtt, topic, file);
            if (!args.empty()) send("mosquitto_pub", args, "alert MQTT publish to " + topic);
        }
    } catch (const std::exception& e) {
        spdlog::warn("alert dispatch failed: {}", e.what());
    }
}

}  // namespace wcd
