#include "wc/crypto.h"

#include <argon2.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

#include <cstdint>
#include <mutex>
#include <vector>

namespace wc {

namespace {
constexpr std::uint32_t kMemKib = 19 * 1024;
constexpr std::uint32_t kTime = 2;
constexpr std::uint32_t kLanes = 1;
constexpr std::size_t kTag = 32;
constexpr std::size_t kSalt = 16;

const unsigned char* uc(const std::string& s) {
    return reinterpret_cast<const unsigned char*>(s.data());
}
unsigned char* uc(std::string& s) { return reinterpret_cast<unsigned char*>(s.data()); }
// Each Argon2 call allocates kMemKib; running one at a time bounds the daemon's
// peak memory however many logins arrive together.
std::mutex argon2_mutex;

}  // namespace

std::string random_bytes(std::size_t n) {
    std::string out(n, '\0');
    if (n && RAND_bytes(uc(out), static_cast<int>(n)) != 1)
        throw CryptoError("random generation failed");
    return out;
}

std::string hex_encode(const std::string& bytes) {
    static const char* d = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const unsigned char c : bytes) {
        out.push_back(d[c >> 4]);
        out.push_back(d[c & 0xf]);
    }
    return out;
}

std::string base64_encode(const std::string& bytes) {
    std::string out(4 * ((bytes.size() + 2) / 3) + 1, '\0');
    const int n = EVP_EncodeBlock(uc(out), uc(bytes), static_cast<int>(bytes.size()));
    out.resize(static_cast<std::size_t>(n));
    return out;
}

std::optional<std::string> base64_decode(const std::string& text) {
    // Strict: padded standard alphabet only, no whitespace.
    if (text.size() % 4 != 0) return std::nullopt;
    if (text.empty()) return std::string();
    std::size_t pad = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        const bool alpha = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                           (c >= '0' && c <= '9') || c == '+' || c == '/';
        if (c == '=') {
            if (i + 2 < text.size()) return std::nullopt;
            ++pad;
        } else if (!alpha || pad) {
            return std::nullopt;
        }
    }
    std::string out(text.size() / 4 * 3, '\0');
    const int n = EVP_DecodeBlock(uc(out), uc(text), static_cast<int>(text.size()));
    if (n < 0) return std::nullopt;
    out.resize(static_cast<std::size_t>(n) - pad);
    return out;
}

std::string sha256(const std::string& bytes) {
    std::string out(SHA256_DIGEST_LENGTH, '\0');
    SHA256(uc(bytes), bytes.size(), uc(out));
    return out;
}

bool constant_time_equal(const std::string& a, const std::string& b) {
    return a.size() == b.size() && CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}

std::string hash_password(const std::string& password) {
    const auto salt = random_bytes(kSalt);
    std::vector<char> encoded(argon2_encodedlen(kTime, kMemKib, kLanes, kSalt, kTag, Argon2_id));
    const std::lock_guard lock(argon2_mutex);
    const int rc =
        argon2id_hash_encoded(kTime, kMemKib, kLanes, password.data(), password.size(), salt.data(),
                              salt.size(), kTag, encoded.data(), encoded.size());
    if (rc != ARGON2_OK) throw CryptoError(argon2_error_message(rc));
    return std::string(encoded.data());
}

Verify verify_password(const std::string& password, const std::string& phc) {
    argon2_type type;
    if (phc.rfind("$argon2id$", 0) == 0)
        type = Argon2_id;
    else if (phc.rfind("$argon2i$", 0) == 0)
        type = Argon2_i;
    else if (phc.rfind("$argon2d$", 0) == 0)
        type = Argon2_d;
    else
        return Verify::BadHash;
    const std::lock_guard lock(argon2_mutex);
    const int rc = argon2_verify(phc.c_str(), password.data(), password.size(), type);
    if (rc == ARGON2_OK) return Verify::Ok;
    if (rc == ARGON2_VERIFY_MISMATCH) return Verify::Mismatch;
    return Verify::BadHash;
}

std::string argon2id_raw(const std::string& passphrase, const std::string& salt) {
    std::string out(kTag, '\0');
    const std::lock_guard lock(argon2_mutex);
    const int rc = argon2id_hash_raw(kTime, kMemKib, kLanes, passphrase.data(), passphrase.size(),
                                     salt.data(), salt.size(), uc(out), out.size());
    if (rc != ARGON2_OK)
        throw CryptoError(std::string("argon2 derive: ") + argon2_error_message(rc));
    return out;
}

}  // namespace wc
