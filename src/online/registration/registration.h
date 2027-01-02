// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The requests of an online service's sealed registration interface, for a service that gives a machine account only
// to consoles whose keys it holds: a request for a registration (an e-mail address), a request for a recovery key (a
// gamertag), and the console's registration (its serial number, hard-disk key, online key and Ethernet address, with
// the registration key or the gamertag and recovery key that entitle it). Each is one HTTP request (RFC 9110, RFC
// 9112) whose JSON body carries a small JSON text sealed for the service alone: the text is encrypted with
// AES-256-GCM (NIST SP 800-38D) under a key made for this one request, and that key is encrypted with RSA-OAEP (RFC
// 8017, SHA-256 for the hash and the mask, no label) under the service's public key:
//
//     {"v":1,"key":"<base64 of the encrypted AES key>","iv":"<base64 of the 12-byte nonce>",
//      "data":"<base64 of the ciphertext and its 16-byte tag>"}
//
// Everything here works on buffers and takes the random bytes as parameters, so it builds and is tested on the PC
// (tests/live_host). The console's keys leave these functions only sealed; callers wipe what they handed in.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <xodk/crypto/cipher.hpp>
#include "online/keys/keys.h"

namespace xodk::online::registration {

// --- What a console tells the service

// What a console's EEPROM holds, decrypted, of the values a service derives the console's sign-in key from.
struct ConsoleFacts {
    std::array<char, keys::SERIAL_NUMBER_CHARACTERS> serialNumber{};  // twelve digits
    keys::ConsoleKey hardDiskKey{};
    std::array<std::byte, keys::KEY_BYTES> onlineKey{};               // as the EEPROM holds it: still wrapped
    std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> ethernetAddress{};
};

// What entitles a console to be registered; each text may be empty and is then left out.
struct ConsoleProof {
    std::string_view registrationKey;
    std::string_view gamertag;
    std::string_view recoveryKey;
};

// The most bytes of a text a plaintext carries, and the longest plaintext: every text at its longest with every byte
// escaped.
inline constexpr size_t MAXIMUM_TEXT_BYTES = 128;
inline constexpr size_t MAXIMUM_PLAINTEXT_BYTES = 1024;

// Writes the JSON text of a console's registration, the keys in lower-case hexadecimal and the address as six bytes
// with colons, then the proof's texts that are not empty:
// {"serial_number":"...","hdd_key":"...","online_key":"...","mac_address":"aa:bb:cc:dd:ee:ff","registration_key":"...",
// "gamertag":"...","recovery_key":"..."}. Texts are written as JSON strings (RFC 8259 section 7): a quote, a
// backslash and a control character are escaped. False for a text of more than MAXIMUM_TEXT_BYTES or an output that
// is too small.
[[nodiscard]] bool BuildConsolePlaintext(const ConsoleFacts &facts, const ConsoleProof &proof, std::span<char> output, size_t *size);

// Writes the JSON text of a request for a registration: {"email":"..."}.
[[nodiscard]] bool BuildEmailPlaintext(std::string_view email, std::span<char> output, size_t *size);

// Writes the JSON text of a request for a recovery key: {"gamertag":"..."}.
[[nodiscard]] bool BuildGamertagPlaintext(std::string_view gamertag, std::span<char> output, size_t *size);

// --- The sealed body

// The service's key is RSA with a modulus of this many bytes.
inline constexpr size_t SERVICE_KEY_BYTES = 256;

// The longest body, for the longest plaintext.
inline constexpr size_t MAXIMUM_BODY_BYTES = 2048;

enum class SealResult : uint8_t {
    SUCCESS,
    INVALID_KEY,       // the public key is not an RSA key of 2048 bits in DER or PEM
    BUFFER_TOO_SMALL,
    FAILED,            // the random source or a cipher failed
};

[[nodiscard]] const char *DescribeSealResult(SealResult result);

// True when publicKey is a key the body can be sealed for.
[[nodiscard]] bool IsServiceKey(std::span<const std::byte> publicKey);

// Writes the body: plaintext encrypted under messageKey and nonce, both random and made for this body alone, and
// messageKey encrypted under the service's public key (DER, or PEM with or without its terminating zero).
[[nodiscard]] SealResult SealBody(std::span<const std::byte> publicKey, std::span<const std::byte> plaintext,
                                  std::span<const std::byte, crypto::cipher::AES_256_KEY_BYTES> messageKey,
                                  std::span<const std::byte, crypto::cipher::GCM_NONCE_BYTES> nonce, std::span<char> body, size_t *size);

// --- The request and the reply

inline constexpr size_t MAXIMUM_HOST_BYTES = 255;
inline constexpr size_t MAXIMUM_PATH_BYTES = 255;
inline constexpr size_t MAXIMUM_HEAD_BYTES = 768;

// True for a host (a name or an IPv4 address) and a path that a request can name: neither empty nor longer than its
// limit, without a blank or a control character, the path starting with a slash.
[[nodiscard]] bool IsRequestTarget(std::string_view host, std::string_view path);

// The request line and headers of the POST: HTTP/1.1, the host (with its port when that is not 80), a JSON body of
// bodyBytes, and the connection closed after the reply.
[[nodiscard]] bool BuildRequestHead(std::string_view host, uint16_t port, std::string_view path, size_t bodyBytes, std::span<char> output,
                                    size_t *size);

// The status of a reply from its first line ("HTTP/1.1 200 OK"); none while the line has not ended or when it is no
// status line.
[[nodiscard]] std::optional<uint32_t> ParseStatus(std::span<const std::byte> reply);

}  // namespace xodk::online::registration
