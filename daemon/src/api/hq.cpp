// The link to HQ: pairing, unpairing and status. istate owns the link and its
// credentials; nothing about it is stored here.
#include <algorithm>

#include "../tls.h"
#include "api.h"

namespace wcd::api::hq {
namespace {

constexpr const char* kDefaultPort = "50051";

// "host" or "host:port", as "host:port".
std::string checked_endpoint(const std::string& text) {
    const std::string in = wc::trim(text);
    const auto bad = [] {
        return ApiError::bad_request(
            "HQ address must be a host name or address, like "
            "hq.example.com or hq.example.com:50051");
    };
    std::string host = in;
    std::string port = kDefaultPort;
    const auto colon = in.rfind(':');
    if (colon != std::string::npos && in.back() != ']') {
        host = in.substr(0, colon);
        port = in.substr(colon + 1);
    }
    const bool v6 = host.size() > 2 && host.front() == '[' && host.back() == ']';
    const std::string name = v6 ? host.substr(1, host.size() - 2) : host;
    const bool host_ok =
        !name.empty() && name.size() <= 253 && name.front() != '-' &&
        std::all_of(name.begin(), name.end(), [v6](char c) {
            const bool hex =
                (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || (c >= '0' && c <= '9');
            if (v6) return hex || c == ':' || c == '.';
            return hex || (c >= 'g' && c <= 'z') || (c >= 'G' && c <= 'Z') || c == '.' || c == '-';
        });
    const bool port_ok = !port.empty() && port.size() <= 5 &&
                         port.find_first_not_of("0123456789") == std::string::npos &&
                         std::stoul(port) >= 1 && std::stoul(port) <= 65535;
    if (!host_ok || !port_ok) throw bad();
    return host + ":" + port;
}

}  // namespace

Response link(Ctx& c) {
    const auto s = c.app.istate->hq_link();
    return json_response({{"state", s.state()},
                          {"endpoint", s.endpoint()},
                          {"device_id", s.device_id()},
                          {"last_error", s.last_error()},
                          {"last_online_unix_ms", s.last_online_unix_ms()},
                          {"spool_pending", s.spool_pending()},
                          {"config_revision", s.config_revision()}});
}

Response pair(Ctx& c) {
    const auto f = c.body_strings({"endpoint", "pairing_token", "ca_pem"});
    c.require_admin("hq.pair");
    instr::istate::PairHqRequest req;
    req.set_endpoint(checked_endpoint(f[0]));
    req.set_pairing_token(wc::trim(f[1]));
    if (req.pairing_token().empty()) throw ApiError::bad_request("pairing token required");
    if (!wc::trim(f[2]).empty()) {
        try {
            check_pem_certificates(f[2]);
        } catch (const TlsError& e) {
            throw ApiError::bad_request(std::string("CA certificate: ") + e.what());
        }
        req.set_ca_pem(f[2]);
    }
    req.set_actor(c.user);
    const auto reply = c.app.istate->pair_hq(req);
    if (!reply.ok()) {
        c.audit("hq.pair", req.endpoint() + ": failed: " + reply.error_code());
        return json_response({{"error", reply.error()}, {"error_code", reply.error_code()}}, 422);
    }
    c.audit("hq.pair", req.endpoint());
    return json_response({{"device_id", reply.device_id()}, {"endpoint", req.endpoint()}});
}

Response unpair(Ctx& c) {
    c.require_admin("hq.unpair");
    const auto ack = c.app.istate->unpair_hq(c.user);
    if (!ack.ok()) throw ApiError::engine("cannot unpair: " + ack.message());
    c.audit("hq.unpair");
    return json_response({{"unpaired", true}});
}

}  // namespace wcd::api::hq
