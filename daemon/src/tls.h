// Certificates, keys and signature checks (OpenSSL).
#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>

#include "wc/fs.h"

namespace wcd {

struct TlsError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Clock {
    std::int64_t now = 0;  // Unix time
    bool synced = false;   // set from a time source, so it can be believed
};
Clock system_clock();
// The earliest time a correct clock can show.
std::int64_t build_epoch();

// Makes sure a usable certificate and key are on disk and returns whether the
// files changed. A missing or damaged pair gets a new self-signed P-256 one. A
// self-signed pair made here is renewed (same key) before it expires, and when
// a synchronised clock shows that it was made at a wrong time. An uploaded
// certificate is never renewed.
bool ensure_self_signed(const wc::fs::path& cert, const wc::fs::path& key,
                        const std::string& hostname, const Clock& clock = system_clock());
// Throws unless the PEM holds a certificate chain and its matching private key.
void check_identity(const std::string& cert_pem, const std::string& key_pem);
// {csr_pem, key_pem}
std::pair<std::string, std::string> generate_csr(const std::string& cn);
// Throws unless the text has at least one well-formed CERTIFICATE block.
void check_pem_certificates(const std::string& pem);
bool ed25519_verify(const std::string& public_key, const std::string& message,
                    const std::string& signature);

}  // namespace wcd
