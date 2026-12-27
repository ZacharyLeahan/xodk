// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/crypto/base64.hpp>: Base64 (RFC 4648 section 4), binary data as padded text of 64 characters.
// Each function calls its C++ twin.

#pragma once

#include <stddef.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

// How many characters the text of this many bytes has, its padding included.
size_t xodk_base64_get_encoded_length(size_t bytes);

// Writes the text of the size bytes of data into output, which holds capacity characters, without a terminating
// zero. False when capacity is less than xodk_base64_get_encoded_length(size).
bool xodk_base64_encode(const void *data, size_t size, char *output, size_t capacity);

// Reads the length characters of text back into output, which holds capacity bytes; *size is how many it gave. False
// for text that is not Base64 or an output that is too small.
bool xodk_base64_decode(const char *text, size_t length, void *output, size_t capacity, size_t *size);

#ifdef __cplusplus
}
#endif
