// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The C API of <xodk/crypto/cipher.hpp>: DES and triple DES over whole blocks in ECB or CBC mode, and RC4, for the
// protocols and formats that name them. Each function calls its C++ twin.

#pragma once

#include <stddef.h>
#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

// --- DES and triple DES

typedef enum xodk_cipher_block_cipher {
    XODK_CIPHER_DES,         // a key of 8 bytes
    XODK_CIPHER_TRIPLE_DES,  // a key of 24 bytes: three DES keys, encrypt-decrypt-encrypt
} xodk_cipher_block_cipher;

#define XODK_CIPHER_DES_BLOCK_BYTES 8

// start NULL: ECB mode; else 8 bytes, the CBC initialization vector. size is a whole number of 8-byte blocks; output
// holds as many bytes and may be input. False, with output untouched, when a size is wrong.
bool xodk_cipher_encrypt_blocks(xodk_cipher_block_cipher cipher, const void *key, size_t key_size, const void *start, const void *input,
                                size_t size, void *output);
bool xodk_cipher_decrypt_blocks(xodk_cipher_block_cipher cipher, const void *key, size_t key_size, const void *start, const void *input,
                                size_t size, void *output);

// Sets DES odd parity on each of the size bytes of key: the lowest bit makes the byte's count of one bits odd.
void xodk_cipher_set_des_odd_parity(void *key, size_t size);

// --- RC4

// An RC4 key stream from a key of 1 to 256 bytes; null when there is no memory. Free it with xodk_cipher_rc4_destroy.
typedef struct xodk_cipher_rc4 xodk_cipher_rc4;

xodk_cipher_rc4 *xodk_cipher_rc4_create(const void *key, size_t key_size);
void xodk_cipher_rc4_destroy(xodk_cipher_rc4 *stream);
// XORs input with the next size bytes of the key stream into output, which may be input.
void xodk_cipher_rc4_process(xodk_cipher_rc4 *stream, const void *input, size_t size, void *output);

// --- AES-256-GCM

#define XODK_CIPHER_AES_256_KEY_BYTES 32
#define XODK_CIPHER_GCM_NONCE_BYTES 12
#define XODK_CIPHER_GCM_TAG_BYTES 16

// Encrypts the size bytes of message under a key of 32 bytes and a nonce of 12 into output, which holds size + 16
// bytes: the ciphertext, then the tag, which also covers additional_data (may be NULL with a size of 0).
bool xodk_cipher_seal_aes_gcm(const void *key, const void *nonce, const void *additional_data, size_t additional_size, const void *message,
                              size_t size, void *output);
// Opens the sealed_size bytes xodk_cipher_seal_aes_gcm made into output, which holds sealed_size - 16 bytes. False,
// with output zeroed, when the tag does not match.
bool xodk_cipher_open_aes_gcm(const void *key, const void *nonce, const void *additional_data, size_t additional_size, const void *sealed,
                              size_t sealed_size, void *output);

#ifdef __cplusplus
}
#endif
