// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// AES-256-GCM of <xodk/crypto/cipher.hpp> on Mbed TLS's (third_party/mbedtls/library/gcm.c). In a file of its own, so
// that a program which uses the older ciphers alone links no AES.

#include <xodk/crypto/cipher.hpp>

#include <algorithm>
#include <mbedtls/gcm.h>

namespace xodk::crypto::cipher {

namespace {

constexpr unsigned int AES_256_KEY_BITS = 256;

// An Mbed TLS GCM context with the key set, freed with its scope; IsReady is false when the key was not taken.
class GCMContext {
public:
    explicit GCMContext(std::span<const std::byte, AES_256_KEY_BYTES> key)
    {
        mbedtls_gcm_init(&context);
        ready = mbedtls_gcm_setkey(&context, MBEDTLS_CIPHER_ID_AES, reinterpret_cast<const unsigned char *>(key.data()), AES_256_KEY_BITS) == 0;
    }

    ~GCMContext()
    {
        mbedtls_gcm_free(&context);
    }

    GCMContext(const GCMContext &) = delete;
    GCMContext &operator=(const GCMContext &) = delete;

    [[nodiscard]] bool IsReady() const
    {
        return ready;
    }

    mbedtls_gcm_context context;

private:
    bool ready = false;
};

}  // namespace

bool SealAESGCM(std::span<const std::byte, AES_256_KEY_BYTES> key, std::span<const std::byte, GCM_NONCE_BYTES> nonce,
                std::span<const std::byte> additionalData, std::span<const std::byte> message, std::span<std::byte> output)
{
    if (output.size() != message.size() + GCM_TAG_BYTES)
        return false;
    GCMContext gcm(key);
    if (!gcm.IsReady())
        return false;
    auto *out = reinterpret_cast<unsigned char *>(output.data());
    return mbedtls_gcm_crypt_and_tag(&gcm.context, MBEDTLS_GCM_ENCRYPT, message.size(), reinterpret_cast<const unsigned char *>(nonce.data()),
                                     nonce.size(), reinterpret_cast<const unsigned char *>(additionalData.data()), additionalData.size(),
                                     reinterpret_cast<const unsigned char *>(message.data()), out, GCM_TAG_BYTES, out + message.size()) == 0;
}

bool OpenAESGCM(std::span<const std::byte, AES_256_KEY_BYTES> key, std::span<const std::byte, GCM_NONCE_BYTES> nonce,
                std::span<const std::byte> additionalData, std::span<const std::byte> sealed, std::span<std::byte> output)
{
    std::fill(output.begin(), output.end(), std::byte{0});
    if (sealed.size() < GCM_TAG_BYTES || output.size() != sealed.size() - GCM_TAG_BYTES)
        return false;
    GCMContext gcm(key);
    if (!gcm.IsReady())
        return false;
    const auto *in = reinterpret_cast<const unsigned char *>(sealed.data());
    bool opened = mbedtls_gcm_auth_decrypt(&gcm.context, output.size(), reinterpret_cast<const unsigned char *>(nonce.data()), nonce.size(),
                                           reinterpret_cast<const unsigned char *>(additionalData.data()), additionalData.size(),
                                           in + output.size(), GCM_TAG_BYTES, in, reinterpret_cast<unsigned char *>(output.data())) == 0;
    if (!opened)
        std::fill(output.begin(), output.end(), std::byte{0});
    return opened;
}

}  // namespace xodk::crypto::cipher
