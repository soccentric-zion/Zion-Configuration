// Handler context and the route handlers.
#pragma once
#include <vector>

#include "../app.h"
#include "wc/log.h"

namespace wcd {

struct Ctx {
    AppState& app;
    const Request& req;
    wc::Role role = wc::Role::Viewer;
    std::string user = "unknown";
    std::vector<std::string> params{};

    Engine& engine() const { return *app.engine; }
    const wc::Sysroot& root() const { return app.engine->sysroot; }

    void require_admin(const char* action) const {
        if (!wc::is_admin(role)) throw ApiError::forbidden(wc::role_name(role), action);
    }
    void require_mutate_apps(const char* action) const {
        if (!wc::can_mutate_apps(role)) throw ApiError::forbidden(wc::role_name(role), action);
    }
    void audit(const std::string& action,
               const std::optional<std::string>& detail = std::nullopt) const;
    wc::ApplyOutcome apply_and_audit(const std::string& applier_id) const;

    // The JSON request body; rejects with 415, 400 or 422.
    Json body_json() const;
    template <class T>
    T body_as() const {
        const Json j = body_json();
        try {
            return wc::parse_as<T>(j);
        } catch (const std::exception& e) {
            throw Rejection(422, std::string("Failed to deserialize the JSON body into the "
                                             "target type: ") +
                                     e.what());
        }
    }
    // Named string members of a JSON object body, all required.
    std::vector<std::string> body_strings(const std::vector<const char*>& keys) const;
    std::string query(const char* key) const;  // "" when absent
    std::string required_query(const char* key) const;
};

using Handler = Response (*)(Ctx&);

// Runs an operation of a device service and returns its JSON reply.
Json relay_json(const Ctx& c, const std::string& daemon, const std::string& op,
                const Json& args = Json::object());

#define WC_HANDLER(name) Response name(Ctx& c)
namespace api {
WC_HANDLER(manifest);
WC_HANDLER(schema_section);
namespace system_ {
WC_HANDLER(get);
WC_HANDLER(put);
WC_HANDLER(info);
WC_HANDLER(factory_reset);
WC_HANDLER(list_users);
WC_HANDLER(create_user);
WC_HANDLER(list_groups);
WC_HANDLER(create_group);
WC_HANDLER(delete_group);
WC_HANDLER(add_group_member);
WC_HANDLER(remove_group_member);
WC_HANDLER(delete_user);
WC_HANDLER(set_role);
WC_HANDLER(change_password);
}  // namespace system_
namespace settings {
WC_HANDLER(get);
WC_HANDLER(put);
WC_HANDLER(pending);
WC_HANDLER(status);
WC_HANDLER(confirm);
}  // namespace settings
namespace network {
WC_HANDLER(get);
WC_HANDLER(connectivity_test);
Json enumerate_live(const wc::Sysroot& root);
// The IPv4 default gateway in the text of /proc/net/route.
std::optional<std::string> parse_default_gateway(const std::string& route_table);
}  // namespace network
namespace services {
WC_HANDLER(list);
WC_HANDLER(start);
WC_HANDLER(stop);
WC_HANDLER(restart);
WC_HANDLER(get_mqtt);
WC_HANDLER(put_mqtt);
WC_HANDLER(test_mqtt);
WC_HANDLER(schemas);
WC_HANDLER(get_app_settings);
WC_HANDLER(put_app_settings);
}  // namespace services
namespace hq {
WC_HANDLER(link);
WC_HANDLER(pair);
WC_HANDLER(unpair);
}  // namespace hq
namespace updates {
WC_HANDLER(status);
WC_HANDLER(action);
WC_HANDLER(upload_start);
WC_HANDLER(upload_piece);
WC_HANDLER(upload_status);
WC_HANDLER(upload_cancel);
WC_HANDLER(get_ota);
WC_HANDLER(put_ota);
WC_HANDLER(ota_check);
WC_HANDLER(get_backup_config);
WC_HANDLER(put_backup_config);
WC_HANDLER(backup_check);
WC_HANDLER(backup);
WC_HANDLER(backup_encrypted);
WC_HANDLER(restore);
WC_HANDLER(diagnostics);
void redact_secrets(wc::Config& cfg, const wc::Schema& schema);
}  // namespace updates
namespace monitoring {
WC_HANDLER(vitals);
WC_HANDLER(emmc_wear);
WC_HANDLER(tiles);
WC_HANDLER(get_telemetry);
WC_HANDLER(put_telemetry);
}  // namespace monitoring
namespace logs {
WC_HANDLER(read);
WC_HANDLER(sources);
WC_HANDLER(get_config);
WC_HANDLER(put_config);
WC_HANDLER(audit_log);
WC_HANDLER(follow);
// The newest `limit` lines of a source, at `min_level` or above.
Json tail(const Ctx& c, const std::string& source, const std::string& min_level, std::size_t limit);
}  // namespace logs
namespace alerts {
WC_HANDLER(get);
WC_HANDLER(put);
WC_HANDLER(history);
}  // namespace alerts
namespace security {
WC_HANDLER(get);
WC_HANDLER(put);
WC_HANDLER(generate_csr);
WC_HANDLER(upload_tls_identity);
WC_HANDLER(trust);
WC_HANDLER(certs);
WC_HANDLER(upload_cert);
WC_HANDLER(delete_cert);
}  // namespace security
namespace io {
WC_HANDLER(get);
WC_HANDLER(put);
WC_HANDLER(usb_devices);
WC_HANDLER(pci_devices);
WC_HANDLER(i2c_devices);
WC_HANDLER(spi_devices);
WC_HANDLER(apply_can);
WC_HANDLER(apply_serial);
WC_HANDLER(toggle_gpio);
WC_HANDLER(i2c_scan);
WC_HANDLER(mcu);
WC_HANDLER(mcu_firmware);
WC_HANDLER(platform_panel);
Json parse_lsusb(const std::string& output);
Json parse_lspci(const std::string& output);
Json parse_i2cdetect(unsigned bus, const std::string& output);
std::optional<std::pair<unsigned, unsigned>> parse_spidev_name(const std::string& name);
std::optional<std::pair<std::string, std::string>> parse_gpio_device(const std::string& device);
}  // namespace io
}  // namespace api
#undef WC_HANDLER

// Small text helpers shared by the handlers.
std::vector<std::string> split_lines(const std::string& text);
std::vector<std::string> split_words(const std::string& text);
bool starts_with(const std::string& s, const std::string& prefix);
std::vector<std::string> dir_names(const wc::fs::path& dir);

}  // namespace wcd
