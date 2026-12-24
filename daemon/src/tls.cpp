#include "tls.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <sys/timex.h>

#include <algorithm>
#include <ctime>
#include <memory>
#include <optional>
#include <vector>

#include "wc/log.h"

namespace wcd {
namespace {

constexpr std::int64_t kDay = 24 * 3600;
// Some browsers reject a server certificate valid for more than 825 days.
constexpr std::int64_t kLifetime = 824 * kDay;
constexpr std::int64_t kRenewBefore = 30 * kDay;
constexpr std::int64_t kPlausibleAge = 10 * 365 * kDay;
// Marks certificates made here, which may be renewed.
constexpr const char* kOwnOrganisation = "WebConfig self-signed";

template <class T, void (*Free)(T*)>
struct Deleter {
    void operator()(T* p) const { Free(p); }
};
void free_bio(BIO* b) { BIO_free(b); }
using Bio = std::unique_ptr<BIO, Deleter<BIO, free_bio>>;
using Key = std::unique_ptr<EVP_PKEY, Deleter<EVP_PKEY, EVP_PKEY_free>>;
using Cert = std::unique_ptr<X509, Deleter<X509, X509_free>>;
using Csr = std::unique_ptr<X509_REQ, Deleter<X509_REQ, X509_REQ_free>>;
using MdCtx = std::unique_ptr<EVP_MD_CTX, Deleter<EVP_MD_CTX, EVP_MD_CTX_free>>;

void check(bool ok, const char* what) {
    if (ok) return;
    ERR_clear_error();
    throw TlsError(std::string("tls error: ") + what);
}

Bio memory_bio(const std::string& data) {
    Bio b(BIO_new_mem_buf(data.data(), static_cast<int>(data.size())));
    check(b != nullptr, "out of memory");
    return b;
}

std::string bio_text(BIO* b) {
    char* data = nullptr;
    const long n = BIO_get_mem_data(b, &data);
    return std::string(data, static_cast<std::size_t>(n));
}

Key new_p256() {
    Key k(EVP_EC_gen("P-256"));
    check(k != nullptr, "key generation failed");
    return k;
}

std::string key_pem(EVP_PKEY* k) {
    Bio b(BIO_new(BIO_s_mem()));
    check(PEM_write_bio_PrivateKey(b.get(), k, nullptr, nullptr, 0, nullptr, nullptr) == 1,
          "cannot encode key");
    return bio_text(b.get());
}

void set_common_name(X509_NAME* name, const std::string& cn) {
    check(X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_UTF8,
                                     reinterpret_cast<const unsigned char*>(cn.data()),
                                     static_cast<int>(cn.size()), -1, 0) == 1,
          "invalid common name");
}

// subjectAltName from plain values, built without the textual config parser so
// a name cannot inject further entries.
X509_EXTENSION* subject_alt_names(const std::vector<std::string>& dns,
                                  const std::vector<std::string>& addresses = {}) {
    GENERAL_NAMES* names = sk_GENERAL_NAME_new_null();
    const auto add = [&](int type, ASN1_STRING* value, const std::string& bytes) {
        GENERAL_NAME* entry = GENERAL_NAME_new();
        ASN1_STRING_set(value, bytes.data(), static_cast<int>(bytes.size()));
        GENERAL_NAME_set0_value(entry, type, value);
        sk_GENERAL_NAME_push(names, entry);
    };
    for (const auto& name : dns) add(GEN_DNS, ASN1_IA5STRING_new(), name);
    for (const auto& ip : addresses) add(GEN_IPADD, ASN1_OCTET_STRING_new(), ip);
    X509_EXTENSION* ext = X509V3_EXT_i2d(NID_subject_alt_name, 0, names);
    GENERAL_NAMES_free(names);
    check(ext != nullptr, "cannot encode subjectAltName");
    return ext;
}

// Loopback and the addresses the device has right now, in network byte order.
std::vector<std::string> local_addresses() {
    std::vector<std::string> out = {std::string("\x7f\0\0\x01", 4), std::string(15, '\0') + '\1'};
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return out;
    for (const ifaddrs* i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || (i->ifa_flags & IFF_LOOPBACK)) continue;
        if (i->ifa_addr->sa_family == AF_INET) {
            const auto* a = reinterpret_cast<const sockaddr_in*>(i->ifa_addr);
            out.emplace_back(reinterpret_cast<const char*>(&a->sin_addr), sizeof a->sin_addr);
        } else if (i->ifa_addr->sa_family == AF_INET6) {
            const auto* a = reinterpret_cast<const sockaddr_in6*>(i->ifa_addr);
            if (IN6_IS_ADDR_LINKLOCAL(&a->sin6_addr)) continue;  // no browser can use it
            out.emplace_back(reinterpret_cast<const char*>(&a->sin6_addr), sizeof a->sin6_addr);
        }
    }
    freeifaddrs(list);
    return out;
}

void add_extension(X509* cert, int nid, const char* value) {
    X509_EXTENSION* ext = X509V3_EXT_conf_nid(nullptr, nullptr, nid, value);
    check(ext != nullptr, "cannot encode extension");
    X509_add_ext(cert, ext, -1);
    X509_EXTENSION_free(ext);
}

Cert read_certificate(const std::string& pem) {
    const Bio b = memory_bio(pem);
    Cert c(PEM_read_bio_X509(b.get(), nullptr, nullptr, nullptr));
    ERR_clear_error();
    return c;
}

Key read_key(const std::string& pem) {
    const Bio b = memory_bio(pem);
    // An empty passphrase stops OpenSSL prompting for encrypted keys.
    char none[] = "";
    Key k(PEM_read_bio_PrivateKey(b.get(), nullptr, nullptr, none));
    ERR_clear_error();
    return k;
}

bool made_here(X509* cert) {
    char organisation[64] = "";
    X509_NAME_get_text_by_NID(X509_get_subject_name(cert), NID_organizationName, organisation,
                              sizeof organisation);
    return std::string(organisation) == kOwnOrganisation;
}

bool is_pair(const std::optional<std::string>& cert, const std::optional<std::string>& key) {
    if (!cert || !key) return false;
    try {
        check_identity(*cert, *key);
        return true;
    } catch (const TlsError&) {
        return false;
    }
}

}  // namespace

Clock system_clock() {
    timex t{};
    const int state = adjtimex(&t);
    return {static_cast<std::int64_t>(std::time(nullptr)),
            state >= 0 && state != TIME_ERROR && !(t.status & STA_UNSYNC)};
}

std::int64_t build_epoch() { return WEBCONFIG_BUILD_EPOCH; }

bool ensure_self_signed(const wc::fs::path& cert_path, const wc::fs::path& key_path,
                        const std::string& requested, const Clock& clock) {
    const std::string hostname = requested.empty() ? "webconfig" : requested;
    // Without an RTC battery the clock starts at the epoch or at the image's
    // build time; a bad RTC can also be far ahead. Use the nearest time it can be.
    std::int64_t now = std::max(clock.now, build_epoch());
    if (!clock.synced && now > build_epoch() + kPlausibleAge) now = build_epoch();

    const auto cert_text = wc::try_read_file(cert_path);
    const auto key_text = wc::try_read_file(key_path);
    Key key;
    if (is_pair(cert_text, key_text)) {
        const Cert current = read_certificate(*cert_text);
        if (!made_here(current.get())) return false;
        std::time_t until = static_cast<std::time_t>(now + kRenewBefore);
        std::time_t since = static_cast<std::time_t>(now);
        const bool expiring = X509_cmp_time(X509_get0_notAfter(current.get()), &until) <= 0;
        // A clock that is behind (after a restart) says nothing about the certificate.
        const bool too_early =
            clock.synced && X509_cmp_time(X509_get0_notBefore(current.get()), &since) > 0;
        if (!expiring && !too_early) return false;
        key = read_key(*key_text);  // kept, so a pinned key stays valid
    } else {
        // An upload replaces the key first; power may have failed before the certificate.
        auto pending = cert_path;
        pending += ".new";
        if (is_pair(wc::try_read_file(pending), key_text)) {
            wc::fs::rename(pending, cert_path);
            spdlog::warn("finished an interrupted certificate upload");
            return true;
        }
        if (cert_text || key_text)
            spdlog::error("the TLS certificate and key at {} are unusable; replacing them",
                          cert_path.string());
    }
    if (cert_path.has_parent_path()) wc::make_dirs(cert_path.parent_path());
    if (key_path.has_parent_path()) wc::make_dirs(key_path.parent_path());
    if (!key) key = new_p256();

    const Cert cert(X509_new());
    check(cert != nullptr, "out of memory");
    X509_set_version(cert.get(), 2);
    std::uint64_t serial = 0;
    check(RAND_bytes(reinterpret_cast<unsigned char*>(&serial), sizeof serial) == 1, "rng");
    ASN1_INTEGER_set_uint64(X509_get_serialNumber(cert.get()), serial >> 1);
    const auto from = static_cast<std::time_t>(now - kDay);  // browsers may be a little behind
    check(ASN1_TIME_set(X509_getm_notBefore(cert.get()), from) != nullptr, "time");
    check(ASN1_TIME_set(X509_getm_notAfter(cert.get()), from + kLifetime) != nullptr, "time");
    X509_NAME* subject = X509_get_subject_name(cert.get());
    check(X509_NAME_add_entry_by_txt(subject, "O", MBSTRING_ASC,
                                     reinterpret_cast<const unsigned char*>(kOwnOrganisation), -1,
                                     -1, 0) == 1,
          "invalid organisation");
    set_common_name(subject, hostname);
    X509_set_issuer_name(cert.get(), subject);
    X509_set_pubkey(cert.get(), key.get());
    add_extension(cert.get(), NID_basic_constraints, "critical,CA:FALSE");
    add_extension(cert.get(), NID_key_usage, "critical,digitalSignature");
    add_extension(cert.get(), NID_ext_key_usage, "serverAuth");
    std::vector<std::string> names = {hostname};
    if (hostname.find('.') == std::string::npos) names.push_back(hostname + ".local");
    if (hostname != "localhost") names.emplace_back("localhost");
    X509_EXTENSION* san = subject_alt_names(names, local_addresses());
    X509_add_ext(cert.get(), san, -1);
    X509_EXTENSION_free(san);
    check(X509_sign(cert.get(), key.get(), EVP_sha256()) > 0, "signing failed");

    const Bio b(BIO_new(BIO_s_mem()));
    check(PEM_write_bio_X509(b.get(), cert.get()) == 1, "cannot encode certificate");
    wc::write_private_file(key_path, key_pem(key.get()));
    wc::write_private_file(cert_path, bio_text(b.get()));
    spdlog::info("generated self-signed TLS cert at {}", cert_path.string());
    return true;
}

void check_identity(const std::string& cert_pem, const std::string& key_text) {
    const Cert leaf = read_certificate(cert_pem);
    check(leaf != nullptr, "no certificate in pem");
    const Key key = read_key(key_text);
    check(key != nullptr, "no private key in pem");
    check(X509_check_private_key(leaf.get(), key.get()) == 1, "key does not match certificate");
}

std::pair<std::string, std::string> generate_csr(const std::string& cn) {
    const Key key = new_p256();
    const Csr req(X509_REQ_new());
    check(req != nullptr, "out of memory");
    set_common_name(X509_REQ_get_subject_name(req.get()), cn);
    X509_REQ_set_pubkey(req.get(), key.get());
    STACK_OF(X509_EXTENSION)* exts = sk_X509_EXTENSION_new_null();
    sk_X509_EXTENSION_push(exts, subject_alt_names({cn}));
    X509_REQ_add_extensions(req.get(), exts);
    sk_X509_EXTENSION_pop_free(exts, X509_EXTENSION_free);
    check(X509_REQ_sign(req.get(), key.get(), EVP_sha256()) > 0, "signing failed");
    const Bio b(BIO_new(BIO_s_mem()));
    check(PEM_write_bio_X509_REQ(b.get(), req.get()) == 1, "cannot encode request");
    return {bio_text(b.get()), key_pem(key.get())};
}

void check_pem_certificates(const std::string& pem) {
    const Bio b = memory_bio(pem);
    bool found = false;
    for (;;) {
        char* name = nullptr;
        char* header = nullptr;
        unsigned char* data = nullptr;
        long len = 0;
        if (PEM_read_bio(b.get(), &name, &header, &data, &len) != 1) break;
        if (std::string(name) == "CERTIFICATE") found = true;
        OPENSSL_free(name);
        OPENSSL_free(header);
        OPENSSL_free(data);
    }
    const unsigned long err = ERR_peek_last_error();
    ERR_clear_error();
    if (err != 0 && ERR_GET_REASON(err) != PEM_R_NO_START_LINE)
        throw TlsError("pem parse error: malformed block");
    if (!found) throw TlsError("no certificate found in pem");
}

bool ed25519_verify(const std::string& public_key, const std::string& message,
                    const std::string& signature) {
    const Key key(EVP_PKEY_new_raw_public_key(
        EVP_PKEY_ED25519, nullptr, reinterpret_cast<const unsigned char*>(public_key.data()),
        public_key.size()));
    const MdCtx ctx(EVP_MD_CTX_new());
    const bool ok =
        key && ctx && EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) == 1 &&
        EVP_DigestVerify(ctx.get(), reinterpret_cast<const unsigned char*>(signature.data()),
                         signature.size(), reinterpret_cast<const unsigned char*>(message.data()),
                         message.size()) == 1;
    ERR_clear_error();
    return ok;
}

}  // namespace wcd
