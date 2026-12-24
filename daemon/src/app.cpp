#include "app.h"

#include <arpa/inet.h>

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <thread>

#include "api/api.h"
#include "jobs.h"
#include "manifests.h"
#include "wc/appliers.h"
#include "wc/crypto.h"

namespace wcd {
namespace {

constexpr std::size_t kMaxTrackedUsernames = 1000;
constexpr std::uint32_t kLockoutThreshold = 10;
constexpr auto kLockoutDuration = std::chrono::seconds(60);
constexpr std::uint64_t kSessionExpiry = 14 * 24 * 3600;
constexpr const char* kAnonymousSession = "AAAAAAAAAAAAAAAAAAAAAA";
constexpr std::size_t kDefaultBodyLimit = 2 * 1024 * 1024;

Response empty_response(int status) {
    Response r;
    r.status = status;
    return r;
}

struct Route {
    const char* method;
    const char* pattern;  // ":" marks a parameter segment
    Handler handler;
    std::size_t body_limit = kDefaultBodyLimit;
};

const std::vector<Route>& routes() {
    namespace a = api;
    static const std::vector<Route> table = {
        {"GET", "/manifest", a::manifest},
        {"GET", "/schemas/:", a::schema_section},
        {"GET", "/system", a::system_::get},
        {"PUT", "/system", a::system_::put},
        {"POST", "/system/apply", a::system_::apply},
        {"GET", "/system/info", a::system_::info},
        {"POST", "/system/reboot", a::system_::reboot},
        {"POST", "/system/shutdown", a::system_::shutdown},
        {"POST", "/system/factory-reset", a::system_::factory_reset},
        {"POST", "/system/root-password", a::system_::root_password},
        {"GET", "/system/users", a::system_::list_users},
        {"POST", "/system/users", a::system_::create_user},
        {"GET", "/system/groups", a::system_::list_groups},
        {"POST", "/system/groups", a::system_::create_group},
        {"DELETE", "/system/groups/:", a::system_::delete_group},
        {"PUT", "/system/groups/:/members/:", a::system_::add_group_member},
        {"DELETE", "/system/groups/:/members/:", a::system_::remove_group_member},
        {"DELETE", "/system/users/:", a::system_::delete_user},
        {"PUT", "/system/users/:/role", a::system_::set_role},
        {"PUT", "/system/users/:/password", a::system_::change_password},
        {"GET", "/network", a::network::get},
        {"GET", "/settings", a::settings::get},
        {"PUT", "/settings", a::settings::put},
        {"GET", "/settings/pending", a::settings::pending},
        {"GET", "/settings/status", a::settings::status},
        {"POST", "/settings/confirm", a::settings::confirm},
        {"POST", "/network/connectivity-test", a::network::connectivity_test},
        {"GET", "/services", a::services::list},
        {"GET", "/services/health", a::services::health_strip},
        {"POST", "/services/:/start", a::services::start},
        {"POST", "/services/:/stop", a::services::stop},
        {"POST", "/services/:/restart", a::services::restart},
        {"PUT", "/services/:/enabled", a::services::set_enabled},
        {"GET", "/services/:/journal", a::services::journal},
        {"GET", "/services/mqtt", a::services::get_mqtt},
        {"PUT", "/services/mqtt", a::services::put_mqtt},
        {"POST", "/services/mqtt/test", a::services::test_mqtt},
        {"GET", "/schemas", a::services::schemas},
        {"GET", "/apps/:/settings", a::services::get_app_settings},
        {"PUT", "/apps/:/settings", a::services::put_app_settings},
        {"GET", "/hq/link", a::hq::link},
        {"POST", "/hq/pair", a::hq::pair, 64 * 1024},
        {"POST", "/hq/unpair", a::hq::unpair},
        {"GET", "/updates/slots", a::updates::slots},
        {"POST", "/updates/install", a::updates::install, 4 * 1024},
        {"POST", "/updates/upload", a::updates::upload, kUploadLimit},
        {"POST", "/updates/confirm", a::updates::confirm},
        {"POST", "/updates/reboot-to-apply", a::updates::reboot_to_apply},
        {"GET", "/updates/ota", a::updates::get_ota},
        {"PUT", "/updates/ota", a::updates::put_ota},
        {"GET", "/updates/ota/check", a::updates::ota_check},
        {"GET", "/updates/backup/config", a::updates::get_backup_config},
        {"PUT", "/updates/backup/config", a::updates::put_backup_config},
        {"GET", "/updates/backup/check", a::updates::backup_check},
        {"GET", "/updates/backup", a::updates::backup},
        {"POST", "/updates/backup", a::updates::backup_encrypted, 4 * 1024},
        {"POST", "/updates/restore", a::updates::restore, 8 * 1024 * 1024},
        {"GET", "/updates/diagnostics", a::updates::diagnostics},
        {"POST", "/updates/factory-reset", a::system_::factory_reset},
        {"GET", "/monitoring/vitals", a::monitoring::vitals},
        {"GET", "/monitoring/emmc/:", a::monitoring::emmc_wear},
        {"GET", "/monitoring/tiles", a::monitoring::tiles},
        {"GET", "/monitoring/telemetry", a::monitoring::get_telemetry},
        {"PUT", "/monitoring/telemetry", a::monitoring::put_telemetry},
        {"GET", "/logs", a::logs::read},
        {"GET", "/logs/sources", a::logs::sources},
        {"GET", "/logs/config", a::logs::get_config},
        {"PUT", "/logs/config", a::logs::put_config},
        {"GET", "/logs/audit", a::logs::audit_log},
        {"GET", "/logs/download", a::logs::download},
        {"GET", "/alerts", a::alerts::get},
        {"PUT", "/alerts", a::alerts::put},
        {"GET", "/alerts/history", a::alerts::history},
        {"GET", "/security", a::security::get},
        {"PUT", "/security", a::security::put},
        {"POST", "/security/csr", a::security::generate_csr},
        {"POST", "/security/tls", a::security::upload_tls_identity, 64 * 1024},
        {"GET", "/security/trust", a::security::trust},
        {"GET", "/security/certs", a::security::certs},
        {"POST", "/security/certs", a::security::upload_cert, 64 * 1024},
        {"DELETE", "/security/certs/:", a::security::delete_cert},
        {"GET", "/io", a::io::get},
        {"PUT", "/io", a::io::put},
        {"GET", "/io/usb", a::io::usb_devices},
        {"GET", "/io/pci", a::io::pci_devices},
        {"GET", "/io/i2c", a::io::i2c_devices},
        {"GET", "/io/spi", a::io::spi_devices},
        {"POST", "/io/can/apply", a::io::apply_can},
        {"POST", "/io/serial/apply", a::io::apply_serial},
        {"POST", "/io/gpio/:/toggle", a::io::toggle_gpio},
        {"POST", "/io/i2c/scan", a::io::i2c_scan},
        {"GET", "/io/mcu", a::io::mcu},
        {"POST", "/io/mcu/firmware", a::io::mcu_firmware, 4 * 1024 * 1024 + 1},
        {"GET", "/io/platform-panel", a::io::platform_panel},
    };
    return table;
}

std::vector<std::string> segments(const std::string& path) {
    std::vector<std::string> out;
    std::size_t start = 1;
    while (start <= path.size()) {
        auto end = path.find('/', start);
        if (end == std::string::npos) end = path.size();
        out.push_back(path.substr(start, end - start));
        start = end + 1;
    }
    return out;
}

struct Match {
    const Route* route = nullptr;
    bool path_exists = false;
    std::vector<std::string> params;
};

// Fixed paths win over paths with parameters.
Match match_route(const std::string& method, const std::string& path) {
    const std::string wanted = method == "HEAD" ? "GET" : method;
    const auto parts = segments(path);
    Match best;
    std::size_t best_params = SIZE_MAX;
    for (const auto& route : routes()) {
        const auto pattern = segments(route.pattern);
        if (pattern.size() != parts.size()) continue;
        std::vector<std::string> params;
        bool ok = true;
        for (std::size_t i = 0; i < parts.size() && ok; ++i) {
            if (pattern[i] == ":" && !parts[i].empty())
                params.push_back(percent_decode(parts[i], false));
            else
                ok = pattern[i] == parts[i];
        }
        if (!ok || params.size() > best_params) continue;
        if (params.size() < best_params) {
            best = {};
            best_params = params.size();
        }
        best.path_exists = true;
        if (wanted == route.method) {
            best.route = &route;
            best.params = std::move(params);
        }
    }
    return best;
}

constexpr const char* kApiPrefix = "/api/v1";

// The part of the path under /api/v1, if it is an API path.
std::optional<std::string> api_path(const std::string& path) {
    const std::string prefix = kApiPrefix;
    if (path.rfind(prefix + "/", 0) != 0) return std::nullopt;
    return path.substr(prefix.size());
}

struct Authenticated {
    std::string id;
    Session session;
};

std::string session_cookie(const Request& req) {
    const auto it = req.cookies.find("id");
    return it == req.cookies.end() ? std::string() : it->second;
}

// Session check with the configured idle timeout; refreshes last_seen.
Authenticated authenticate(AppState& app, const Request& req) {
    const std::string id = session_cookie(req);
    const auto session = app.sessions.get(id);
    if (!session) throw ApiError::unauthorized();
    std::uint64_t idle = 900;
    try {
        idle = app.engine->load().security.idle_timeout_secs();
    } catch (const wc::StoreError&) {
        // keep the default
    }
    const std::uint64_t now = now_secs();
    if (session->last_seen && now > *session->last_seen && now - *session->last_seen > idle) {
        app.sessions.erase(id);
        throw ApiError::unauthorized();
    }
    app.sessions.set_last_seen(id, now);
    return {id, *session};
}

void check_csrf(const Request& req, const std::string& session_id) {
    if (req.method == "GET" || req.method == "HEAD" || req.method == "OPTIONS") return;
    if (req.header("x-csrf-token") != csrf_token(session_id))
        throw ApiError::bad_request("missing or invalid CSRF token");
}

std::string cookie_header(const std::string& id) {
    return "id=" + id + "; HttpOnly; SameSite=Lax; Secure; Path=/";
}

Response signed_in(AppState& app, const Request& req, const std::string& username,
                   const std::string& role) {
    app.sessions.erase(session_cookie(req));  // never reuse a pre-login id
    Response res = json_response({{"username", username}, {"role", role}});
    res.headers["set-cookie"] = cookie_header(app.sessions.create(username, role));
    return res;
}

Response login(Ctx& c) {
    const auto f = c.body_strings({"username", "password"});
    wc::UserStore users;
    try {
        users = c.app.load_users();
    } catch (const wc::UserError&) {
        throw ApiError::internal();
    }
    if (users.needs_first_boot_admin())
        throw ApiError::not_ready("first-boot admin not yet created");
    const auto delay = c.app.login_throttle.begin_attempt(f[0]);
    if (!delay) throw ApiError::unauthorized();
    std::this_thread::sleep_for(std::chrono::milliseconds(*delay));
    wc::Role role;
    try {
        role = users.authenticate(f[0], f[1]);
    } catch (const wc::UserError&) {
        throw ApiError::unauthorized();
    }
    c.app.login_throttle.record_success(f[0]);
    return signed_in(c.app, c.req, f[0], wc::role_name(role));
}

Response logout(Ctx& c) {
    c.app.sessions.erase(session_cookie(c.req));
    Response res = json_response({{"ok", true}});
    res.headers["set-cookie"] = cookie_header("") + "; Max-Age=0";
    return res;
}

Response whoami(Ctx& c) {
    const std::string id = session_cookie(c.req);
    const auto session = c.app.sessions.get(id);
    bool first_boot = true;
    try {
        first_boot = c.app.load_users().needs_first_boot_admin();
    } catch (const wc::UserError&) {
        // report first boot when the store cannot be read, as before
    }
    return json_response({{"username", session ? Json(session->username) : Json(nullptr)},
                          {"role", session ? Json(session->role) : Json(nullptr)},
                          {"csrf", csrf_token(session ? id : std::string(kAnonymousSession))},
                          {"first_boot", first_boot},
                          {"setup_code_available", c.app.setup_code->available()}});
}

Response first_boot(Ctx& c) {
    const auto f = c.body_strings({"username", "password", "setup_code"});
    if (f[0].empty() || f[1].size() < 8)
        throw ApiError::bad_request("username required and password >= 8 chars");
    const std::lock_guard claim(c.app.setup_code->claim);
    wc::UserStore users;
    try {
        users = c.app.load_users();
    } catch (const wc::UserError&) {
        throw ApiError::internal();
    }
    if (!users.needs_first_boot_admin()) throw ApiError::conflict("first-boot already completed");
    c.app.setup_code->check(f[2]);
    try {
        users.add(f[0], f[1], wc::Role::Admin);
    } catch (const wc::UserError& e) {
        throw ApiError::bad_request(e.what());
    }
    try {
        c.app.save_users(users);
    } catch (const wc::UserError&) {
        throw ApiError::internal();
    }
    c.app.setup_code->retire();
    c.user = f[0];
    c.audit("auth.first-boot");
    return signed_in(c.app, c.req, f[0], wc::role_name(wc::Role::Admin));
}

Response events(Ctx& c) {
    if (c.app.sse_connections.load() >= kMaxSseConnections)
        throw ApiError::not_ready("too many active event streams; try again shortly");
    Response res;
    res.content_type = "text/event-stream";
    res.headers["cache-control"] = "no-cache";
    res.event_stream = true;
    return res;
}

Response error_response(int status, const std::string& message) {
    if (status == 500)
        spdlog::error("internal: {}", message);
    else
        spdlog::info("api error: {}", message);
    return json_response({{"error", message}}, status);
}

Response api_error(const ApiError& e) { return error_response(e.status(), e.what()); }

// Maps engine exceptions onto HTTP replies.
template <class F>
Response guarded(F&& f) {
    try {
        return f();
    } catch (const ApiError& e) {
        return api_error(e);
    } catch (const Rejection& e) {
        return text_response(e.status, e.what());
    } catch (const wc::StoreError& e) {
        using K = wc::StoreError::Kind;
        if (e.kind() == K::Validation) return error_response(400, e.message());
        if (e.kind() == K::NotFound) return error_response(404, "not found");
        return error_response(e.kind() == K::Version ? 409 : 422, e.what());
    } catch (const wc::ApplyError& e) {
        if (e.kind() == wc::ApplyError::Kind::Validation) return error_response(400, e.message());
        return error_response(422, e.what());
    } catch (const wc::UserError& e) {
        using K = wc::UserError::Kind;
        switch (e.kind()) {
            case K::NotFound:
                return error_response(404, "not found");
            case K::Exists:
            case K::GroupExists:
            case K::MembershipExists:
            case K::LastAdmin:
                return error_response(409, e.what());
            case K::InvalidCredentials:
                return error_response(401, "unauthorized");
            default:
                return error_response(400, e.what());
        }
    } catch (const SettingsError& e) {
        Json fields = Json::array();
        for (const auto& x : e.fields) fields.push_back({{"path", x.path}, {"message", x.message}});
        spdlog::info("settings refused: {}", e.what());
        return json_response({{"error", e.what()}, {"fields", fields}}, e.status);
    } catch (const SystemdError& e) {
        return error_response(422, e.what());
    } catch (const wc::IstateError& e) {
        using K = wc::IstateError::Kind;
        switch (e.kind()) {
            case K::Unavailable:
                return error_response(503, e.what());
            case K::Timeout:
                return error_response(504, e.what());
            case K::NotFound:
                return error_response(404, e.what());
            case K::Invalid:
                return error_response(400, e.what());
            case K::Unsupported:
                return error_response(501, e.what());
            default:
                return error_response(502, e.what());
        }
    } catch (const std::exception& e) {
        spdlog::error("unhandled error: {}", e.what());
        return error_response(500, "internal error");
    }
}

std::string mime_type(const wc::fs::path& p) {
    static const std::map<std::string, std::string> types = {
        {".html", "text/html"},
        {".js", "text/javascript"},
        {".mjs", "text/javascript"},
        {".css", "text/css"},
        {".json", "application/json"},
        {".svg", "image/svg+xml"},
        {".png", "image/png"},
        {".jpg", "image/jpeg"},
        {".ico", "image/x-icon"},
        {".woff2", "font/woff2"},
        {".woff", "font/woff"},
        {".txt", "text/plain"},
        {".webmanifest", "application/manifest+json"}};
    const auto it = types.find(p.extension().string());
    return it == types.end() ? "application/octet-stream" : it->second;
}

wc::BoardManifest load_manifest(const wc::Sysroot& root) {
    try {
        return wc::BoardManifest::load_yaml_path(root.join("/etc/webconfig/board.yaml"));
    } catch (const std::exception&) {
        // fall through to the shipped manifest
    }
    try {
        return wc::BoardManifest::load(root.share_dir());
    } catch (const std::exception&) {
        // fall through to the compiled-in one
    }
    const char* env = std::getenv("WEBCONFIG_PLATFORM");
    const std::string platform = env ? env : "zion";
    try {
        if (platform == "generic" || platform == "generic-linux")
            return wc::BoardManifest::from_yaml(kGenericManifestYaml);
        return wc::parse_as<wc::BoardManifest>(wc::parse_json(kZionManifestJson));
    } catch (const std::exception& e) {
        spdlog::error(
            "compiled-in fallback board manifest for {} failed to parse ({}); running degraded",
            platform, e.what());
        return {};
    }
}

bool is_ipv6(const std::string& s) {
    in6_addr a{};
    return inet_pton(AF_INET6, s.c_str(), &a) == 1;
}

// The host of a Host header without its port, or "" if it is not a DNS name,
// an IPv4 address or a bracketed IPv6 address.
std::string safe_host(const std::string& header) {
    std::string host = header;
    std::string port;
    const auto colon = header.rfind(':');
    if (colon != std::string::npos && header.back() != ']') {
        host = header.substr(0, colon);
        port = header.substr(colon + 1);
    }
    if (port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos) return {};
    if (host.size() > 2 && host.front() == '[' && host.back() == ']')
        return is_ipv6(host.substr(1, host.size() - 2)) ? host : std::string();
    const bool ok =
        !host.empty() && host.size() <= 253 && std::all_of(host.begin(), host.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                   c == '.' || c == '-' || c == '_';
        });
    return ok ? host : std::string();
}

}  // namespace

std::uint64_t now_secs() { return static_cast<std::uint64_t>(std::time(nullptr)); }

std::string now_iso() {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
    char buf[32] = "";
    gmtime_r(&t, &tm);
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

std::string csrf_token(const std::string& session_id) {
    return wc::hex_encode(wc::sha256(session_id));
}

std::string https_redirect_location(const std::string& host_header,
                                    const std::string& path_and_query, std::uint16_t tls_port,
                                    const std::string& local_ip) {
    std::string host = safe_host(host_header);
    if (host.empty()) host = is_ipv6(local_ip) ? "[" + local_ip + "]" : local_ip;
    // Anything but an absolute path could change the host ("@other", "http://...").
    const bool rooted = !path_and_query.empty() && path_and_query.front() == '/';
    return "https://" + host + ":" + std::to_string(tls_port) + (rooted ? path_and_query : "/");
}

std::string Sessions::create(const std::string& username, const std::string& role) {
    const std::string id = wc::hex_encode(wc::random_bytes(24));
    const std::uint64_t now = now_secs();
    std::lock_guard lock(mu_);
    for (auto it = sessions_.begin(); it != sessions_.end();)
        it = now - it->second.touched > kSessionExpiry ? sessions_.erase(it) : std::next(it);
    sessions_[id] = {username, role, std::nullopt, now};
    return id;
}

std::optional<Session> Sessions::get(const std::string& id) const {
    std::lock_guard lock(mu_);
    const auto it = sessions_.find(id);
    if (it == sessions_.end() || now_secs() - it->second.touched > kSessionExpiry)
        return std::nullopt;
    return it->second;
}

void Sessions::set_last_seen(const std::string& id, std::uint64_t now) {
    std::lock_guard lock(mu_);
    const auto it = sessions_.find(id);
    if (it == sessions_.end()) return;
    it->second.last_seen = now;
    it->second.touched = now;
}

void Sessions::erase(const std::string& id) {
    std::lock_guard lock(mu_);
    sessions_.erase(id);
}

std::optional<std::uint64_t> LoginThrottle::begin_attempt(const std::string& username) {
    std::lock_guard lock(mu_);
    if (!attempts_.count(username) && attempts_.size() >= kMaxTrackedUsernames) {
        auto oldest = attempts_.begin();
        for (auto it = attempts_.begin(); it != attempts_.end(); ++it)
            if (it->second.last < oldest->second.last) oldest = it;
        attempts_.erase(oldest);
    }
    const auto now = std::chrono::steady_clock::now();
    auto [it, fresh] = attempts_.try_emplace(username, Attempt{0, now});
    Attempt& a = it->second;
    if (now - a.last >= kLockoutDuration) a.count = 0;
    if (a.count >= kLockoutThreshold) return std::nullopt;
    const std::uint64_t delay =
        std::min<std::uint64_t>(200u << std::min<std::uint32_t>(a.count, 10), 5000);
    ++a.count;
    a.last = now;
    return delay;
}

void LoginThrottle::record_success(const std::string& username) {
    std::lock_guard lock(mu_);
    attempts_.erase(username);
}

Engine::Engine(wc::ConfigStore s, wc::Sysroot root, const std::vector<wc::Peripheral>& peripherals)
    : store(std::move(s)), sysroot(std::move(root)), appliers_(wc::all_appliers(peripherals)) {}

const wc::Applier* Engine::find(const std::string& id) const {
    for (const auto& a : appliers_)
        if (id == a->id()) return a.get();
    return nullptr;
}

const wc::Applier& Engine::need(const std::string& id) const {
    const wc::Applier* a = find(id);
    if (!a) throw ApiError::not_found();
    return *a;
}

void Engine::validate(const std::string& id) const {
    const wc::Config cfg = load();
    need(id).validate(sysroot, cfg);
}

wc::ApplyOutcome Engine::apply(const std::string& id) {
    const wc::Config cfg = load();
    const wc::ApplyOutcome outcome = need(id).apply(sysroot, cfg);
    if (outcome.provisional)
        set_pending({id, outcome.confirm_window_secs, std::chrono::steady_clock::now()});
    return outcome;
}

void Engine::rollback(const std::string& id) const { need(id).rollback(sysroot); }

void Engine::set_pending(const PendingConfirm& p) {
    std::lock_guard lock(mu_);
    pending_ = p;
}

std::optional<PendingConfirm> Engine::take_pending() {
    std::lock_guard lock(mu_);
    auto out = std::move(pending_);
    pending_.reset();
    return out;
}

bool Engine::tick_confirm() {
    std::optional<PendingConfirm> expired;
    {
        std::lock_guard lock(mu_);
        if (!pending_ || std::chrono::steady_clock::now() - pending_->started_at <
                             std::chrono::seconds(pending_->window_secs))
            return false;
        expired = std::move(pending_);
        pending_.reset();
    }
    spdlog::warn("commit/confirm window expired — rolling back {}", expired->applier_id);
    try {
        rollback(expired->applier_id);
    } catch (const std::exception& e) {
        spdlog::error("rollback of {} failed: {}", expired->applier_id, e.what());
    }
    return true;
}

std::unique_ptr<AppState> build_state(const wc::Sysroot& root) {
    const auto share = root.share_dir();
    const auto dir = root.webconfig_dir();
    std::error_code ec;
    wc::fs::create_directories(dir, ec);
    auto state = std::make_unique<AppState>();
    try {
        state->schema = wc::Schema::load_dir(share / "schemas");
    } catch (const std::exception& e) {
        spdlog::warn("schema load failed — permissive: {}", e.what());
    }
    state->manifest = load_manifest(root);
    wc::ConfigStore store(root, state->schema,
                          state->manifest.config_defaults.value_or(wc::Config{}));
    state->engine = std::make_unique<Engine>(std::move(store), root, state->manifest.peripherals);
    state->users_path = dir / "config.db";
    const char* code_file = std::getenv("WEBCONFIG_SETUP_CODE_FILE");
    state->setup_code = std::make_unique<SetupCode>(
        code_file && *code_file ? wc::fs::path(code_file) : dir / "setup-code", dir / "config.db");
    try {
        // Power may have failed between creating the administrator and this,
        // or a damaged file would leave a device that nobody can claim.
        const bool unclaimed = state->load_users().needs_first_boot_admin();
        if (!unclaimed) {
            std::error_code ignored;
            if (wc::fs::exists(state->setup_code->file(), ignored)) state->setup_code->retire();
        } else if (state->setup_code->damaged()) {
            spdlog::warn("the setup code file is damaged; writing a new code");
            state->setup_code->renew();
        }
    } catch (const wc::UserError& e) {
        spdlog::error("cannot read the user store: {}", e.what());
    } catch (const std::system_error& e) {
        spdlog::error("cannot write a new setup code: {}", e.what());
    }
    state->audit = std::make_unique<wc::AuditLog>(dir / "config.db", 256 * 1024);
    try {
        // Older versions kept network and system settings here and applied them
        // themselves. istate has its own; overwriting them with these could cut
        // the device off, so they are dropped, not imported.
        const auto moved = state->engine->store.drop_moved();
        std::string names;
        for (const auto& m : moved) names += (names.empty() ? "" : " ") + m;
        if (!moved.empty()) {
            // The private key of the tunnel that this service ran itself.
            std::error_code ignored;
            wc::fs::remove(root.webconfig_dir() / "wireguard.key", ignored);
            spdlog::warn("removed settings that the device service holds now: {}", names);
            state->audit->append({now_iso(), "webconfigd", "upgrade.settings_removed", names});
        }
    } catch (const std::exception& e) {
        spdlog::error("cannot remove settings of an older version: {}", e.what());
    }
    state->update_backend = make_update_backend(root);
    state->systemd = make_systemd(root);
    const char* socket = std::getenv("WEBCONFIG_ISTATE_SOCKET");
    state->istate = std::make_unique<wc::IstateClient>(
        socket ? std::string(socket) : root.join(wc::kIstateSocket).string());
    state->settings = std::make_unique<Settings>(*state->istate);
    return state;
}

std::optional<Response> App::check_headers(const Request& req, std::size_t content_length) {
    const auto sub = api_path(req.path);
    std::size_t limit = kDefaultBodyLimit;
    const Match m = sub ? match_route(req.method, *sub) : Match{};
    if (m.route) limit = m.route->body_limit;
    std::optional<Response> out;
    if (m.route && m.route->handler == api::updates::upload) {
        // Only an authenticated admin may make us buffer a large body.
        Response r = guarded([&] {
            const auto auth = authenticate(*state_, req);
            check_csrf(req, auth.id);
            Ctx c{*state_, req};
            c.role = wc::parse_role(auth.session.role);
            c.require_admin("updates.upload");
            return Response{};
        });
        if (r.status != 200) out = std::move(r);
        if (!out && content_length > limit)
            out = error_response(400, "bundle exceeds " + std::to_string(limit) + " byte limit");
    } else if (content_length > limit) {
        out = text_response(413, "length limit exceeded");
    }
    if (out) out->headers["strict-transport-security"] = "max-age=31536000";
    return out;
}

Response App::handle(const Request& req) {
    // The transport redirects plain HTTP before this; never serve it by mistake.
    if (!req.secure) return error_response(403, "HTTPS is required");
    Response res = guarded([&] { return dispatch(req); });
    res.headers["strict-transport-security"] = "max-age=31536000";
    return res;
}

Response App::dispatch(const Request& req) {
    const auto sub = api_path(req.path);
    if (!sub) return serve_static(req);

    Ctx c{*state_, req};
    const bool get = req.method == "GET" || req.method == "HEAD";
    const bool post = req.method == "POST";
    // Public authentication routes.
    const auto open_route = [&](const char* path, bool right_method, Handler h) {
        if (*sub != path) return std::optional<Response>();
        if (!right_method) return std::optional<Response>(empty_response(405));
        return std::optional<Response>(h(c));
    };
    if (auto r = open_route("/auth/first-boot", post, first_boot)) return *r;
    if (auto r = open_route("/auth/login", post, login)) return *r;
    if (auto r = open_route("/auth/logout", post, logout)) return *r;
    if (auto r = open_route("/auth/whoami", get, whoami)) return *r;

    Match m = match_route(req.method, *sub);
    if (*sub == "/events") {
        m.path_exists = true;
        static const Route stream{"GET", "/events", events};
        if (get) m.route = &stream;
    }
    if (!m.path_exists) return serve_static(req);
    if (!m.route) return empty_response(405);

    const auto auth = authenticate(*state_, req);
    check_csrf(req, auth.id);
    c.user = auth.session.username;
    c.role = wc::parse_role(auth.session.role);
    for (const auto& p : m.params)
        if (!valid_utf8(p)) throw Rejection(400, "Invalid UTF-8 in path parameter");
    c.params = std::move(m.params);
    if (req.body.size() > m.route->body_limit && m.route->handler != api::updates::upload)
        throw Rejection(413, "length limit exceeded");
    return m.route->handler(c);
}

Response App::serve_static(const Request& req) const {
    if (req.method != "GET" && req.method != "HEAD") return empty_response(405);
    const std::string decoded = percent_decode(req.path, false);
    wc::fs::path target = static_dir_;
    bool safe = decoded.find('\0') == std::string::npos;
    for (const auto& part : segments(decoded)) {
        if (part == "..") safe = false;
        if (!part.empty() && part != ".") target /= part;
    }
    std::error_code ec;
    if (safe && wc::fs::is_directory(target, ec)) target /= "index.html";
    if (!safe || !wc::fs::is_regular_file(target, ec)) target = static_dir_ / "index.html";
    const auto data = wc::try_read_file(target);
    if (!data) return text_response(404, "");
    Response res;
    res.content_type = mime_type(target);
    // The UI is native ES modules with no build hashes in their names. After
    // an update, a browser that reused cached modules could run old and new
    // files together, so every static file is revalidated.
    res.headers["cache-control"] = "no-cache";
    res.body = *data;
    return res;
}

void App::alert_tick(std::uint64_t now) {
    AppState& app = *state_;
    wc::Config config;
    try {
        config = app.engine->load();
    } catch (const wc::StoreError&) {
        return;
    }
    const auto history = app.alert_history();
    const auto record = [&](const wc::AlertEvent& e) {
        spdlog::info("alert {} {}", e.rule_id, wc::Json(e.state).dump());
        try {
            history.record(e);
        } catch (const std::exception& error) {
            spdlog::warn("alert history write failed: {}", error.what());
        }
    };
    if (!config.alerts.enabled) {
        for (const auto& e : app.alert_engine.clear_all(now)) record(e);
        return;
    }
    wc::Vitals vitals = wc::read_vitals(app.engine->sysroot);
    vitals.cert_expiries = wc::cert_expiries(config.security.certificates, now);
    const auto rules = wc::merge_defaults(app.manifest.default_alert_rules, config.alerts.rules);
    for (const auto& e : app.alert_engine.evaluate(rules, vitals, now)) {
        record(e);
        for (const auto& rule : rules) {
            if (rule.id != e.rule_id) continue;
            dispatch_event(app.engine->sysroot, config.alerts, config.services.mqtt, rule, e);
            break;
        }
    }
}

std::pair<std::vector<std::string>, std::optional<std::string>> parse_journal_follow(
    const std::string& out) {
    std::vector<std::string> lines;
    std::optional<std::string> cursor;
    const std::string marker = "-- cursor:";
    for (const auto& raw : split_lines(out)) {
        const std::string line = wc::trim(raw);
        if (starts_with(line, marker))
            cursor = wc::trim(line.substr(marker.size()));
        else if (!line.empty())
            lines.push_back(line);
    }
    return {lines, cursor};
}

std::string App::sse_tick(std::optional<std::string>& cursor) {
    const wc::Sysroot& root = state_->engine->sysroot;
    const Json vitals = root.is_real_root() ? Json(wc::read_vitals(root)) : Json{{"tick", 0}};
    std::string out = "event: vitals\ndata: " + dump(vitals) + "\n\n";
    if (!root.is_real_root()) return out;
    std::vector<std::string> args = {"--no-pager", "--output=json"};
    if (cursor) {
        args.insert(args.end(), {"--after-cursor", *cursor});
    } else {
        args.insert(args.end(), {"-n", "50"});
    }
    args.push_back("--show-cursor");
    try {
        auto [lines, next] = parse_journal_follow(wc::run_cmd("journalctl", args));
        if (!lines.empty()) out += "event: journal\ndata: " + dump(Json(lines)) + "\n\n";
        cursor = next;
    } catch (const wc::ApplyError&) {
        // keep the cursor and try again next tick
    }
    return out;
}

}  // namespace wcd
