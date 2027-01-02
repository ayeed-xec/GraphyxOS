/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
#ifndef ED25519_H
#define ED25519_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Streaming SHA-512 (FIPS 180-4). */
typedef struct {
    uint64_t h[8];
    uint64_t total_lo;
    uint64_t total_hi;
    uint8_t block[128];
    size_t used;
} sha512_ctx_t;

void sha512_init(sha512_ctx_t *ctx);
void sha512_update(sha512_ctx_t *ctx, const uint8_t *data, size_t length);
void sha512_final(sha512_ctx_t *ctx, uint8_t out[64]);

/* RFC 8032 Ed25519 verification. */
bool ed25519_verify(const uint8_t signature[64], const uint8_t *message, size_t message_length,
                    const uint8_t public_key[32]);

#ifdef ED25519_ENABLE_SIGN
/*
 * Host-only signer, compiled only when the host suite or the build-time
 * signing tool (Tools/tcsign) defines the macro; never compiled into the kext.
 */
void ed25519_sign(const uint8_t seed[32], const uint8_t *message, size_t message_length,
                  uint8_t signature[64], uint8_t public_key[32]);

/*
 * Zeroes `length` bytes so that the compiler cannot leave the stores out, for
 * the seed and whatever was made from it. ed25519_sign() and the hash under it
 * clear their own working values this way before they return.
 */
void ed25519_wipe(void *memory, size_t length);
#endif

#ifdef __cplusplus
}
#endif

#endif /* ED25519_H */
