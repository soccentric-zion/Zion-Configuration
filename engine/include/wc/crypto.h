// Random bytes, base64, hex, SHA-256 and Argon2.
#pragma once
#include <optional>
#include <stdexcept>
#include <string>

namespace wc {

struct CryptoError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

std::string random_bytes(std::size_t n);
std::string hex_encode(const std::string& bytes);
std::string base64_encode(const std::string& bytes);  // standard, padded
std::optional<std::string> base64_decode(const std::string& text);
std::string sha256(const std::string& bytes);  // raw 32 bytes
bool constant_time_equal(const std::string& a, const std::string& b);

// PHC-string Argon2id, m=19456 t=2 p=1, 16-byte salt, 32-byte tag.
std::string hash_password(const std::string& password);
enum class Verify { Ok, Mismatch, BadHash };
Verify verify_password(const std::string& password, const std::string& phc);
std::string argon2id_raw(const std::string& passphrase, const std::string& salt);

}  // namespace wc
