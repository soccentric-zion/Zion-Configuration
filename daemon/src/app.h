// The web application without its transport: state, sessions and routing.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>

#include "http.h"
#include "settings.h"
#include "setup_code.h"
#include "upload.h"
#include "wc/alert.h"
#include "wc/audit.h"
#include "wc/istate.h"
#include "wc/manifest.h"
#include "wc/process.h"
#include "wc/schema.h"
#include "wc/sqlite.h"
#include "wc/store.h"
#include "wc/users.h"

namespace wcd {

constexpr int kMaxSseConnections = 8;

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
    // Ends every session of the user, except `keep`.
    void erase_user(const std::string& username, const std::string& keep = {});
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

// The UI's own settings.
struct Engine {
    wc::ConfigStore store;
    wc::Sysroot sysroot;

    wc::Config load() const { return store.load().config; }
    wc::Config update(const std::function<void(wc::Config&)>& f) const {
        return store.update(f).config;
    }
};

struct Ctx;  // api/api.h

struct AppState {
    std::unique_ptr<Engine> engine;
    wc::Schema schema = wc::Schema::permissive();
    wc::BoardManifest manifest;
    std::unique_ptr<wc::AuditLog> audit;
    std::unique_ptr<wc::AlertHistory> history;
    // Never used, only kept open: SQLite writes to the disk and deletes the
    // files of its journal whenever the last connection closes.
    std::unique_ptr<wc::sql::Connection> database;
    wc::AlertEngine alert_engine;              // used only by the alert timer
    std::unique_ptr<wc::IstateClient> istate;  // the device service; connects on use
    std::unique_ptr<Settings> settings;        // device settings, through istate
    std::unique_ptr<UpdateUpload> upload;      // uses istate
    wc::fs::path users_path;
    std::unique_ptr<SetupCode> setup_code;
    LoginThrottle login_throttle;
    Sessions sessions;
    std::atomic<int> sse_connections{0};

    // From memory, except the first time. A saved change is on the disk and is
    // what every later load returns.
    wc::UserStore load_users() const;
    void save_users(const wc::UserStore& s) const;
    const wc::AlertHistory& alert_history() const { return *history; }

private:
    std::optional<wc::UserStore> known_users() const;
    void set_known_users(std::optional<wc::UserStore> s) const;
    mutable std::mutex users_disk_;  // held while reading or changing the file
    mutable std::mutex users_mu_;    // guards `users_`, never held during disk access
    mutable std::optional<wc::UserStore> users_;
};

std::unique_ptr<AppState> build_state(const wc::Sysroot& root);

class App {
public:
    App(std::unique_ptr<AppState> state, wc::fs::path static_dir)
        : state_(std::move(state)), static_dir_(std::move(static_dir)) {}

    // Synchronous; never throws.
    Response handle(const Request& req);
    // Decides from headers alone whether a request body is worth receiving:
    // the size limit of its route.
    std::optional<Response> check_headers(const Request& req, std::size_t content_length);
    AppState& state() { return *state_; }
    // One alert evaluation pass.
    void alert_tick(std::uint64_t now_secs);
    // The events sent on one SSE tick, already framed.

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
// A stream response, or 503 when too many are open.
// It ends with the session it was opened in.
Response event_stream(const Ctx& c, std::function<void(const SendEvent&)> run);
std::string session_cookie(const Request& req);
std::string vitals_event(const wc::Sysroot& root);

}  // namespace wcd
