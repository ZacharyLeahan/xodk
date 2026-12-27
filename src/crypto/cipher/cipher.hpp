// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The older ciphers that protocols and file formats of the console's time name: DES and triple DES (FIPS 46-3) over
// whole blocks, in ECB or CBC mode, and the RC4 stream cipher. All three are broken or weak by today's measure: use
// them where a protocol or a format names them, and TLS (<xodk/network/tls.hpp>) for anything new. And one cipher of
// today for a message sealed for one receiver: AES-256 in Galois/Counter Mode (NIST SP 800-38D), which encrypts a
// message and proves that it was not changed. Mbed TLS's DES and AES inside, its names private. The C API is
// <xodk/crypto/cipher.h>.
//
//     std::array<std::byte, 24> key = ...;
//     std::array<std::byte, 8> start = ...;
//     if (!cipher::EncryptBlocks(cipher::BlockCipher::TRIPLE_DES, key, start, message, message))
//         return;
//
// Built for the PC as well, for the host tests.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace xodk::crypto::cipher {

// --- DES and triple DES

enum class BlockCipher : uint8_t {
    DES,         // a key of 8 bytes (56 bits used: each byte's lowest bit is a parity bit, which is ignored)
    TRIPLE_DES,  // a key of 24 bytes: three DES keys, encrypt-decrypt-encrypt
};

inline constexpr size_t DES_BLOCK_BYTES = 8;
inline constexpr size_t DES_KEY_BYTES = 8;
inline constexpr size_t TRIPLE_DES_KEY_BYTES = 24;

// Encrypts input into output, block by block. start empty: ECB mode (each block by itself); start of 8 bytes: CBC mode
// with it as the initialization vector. input is a whole number of 8-byte blocks (the caller pads) and output at
// least as long; they may be the same buffer. False, with output untouched, when a size is wrong.
[[nodiscard]] bool EncryptBlocks(BlockCipher cipher, std::span<const std::byte> key, std::span<const std::byte> start,
                                 std::span<const std::byte> input, std::span<std::byte> output);

// Decrypts what EncryptBlocks made with the same cipher, key and start.
[[nodiscard]] bool DecryptBlocks(BlockCipher cipher, std::span<const std::byte> key, std::span<const std::byte> start,
                                 std::span<const std::byte> input, std::span<std::byte> output);

// Sets DES odd parity on every byte of key (FIPS 46-3: the lowest bit of each byte makes its count of one bits odd), as
// protocols that derive a DES or triple DES key from a hash write it. The ciphers above ignore the parity bits.
void SetDESOddParity(std::span<std::byte> key);

// --- RC4

// An RC4 key stream from a key of 1 to 256 bytes (longer: the first 256 count; empty: as one zero byte). Process
// carries on where the last call ended, so a message may come in pieces; encrypting and decrypting are the same
// operation. Copies and moves (it holds no pointers).
class RC4Stream {
public:
    explicit RC4Stream(std::span<const std::byte> key);

    // XORs input with the next bytes of the key stream into output, which is at least as long and may be the same
    // buffer.
    void Process(std::span<const std::byte> input, std::span<std::byte> output);

private:
    std::array<uint8_t, 256> permutation;
    uint8_t first = 0;
    uint8_t second = 0;
};

// --- AES-256-GCM

inline constexpr size_t AES_256_KEY_BYTES = 32;
inline constexpr size_t GCM_NONCE_BYTES = 12;
inline constexpr size_t GCM_TAG_BYTES = 16;

// Encrypts message under key and nonce into output, the ciphertext followed by the 16-byte tag, which also covers
// additionalData (not encrypted, not part of output; may be empty). A nonce is used once under a key: with a random
// key for each message any nonce does. False, with output untouched, when output is not exactly message.size() +
// GCM_TAG_BYTES long.
[[nodiscard]] bool SealAESGCM(std::span<const std::byte, AES_256_KEY_BYTES> key, std::span<const std::byte, GCM_NONCE_BYTES> nonce,
                              std::span<const std::byte> additionalData, std::span<const std::byte> message, std::span<std::byte> output);

// Opens what SealAESGCM made with the same key, nonce and additional data into output, which is exactly sealed.size()
// - GCM_TAG_BYTES long. False, with output zeroed, when a size is wrong or the tag does not match: the message was
// changed, or the key is another.
[[nodiscard]] bool OpenAESGCM(std::span<const std::byte, AES_256_KEY_BYTES> key, std::span<const std::byte, GCM_NONCE_BYTES> nonce,
                              std::span<const std::byte> additionalData, std::span<const std::byte> sealed, std::span<std::byte> output);

}  // namespace xodk::crypto::cipher
