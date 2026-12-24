// Transport-independent request/response types. The Drogon layer converts to
// and from these, and tests call App::handle with them directly.
#pragma once
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "wc/json_util.h"

namespace wcd {

using wc::Json;

struct Request {
    std::string method = "GET";
    std::string path = "/";                      // raw (still percent-encoded), without the query
    std::string query;                           // raw, without '?'
    std::map<std::string, std::string> headers;  // lower-case names
    std::map<std::string, std::string> cookies;
    std::string_view body;  // owned by the transport
    bool secure = true;     // arrived over TLS
    std::string_view header(const std::string& name) const {
        const auto it = headers.find(name);
        return it == headers.end() ? std::string_view() : std::string_view(it->second);
    }
};

using SendEvent = std::function<bool(const std::string& chunk)>;

struct Response {
    int status = 200;
    std::string content_type;
    std::string body;
    std::map<std::string, std::string> headers;
    // Set for a server-sent event stream: the transport runs it on its own
    // thread. It returns when `send` reports that the browser has left.
    std::function<void(const SendEvent& send)> stream;

    Json json() const { return wc::parse_json(body); }  // for tests
};

// Serialises with invalid UTF-8 (command output) replaced, never throwing.
inline std::string dump(const Json& j) {
    return j.dump(-1, ' ', false, Json::error_handler_t::replace);
}

inline Response json_response(const Json& j, int status = 200) {
    Response r;
    r.status = status;
    r.content_type = "application/json";
    r.body = dump(j);
    return r;
}

inline Response text_response(int status, std::string text) {
    Response r;
    r.status = status;
    r.content_type = "text/plain; charset=utf-8";
    r.body = std::move(text);
    return r;
}

// A request the handler never sees (bad body or query): plain-text reply.
struct Rejection : std::runtime_error {
    Rejection(int s, const std::string& m) : std::runtime_error(m), status(s) {}
    int status;
};

// An API failure, sent as {"error": message}.
class ApiError : public std::runtime_error {
public:
    ApiError(int status, const std::string& message)
        : std::runtime_error(message), status_(status) {}
    int status() const { return status_; }

    static ApiError not_found() { return {404, "not found"}; }
    static ApiError bad_request(const std::string& m) { return {400, m}; }
    static ApiError unauthorized() { return {401, "unauthorized"}; }
    static ApiError forbidden(const std::string& role, const std::string& action) {
        return {403, "role " + role + " may not " + action};
    }
    static ApiError conflict(const std::string& m) { return {409, m}; }
    static ApiError not_ready(const std::string& m) { return {503, m}; }
    static ApiError engine(const std::string& m) { return {422, m}; }
    static ApiError internal() { return {500, "internal error"}; }

private:
    int status_;
};

std::string percent_decode(std::string_view s, bool plus_is_space);
std::map<std::string, std::string> parse_query(const std::string& query);
bool valid_utf8(const std::string& s);

}  // namespace wcd
