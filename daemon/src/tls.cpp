#include "tls.h"

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <sys/stat.h>

#include <memory>

#include "wc/log.h"

namespace wcd {
namespace {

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

// subjectAltName DNS:<name>, built without the textual config parser so the
// name cannot inject further entries.
X509_EXTENSION* dns_san(const std::string& name) {
    GENERAL_NAMES* names = sk_GENERAL_NAME_new_null();
    GENERAL_NAME* entry = GENERAL_NAME_new();
    ASN1_IA5STRING* value = ASN1_IA5STRING_new();
    ASN1_STRING_set(value, name.data(), static_cast<int>(name.size()));
    GENERAL_NAME_set0_value(entry, GEN_DNS, value);
    sk_GENERAL_NAME_push(names, entry);
    X509_EXTENSION* ext = X509V3_EXT_i2d(NID_subject_alt_name, 0, names);
    GENERAL_NAMES_free(names);
    check(ext != nullptr, "cannot encode subjectAltName");
    return ext;
}

void write_private(const wc::fs::path& path, const std::string& data) {
    const mode_t old = ::umask(0077);
    try {
        wc::write_file(path, data);
    } catch (...) {
        ::umask(old);
        throw;
    }
    ::umask(old);
}

}  // namespace

void ensure_self_signed(const wc::fs::path& cert_path, const wc::fs::path& key_path,
                        const std::string& requested) {
    const std::string hostname = requested.empty() ? "webconfig" : requested;
    if (wc::fs::exists(cert_path) && wc::fs::exists(key_path)) return;
    if (cert_path.has_parent_path()) wc::make_dirs(cert_path.parent_path());
    if (key_path.has_parent_path()) wc::make_dirs(key_path.parent_path());

    const Key key = new_p256();
    const Cert cert(X509_new());
    check(cert != nullptr, "out of memory");
    X509_set_version(cert.get(), 2);
    std::uint64_t serial = 0;
    check(RAND_bytes(reinterpret_cast<unsigned char*>(&serial), sizeof serial) == 1, "rng");
    ASN1_INTEGER_set_uint64(X509_get_serialNumber(cert.get()), serial >> 1);
    // A wide fixed window: devices without an RTC may boot with a wrong clock.
    check(ASN1_TIME_set_string_X509(X509_getm_notBefore(cert.get()), "19750101000000Z") == 1,
          "time");
    check(ASN1_TIME_set_string_X509(X509_getm_notAfter(cert.get()), "40960101000000Z") == 1,
          "time");
    set_common_name(X509_get_subject_name(cert.get()), hostname);
    X509_set_issuer_name(cert.get(), X509_get_subject_name(cert.get()));
    X509_set_pubkey(cert.get(), key.get());
    X509_EXTENSION* san = dns_san(hostname);
    X509_add_ext(cert.get(), san, -1);
    X509_EXTENSION_free(san);
    check(X509_sign(cert.get(), key.get(), EVP_sha256()) > 0, "signing failed");

    const Bio b(BIO_new(BIO_s_mem()));
    check(PEM_write_bio_X509(b.get(), cert.get()) == 1, "cannot encode certificate");
    wc::write_file(cert_path, bio_text(b.get()));
    write_private(key_path, key_pem(key.get()));
    spdlog::info("generated self-signed TLS cert at {}", cert_path.string());
}

void check_identity(const std::string& cert_pem, const std::string& key_text) {
    const Bio certs = memory_bio(cert_pem);
    const Cert leaf(PEM_read_bio_X509(certs.get(), nullptr, nullptr, nullptr));
    check(leaf != nullptr, "no certificate in pem");
    const Bio keys = memory_bio(key_text);
    // An empty passphrase stops OpenSSL prompting for encrypted keys.
    char none[] = "";
    const Key key(PEM_read_bio_PrivateKey(keys.get(), nullptr, nullptr, none));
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
    sk_X509_EXTENSION_push(exts, dns_san(cn));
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
