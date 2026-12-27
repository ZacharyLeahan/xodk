// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Base64 (RFC 4648 section 4): binary data as text of the 64 characters A-Z, a-z, 0-9, + and /, padded with = to a
// multiple of four, as JSON bodies, PEM files and HTTP headers carry it. Mbed TLS's inside, which takes the same time
// whatever the bytes are, so keys may go through it. The C API is <xodk/crypto/base64.h>.
//
//     std::array<char, base64::GetEncodedLength(32)> text;
//     if (!base64::Encode(key, text))
//         return;
//
// Built for the PC as well, for the host tests.

#pragma once

#include <cstddef>
#include <span>
#include <string_view>

namespace xodk::crypto::base64 {

// How many characters the text of this many bytes has, its padding included.
[[nodiscard]] constexpr size_t GetEncodedLength(size_t bytes)
{
    return (bytes + 2) / 3 * 4;
}

// Writes the text of data into output, without a terminating zero. False, with output untouched, when output is
// shorter than GetEncodedLength(data.size()).
[[nodiscard]] bool Encode(std::span<const std::byte> data, std::span<char> output);

// Reads padded text back into output; *size is how many bytes it gave. False for text that is not Base64 (a character
// outside the 64, a length that is no multiple of four, padding in the wrong place) or an output that is too small.
[[nodiscard]] bool Decode(std::string_view text, std::span<std::byte> output, size_t *size);

}  // namespace xodk::crypto::base64
