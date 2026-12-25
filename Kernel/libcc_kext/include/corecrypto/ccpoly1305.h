/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Poly1305 (RFC 8439 section 2.5), the one-time message authentication code
 * with a 256-bit key: the first 16 bytes are r (clamped), the last 16 are the
 * final pad s. The tag is (acc + s) mod 2^128 encoded little-endian.
 *
 * `ccpoly1305_update` accepts any split of the message and buffers a partial
 * block; `ccpoly1305_finalize` appends the RFC's 1 bit to that last partial
 * block and writes the 16-byte tag. An empty message hashes to s.
 */

#ifndef _CORECRYPTO_CCPOLY1305_H_
#define _CORECRYPTO_CCPOLY1305_H_

#include <corecrypto/cc.h>

#define CCPOLY1305_KEY_SIZE 32
#define CCPOLY1305_BLOCK_SIZE 16
#define CCPOLY1305_TAG_SIZE 16

struct ccpoly1305_ctx {
    uint32_t r[5]; /* clamped r in 26-bit limbs */
    uint32_t h[5]; /* accumulator in 26-bit limbs */
    uint32_t pad[4];
    unsigned char buf[CCPOLY1305_BLOCK_SIZE];
    size_t used;
};

/* Initialises with a 32-byte one-time key; the key is clamped per RFC 8439. */
void ccpoly1305_init(struct ccpoly1305_ctx *ctx, const void *key);
/* Absorbs `nbytes`; any split of the message is allowed. */
void ccpoly1305_update(struct ccpoly1305_ctx *ctx, size_t nbytes, const void *data);
/* Writes the 16-byte tag; the context must not be reused afterwards. */
void ccpoly1305_finalize(struct ccpoly1305_ctx *ctx, void *tag);

#endif /* _CORECRYPTO_CCPOLY1305_H_ */
