#include <sstream>

#include "api.h"

namespace wcd {

std::vector<std::string> split_lines(const std::string& text) {
    std::istringstream in(text);
    std::vector<std::string> out;
    for (std::string l; std::getline(in, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        out.push_back(l);
    }
    return out;
}

std::vector<std::string> split_words(const std::string& text) {
    std::istringstream in(text);
    std::vector<std::string> out;
    for (std::string w; in >> w;) out.push_back(w);
    return out;
}

bool starts_with(const std::string& s, const std::string& prefix) {
    return s.rfind(prefix, 0) == 0;
}

std::vector<std::string> dir_names(const wc::fs::path& dir) {
    std::vector<std::string> out;
    std::error_code ec;
    for (wc::fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        out.push_back(it->path().filename().string());
    return out;
}

std::string percent_decode(std::string_view s, bool plus_is_space) {
    const auto hex = [](char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && hex(s[i + 1]) >= 0 && hex(s[i + 2]) >= 0) {
            out += static_cast<char>(hex(s[i + 1]) * 16 + hex(s[i + 2]));
            i += 2;
        } else {
            out += plus_is_space && s[i] == '+' ? ' ' : s[i];
        }
    }
    return out;
}

std::map<std::string, std::string> parse_query(const std::string& query) {
    std::map<std::string, std::string> out;
    std::size_t start = 0;
    while (start < query.size()) {
        auto end = query.find('&', start);
        if (end == std::string::npos) end = query.size();
        const std::string_view pair = std::string_view(query).substr(start, end - start);
        start = end + 1;
        if (pair.empty()) continue;
        const auto eq = pair.find('=');
        const auto key = percent_decode(pair.substr(0, eq), true);
        out[key] = eq == std::string_view::npos ? "" : percent_decode(pair.substr(eq + 1), true);
    }
    return out;
}

bool valid_utf8(const std::string& s) {
    try {
        (void)Json(s).dump();
        return true;
    } catch (const Json::type_error&) {
        return false;
    }
}

void Ctx::audit(const std::string& action, const std::optional<std::string>& detail) const {
    try {
        app.audit->append({now_iso(), user, action, detail});
    } catch (const std::exception& e) {
        spdlog::warn("audit append failed: {}", e.what());
    }
}

wc::ApplyOutcome Ctx::apply_and_audit(const std::string& applier_id) const {
    const auto outcome = engine().apply(applier_id);
    audit(applier_id + ".apply", outcome.describe());
    return outcome;
}

Json Ctx::body_json() const {
    std::string type(req.header("content-type"));
    type = wc::trim(type.substr(0, type.find(';')));
    for (char& ch : type)
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + 32);
    const bool is_json =
        type == "application/json" || (starts_with(type, "application/") && type.size() > 5 &&
                                       type.compare(type.size() - 5, 5, "+json") == 0);
    if (!is_json) throw Rejection(415, "Expected request with `Content-Type: application/json`");
    try {
        return Json::parse(req.body.begin(), req.body.end());
    } catch (const Json::exception& e) {
        throw Rejection(400, std::string("Failed to parse the request body as JSON: ") + e.what());
    }
}

std::vector<std::string> Ctx::body_strings(const std::vector<const char*>& keys) const {
    const Json j = body_json();
    std::vector<std::string> out;
    for (const char* key : keys) {
        if (!j.is_object() || !j.contains(key) || !j.at(key).is_string())
            throw Rejection(422, std::string("Failed to deserialize the JSON body into the "
                                             "target type: expected string field `") +
                                     key + "`");
        out.push_back(j.at(key).get<std::string>());
    }
    return out;
}

std::string Ctx::query(const char* key) const {
    const auto q = parse_query(req.query);
    const auto it = q.find(key);
    return it == q.end() ? std::string() : it->second;
}

std::string Ctx::required_query(const char* key) const {
    const auto q = parse_query(req.query);
    const auto it = q.find(key);
    if (it == q.end())
        throw Rejection(
            400, std::string("Failed to deserialize query string: missing field `") + key + "`");
    return it->second;
}

Json relay_json(const Ctx& c, const std::string& daemon, const std::string& op, const Json& args) {
    const auto reply = c.app.istate->relay(daemon, op, dump(args));
    if (!reply.ok()) {
        const std::string why = reply.message().empty() ? daemon + " refused" : reply.message();
        if (reply.code() == "invalid_argument") throw ApiError(400, why);
        if (reply.code() == "not_found") throw ApiError(404, why);
        throw ApiError(503, why);
    }
    try {
        return wc::parse_json(reply.json_payload());
    } catch (const std::exception&) {
        throw ApiError(502, daemon + " sent an unreadable reply");
    }
}

}  // namespace wcd
