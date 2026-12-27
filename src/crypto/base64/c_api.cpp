// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of Base64 (<xodk/crypto/base64.h>): each function is one call into its C++ twin (docs/cpp_style.md
// section 8).

#include <span>
#include <string_view>
#include <xodk/crypto/base64.h>
#include <xodk/crypto/base64.hpp>

using namespace xodk::crypto;

extern "C" size_t xodk_base64_get_encoded_length(size_t bytes)
{
    return base64::GetEncodedLength(bytes);
}

extern "C" bool xodk_base64_encode(const void *data, size_t size, char *output, size_t capacity)
{
    return base64::Encode(std::span(static_cast<const std::byte *>(data), size), std::span(output, capacity));
}

extern "C" bool xodk_base64_decode(const char *text, size_t length, void *output, size_t capacity, size_t *size)
{
    return base64::Decode(std::string_view(text, length), std::span(static_cast<std::byte *>(output), capacity), size);
}
