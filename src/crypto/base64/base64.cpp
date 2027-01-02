// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Base64 of <xodk/crypto/base64.hpp> on Mbed TLS's (third_party/mbedtls/library/base64.c).

#include <xodk/crypto/base64.hpp>

#include <mbedtls/base64.h>

namespace xodk::crypto::base64 {

bool Encode(std::span<const std::byte> data, std::span<char> output)
{
    size_t length = GetEncodedLength(data.size());
    if (output.size() < length)
        return false;
    if (length == 0)
        return true;
    // Mbed TLS ends its text with a zero, which the caller's buffer need not have room for: the last group is encoded
    // apart.
    size_t whole = data.size() > 3 ? (data.size() - 1) / 3 * 3 : 0;
    size_t written = 0;
    auto *out = reinterpret_cast<unsigned char *>(output.data());
    const auto *in = reinterpret_cast<const unsigned char *>(data.data());
    unsigned char last[5];
    if (whole > 0 && mbedtls_base64_encode(out, whole / 3 * 4 + 1, &written, in, whole) != 0)
        return false;
    if (mbedtls_base64_encode(last, sizeof(last), &written, in + whole, data.size() - whole) != 0)
        return false;
    for (size_t index = 0; index < 4; index++)
        output[whole / 3 * 4 + index] = static_cast<char>(last[index]);
    return true;
}

bool Decode(std::string_view text, std::span<std::byte> output, size_t *size)
{
    *size = 0;
    if (text.size() % 4 != 0)
        return false;
    for (char character : text) {
        if (character == '\r' || character == '\n' || character == ' ')
            return false;
    }
    if (text.empty())
        return true;
    size_t written = 0;
    if (mbedtls_base64_decode(reinterpret_cast<unsigned char *>(output.data()), output.size(), &written,
                              reinterpret_cast<const unsigned char *>(text.data()), text.size()) != 0)
        return false;
    *size = written;
    return true;
}

}  // namespace xodk::crypto::base64
