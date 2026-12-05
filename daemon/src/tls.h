// Certificates, keys and signature checks (OpenSSL).
#pragma once
#include <stdexcept>
#include <string>

#include "wc/fs.h"

namespace wcd {

struct TlsError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Creates a P-256 self-signed pair unless both files already exist.
void ensure_self_signed(const wc::fs::path& cert, const wc::fs::path& key,
                        const std::string& hostname);
// Throws unless the PEM holds a certificate chain and its matching private key.
void check_identity(const std::string& cert_pem, const std::string& key_pem);
// {csr_pem, key_pem}
std::pair<std::string, std::string> generate_csr(const std::string& cn);
// Throws unless the text has at least one well-formed CERTIFICATE block.
void check_pem_certificates(const std::string& pem);
bool ed25519_verify(const std::string& public_key, const std::string& message,
                    const std::string& signature);

}  // namespace wcd
