// Passphrase-encrypted backup envelope (Argon2id + ChaCha20-Poly1305).
#pragma once
#include <stdexcept>
#include <string>

#include "wc/json_util.h"

namespace wc {

struct BackupError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct EncryptedBackup {
    std::string format;
    std::string kdf;
    std::string salt;
    std::string nonce;
    std::string ciphertext;
};
void to_json(Json& j, const EncryptedBackup& v);
void from_json(const Json& j, EncryptedBackup& v);

EncryptedBackup encrypt_backup(const std::string& payload, const std::string& passphrase);
std::string decrypt_backup(const EncryptedBackup& env, const std::string& passphrase);

}  // namespace wc
