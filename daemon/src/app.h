// The web application without its transport: state, sessions and routing.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>

#include "backends.h"
#include "http.h"
#include "settings.h"
#include "setup_code.h"
#include "wc/alert.h"
#include "wc/applier.h"
#include "wc/audit.h"
#include "wc/istate.h"
#include "wc/manifest.h"
#include "wc/schema.h"
#include "wc/store.h"
#include "wc/users.h"

namespace wcd {

constexpr int kMaxSseConnections = 8;
constexpr std::size_t kUploadLimit = 512u * 1024 * 1024;

struct Session {
    std::string username;
    std::string role;
    std::optional<std::uint64_t> last_seen;
    std::uint64_t touched = 0;
};

// In-memory sessions; they do not survive a restart.
class Sessions {
public:
    std::string create(const std::string& username, const std::string& role);
    std::optional<Session> get(const std::string& id) const;
    void set_last_seen(const std::string& id, std::uint64_t now);
    void erase(const std::string& id);
    void clear();

private:
    mutable std::mutex mu_;
    std::map<std::string, Session> sessions_;
};

// Per-username exponential back-off with a temporary lockout.
class LoginThrottle {
public:
    // Milliseconds to wait before checking the password; empty when locked out.
    std::optional<std::uint64_t> begin_attempt(const std::string& username);
    void record_success(const std::string& username);

private:
    struct Attempt {
        std::uint32_t count = 0;
        std::chrono::steady_clock::time_point last;
    };
    std::mutex mu_;
    std::map<std::string, Attempt> attempts_;
};

struct PendingConfirm {
    std::string applier_id;
    std::uint64_t window_secs = 0;
    std::chrono::steady_clock::time_point started_at;
};

// Store, appliers and the commit/confirm window.
class Engine {
public:
    Engine(wc::ConfigStore store, wc::Sysroot root, const std::vector<wc::Peripheral>& peripherals);

    wc::Config load() const { return store.load().config; }
    wc::Config update(const std::function<void(wc::Config&)>& f) const {
        return store.update(f).config;
    }
    bool has_applier(const std::string& id) const { return find(id) != nullptr; }
    void validate(const std::string& applier_id) const;
    wc::ApplyOutcome apply(const std::string& applier_id);
    void rollback(const std::string& applier_id) const;
    void set_pending(const PendingConfirm& p);
    std::optional<PendingConfirm> take_pending();
    // Rolls back an expired provisional apply; true if one expired.
    bool tick_confirm();

    wc::ConfigStore store;
    wc::Sysroot sysroot;

private:
    const wc::Applier* find(const std::string& id) const;
    const wc::Applier& need(const std::string& id) const;
    std::vector<std::unique_ptr<wc::Applier>> appliers_;
    std::mutex mu_;
    std::optional<PendingConfirm> pending_;
};

struct AppState {
    std::unique_ptr<Engine> engine;
    wc::Schema schema = wc::Schema::permissive();
    wc::BoardManifest manifest;
    std::unique_ptr<wc::AuditLog> audit;
    wc::AlertEngine alert_engine;  // used only by the alert timer
    std::unique_ptr<wc::UpdateBackend> update_backend;
    std::unique_ptr<Systemd> systemd;
    std::unique_ptr<wc::IstateClient> istate;  // the device service; connects on use
    std::unique_ptr<Settings> settings;        // device settings, through istate
    wc::fs::path users_path;
    std::unique_ptr<SetupCode> setup_code;
    LoginThrottle login_throttle;
    Sessions sessions;
    std::atomic<int> sse_connections{0};

    wc::UserStore load_users() const { return wc::UserStore::load(users_path); }
    void save_users(const wc::UserStore& s) const { s.save(users_path); }
    wc::AlertHistory alert_history() const {
        return {engine->sysroot.webconfig_dir() / "config.db", 1000};
    }
};

std::unique_ptr<AppState> build_state(const wc::Sysroot& root);

class App {
public:
    App(std::unique_ptr<AppState> state, wc::fs::path static_dir)
        : state_(std::move(state)), static_dir_(std::move(static_dir)) {}

    // Synchronous; never throws.
    Response handle(const Request& req);
    // Decides from headers alone whether a request body is worth receiving:
    // size limits, and authentication before a firmware upload is buffered.
    std::optional<Response> check_headers(const Request& req, std::size_t content_length);
    AppState& state() { return *state_; }
    // One alert evaluation pass.
    void alert_tick(std::uint64_t now_secs);
    // The events sent on one SSE tick, already framed.
    std::string sse_tick(std::optional<std::string>& cursor);

private:
    Response dispatch(const Request& req);
    Response serve_static(const Request& req) const;

    std::unique_ptr<AppState> state_;
    wc::fs::path static_dir_;
};

std::string now_iso();
std::uint64_t now_secs();
std::string csrf_token(const std::string& session_id);
// Where a plain-HTTP request is sent. A Host header that is not a plain name or
// address is ignored in favour of `local_ip`, the address the client connected to.
std::string https_redirect_location(const std::string& host_header,
                                    const std::string& path_and_query, std::uint16_t tls_port,
                                    const std::string& local_ip);
// Journal lines and the cursor to resume from.
std::pair<std::vector<std::string>, std::optional<std::string>> parse_journal_follow(
    const std::string& out);

}  // namespace wcd
