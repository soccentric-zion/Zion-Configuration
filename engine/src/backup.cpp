#include "wc/backup.h"

#include <openssl/evp.h>

#include <memory>

#include "wc/crypto.h"

namespace wc {

namespace {
const char* kFormat = "webconfig-encrypted-backup-v1";
constexpr int kTagLen = 16;
constexpr std::size_t kNonceLen = 12;

struct CtxFree {
    void operator()(EVP_CIPHER_CTX* c) const { EVP_CIPHER_CTX_free(c); }
};
using Ctx = std::unique_ptr<EVP_CIPHER_CTX, CtxFree>;

const unsigned char* uc(const std::string& s) {
    return reinterpret_cast<const unsigned char*>(s.data());
}
unsigned char* uc(std::string& s) { return reinterpret_cast<unsigned char*>(s.data()); }

BackupError crypto(const std::string& m) { return BackupError("backup crypto error: " + m); }

std::string derive(const std::string& passphrase, const std::string& salt) {
    try {
        return argon2id_raw(passphrase, salt);
    } catch (const CryptoError& e) {
        throw crypto(e.what());
    }
}
}  // namespace

void to_json(Json& j, const EncryptedBackup& v) {
    j = {{"format", v.format},
         {"kdf", v.kdf},
         {"salt", v.salt},
         {"nonce", v.nonce},
         {"ciphertext", v.ciphertext}};
}
void from_json(const Json& j, EncryptedBackup& v) {
    expect_object(j);
    required(j, "format", v.format);
    required(j, "kdf", v.kdf);
    required(j, "salt", v.salt);
    required(j, "nonce", v.nonce);
    required(j, "ciphertext", v.ciphertext);
}

EncryptedBackup encrypt_backup(const std::string& payload, const std::string& passphrase) {
    const auto salt = random_bytes(16);
    const auto key = derive(passphrase, salt);
    const auto nonce = random_bytes(kNonceLen);

    Ctx ctx(EVP_CIPHER_CTX_new());
    std::string out(payload.size() + kTagLen, '\0');
    int len = 0;
    int total = 0;
    if (!ctx ||
        EVP_EncryptInit_ex(ctx.get(), EVP_chacha20_poly1305(), nullptr, uc(key), uc(nonce)) !=
            1 ||
        EVP_EncryptUpdate(ctx.get(), uc(out), &len, uc(payload),
                          static_cast<int>(payload.size())) != 1)
        throw crypto("encryption (seal) failed");
    total = len;
    if (EVP_EncryptFinal_ex(ctx.get(), uc(out) + total, &len) != 1)
        throw crypto("encryption (seal) failed");
    total += len;
    if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_AEAD_GET_TAG, kTagLen, uc(out) + total) != 1)
        throw crypto("encryption (seal) failed");
    out.resize(static_cast<std::size_t>(total + kTagLen));
    return {kFormat, "argon2id", base64_encode(salt), base64_encode(nonce), base64_encode(out)};
}

std::string decrypt_backup(const EncryptedBackup& env, const std::string& passphrase) {
    if (env.format != kFormat) throw crypto("unsupported backup format: " + env.format);
    if (env.kdf != "argon2id") throw crypto("unsupported kdf: " + env.kdf);
    const auto salt = base64_decode(env.salt);
    const auto nonce = base64_decode(env.nonce);
    auto data = base64_decode(env.ciphertext);
    if (!salt || !nonce || !data) throw BackupError("backup base64 error: invalid input");
    if (nonce->size() != kNonceLen) throw crypto("nonce must be 12 bytes");
    const char* failed = "decryption failed: wrong passphrase or corrupt backup";
    if (data->size() < kTagLen) throw crypto(failed);
    const auto key = derive(passphrase, *salt);
    std::string tag = data->substr(data->size() - kTagLen);
    data->resize(data->size() - kTagLen);

    Ctx ctx(EVP_CIPHER_CTX_new());
    std::string out(data->size() + 1, '\0');
    int len = 0;
    if (!ctx ||
        EVP_DecryptInit_ex(ctx.get(), EVP_chacha20_poly1305(), nullptr, uc(key), uc(*nonce)) !=
            1 ||
        EVP_DecryptUpdate(ctx.get(), uc(out), &len, uc(*data),
                          static_cast<int>(data->size())) != 1)
        throw crypto(failed);
    const int total = len;
    if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_AEAD_SET_TAG, kTagLen, uc(tag)) != 1 ||
        EVP_DecryptFinal_ex(ctx.get(), uc(out) + total, &len) != 1)
        throw crypto(failed);
    out.resize(static_cast<std::size_t>(total + len));
    return out;
}

}  // namespace wc
