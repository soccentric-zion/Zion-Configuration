#include <sys/stat.h>

#include <fcntl.h>
#include <unistd.h>
#include <algorithm>

#include "../tls.h"
#include "api.h"
#include "wc/process.h"

namespace wcd::api::security {
namespace {

void validate_cert_id(const std::string& id) {
    const bool ok = !id.empty() && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '-' || c == '_';
    });
    if (!ok) throw ApiError::bad_request("cert id must be non-empty alnum/-/_ only");
}

bool looks_like_iso_date(const std::string& text) {
    const std::string s = wc::trim(text);
    if (s.size() < 10 || s[4] != '-' || s[7] != '-') return false;
    for (const std::size_t i : {0u, 1u, 2u, 3u, 5u, 6u, 8u, 9u})
        if (s[i] < '0' || s[i] > '9') return false;
    return true;
}

// Writes and fsyncs a file readable by the owner only until renamed.
bool write_synced(const wc::fs::path& path, const std::string& data, mode_t mode) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    if (fd < 0) return false;
    bool ok = ::fchmod(fd, mode) == 0;
    std::size_t done = 0;
    while (ok && done < data.size()) {
        const ssize_t n = ::write(fd, data.data() + done, data.size() - done);
        ok = n > 0;
        if (ok) done += static_cast<std::size_t>(n);
    }
    ok = ok && ::fsync(fd) == 0;
    return ::close(fd) == 0 && ok;
}

}  // namespace

Response get(Ctx& c) { return json_response(Json(c.engine().load().security)); }

Response put(Ctx& c) {
    const auto req = c.body_as<wc::SecurityConfig>();
    c.require_admin("security.put");
    const auto cfg = c.engine().update([&](wc::Config& cur) { cur.security = req; });
    c.audit("security.put");
    return json_response(Json(cfg.security));
}

Response apply(Ctx& c) {
    c.require_admin("security.apply");
    c.engine().validate("wireguard");
    c.apply_and_audit("wireguard");
    return json_response({{"applied", {"wireguard"}}});
}

Response wg_pubkey(Ctx& c) {
    const auto key_path = c.root().webconfig_dir() / "wireguard.key";
    const bool has = wc::fs::exists(key_path);
    std::string pubkey;
    if (has && c.root().is_real_root()) {
        const auto r = wc::run_process("wg", {"pubkey"}, wc::try_read_file(key_path).value_or(""));
        if (!r.started) throw ApiError::internal();
        pubkey = wc::trim(r.out);
    }
    return json_response({{"public_key", pubkey}, {"has_private_key", has}});
}

Response generate_csr(Ctx& c) {
    const auto cn = c.body_strings({"cn"})[0];
    c.require_admin("security.csr");
    std::pair<std::string, std::string> out;
    try {
        out = wcd::generate_csr(cn);
    } catch (const TlsError& e) {
        throw ApiError::bad_request(e.what());
    }
    c.audit("security.csr", cn);
    return json_response({{"csr", out.first}, {"private_key", out.second}});
}

Response upload_tls_identity(Ctx& c) {
    const auto f = c.body_strings({"cert", "key"});
    c.require_admin("security.tls.upload");
    if (wc::trim(f[0]).empty() || wc::trim(f[1]).empty())
        throw ApiError::bad_request("cert and key are both required");
    try {
        check_identity(f[0], f[1]);
    } catch (const TlsError& e) {
        throw ApiError::bad_request(std::string("invalid cert/key pair: ") + e.what());
    }
    const auto dir = c.root().webconfig_dir();
    std::error_code ec;
    wc::fs::create_directories(dir, ec);
    const auto cert_tmp = dir / "cert.pem.new";
    const auto key_tmp = dir / "key.pem.new";
    if (ec || !write_synced(cert_tmp, f[0], 0644) || !write_synced(key_tmp, f[1], 0600))
        throw ApiError::internal();
    wc::fs::rename(key_tmp, dir / "key.pem", ec);
    if (!ec) wc::fs::rename(cert_tmp, dir / "cert.pem", ec);
    if (ec) throw ApiError::internal();
    c.audit("security.tls.upload");
    return json_response({{"ok", true}, {"restart_required", true}});
}

Response exposure(Ctx& c) {
    const auto cfg = c.engine().load();
    Json per_iface = Json::array();
    for (const auto& iface : cfg.network.interfaces) {
        if (!iface.enabled) continue;
        const Json full = Json(iface);
        per_iface.push_back(
            {{"interface", iface.name}, {"open_services", full.at("open_services")}});
    }
    return json_response({{"ui_always_reachable", true},
                          {"plain_http", cfg.security.allow_plain_http},
                          {"per_interface", per_iface}});
}

Response trust(Ctx& c) {
    const auto& m = c.app.manifest;
    const auto path = c.root().share_dir() / "platform-status.json";
    std::optional<std::string> signing, verity, encryption;
    bool available = false;
    if (const auto raw = wc::try_read_file(path)) {
        try {
            const Json j = wc::parse_json(*raw);
            wc::expect_object(j);
            wc::field(j, "update_signing_key_id", signing);
            wc::field(j, "verity_status", verity);
            wc::field(j, "encryption_status", encryption);
            available = true;
        } catch (const wc::JsonError& e) {
            spdlog::warn("{} present but failed to parse; trust status unavailable: {}",
                         path.string(), e.what());
            signing.reset();
            verity.reset();
            encryption.reset();
        }
    }
    return json_response({{"secure_boot", m.secure_boot},
                          {"tpm_present", m.has_tpm},
                          {"platform_status_available", available},
                          {"update_signing_key_id", wc::encode(signing)},
                          {"verity_status", wc::encode(verity)},
                          {"encryption_status", wc::encode(encryption)}});
}

Response certs(Ctx& c) {
    return json_response(Json(c.engine().load().security).at("certificates"));
}

Response upload_cert(Ctx& c) {
    const auto f = c.body_strings({"id", "kind", "subject", "not_after", "pem"});
    c.require_admin("security.certs.upload");
    const wc::CertMeta meta{f[0], f[1], f[2], f[3]};
    validate_cert_id(meta.id);
    if (meta.kind != "ca" && meta.kind != "client")
        throw ApiError::bad_request("kind must be ca|client");
    if (wc::trim(meta.subject).empty()) throw ApiError::bad_request("subject required");
    if (!looks_like_iso_date(meta.not_after))
        throw ApiError::bad_request(
            "not_after must be ISO-8601 (YYYY-MM-DD or YYYY-MM-DDTHH:MM:SSZ)");
    try {
        check_pem_certificates(f[4]);
    } catch (const TlsError& e) {
        throw ApiError::bad_request(e.what());
    }
    const auto dir = c.root().webconfig_dir() / "certs";
    try {
        wc::make_dirs(dir);
        wc::write_file(dir / (meta.id + ".pem"), f[4]);
    } catch (const std::system_error&) {
        throw ApiError::internal();
    }
    c.engine().update([&](wc::Config& cur) {
        for (auto& existing : cur.security.certificates) {
            if (existing.id != meta.id) continue;
            existing = meta;
            return;
        }
        cur.security.certificates.push_back(meta);
    });
    c.audit("security.certs.upload", meta.kind + ":" + meta.id);
    return json_response({{"id", meta.id},
                          {"kind", meta.kind},
                          {"subject", meta.subject},
                          {"not_after", meta.not_after}});
}

Response delete_cert(Ctx& c) {
    c.require_admin("security.certs.delete");
    const auto& id = c.params[0];
    validate_cert_id(id);
    std::error_code ec;
    wc::fs::remove(c.root().webconfig_dir() / "certs" / (id + ".pem"), ec);
    const auto current = c.engine().load().security.certificates;
    const auto same = [&](const wc::CertMeta& m) { return m.id == id; };
    if (std::none_of(current.begin(), current.end(), same)) throw ApiError::not_found();
    c.engine().update([&](wc::Config& cur) {
        auto& list = cur.security.certificates;
        list.erase(std::remove_if(list.begin(), list.end(), same), list.end());
    });
    c.audit("security.certs.delete", id);
    return json_response({{"deleted", id}});
}

}  // namespace wcd::api::security
