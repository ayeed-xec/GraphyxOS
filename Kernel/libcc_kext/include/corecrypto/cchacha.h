/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ChaCha20 (RFC 8439) as a stream cipher: a 256-bit key, a 96-bit nonce and a
 * 32-bit block counter. The block function is exposed on its own because the
 * AEAD construction in ccchacha20poly1305.h uses counter 0 to derive its
 * one-time Poly1305 key and encrypts from counter 1.
 *
 * The state is the 16 words of RFC 8439 section 2.3 held in host order:
 * four constants, eight key words, the counter and three nonce words.
 * `ccchacha20_crypt` XORs the keystream with the input in place-safe fashion
 * and carries a partial block across calls.
 *
 * The counter must not wrap: a crypt call that would need block 2^32 is
 * refused with -1 (RFC 8439 section 2.8). A fresh context uses counter 0.
 */

#ifndef _CORECRYPTO_CCHACHA_H_
#define _CORECRYPTO_CCHACHA_H_

#include <corecrypto/cc.h>

#define CCCHACHA20_KEY_SIZE 32
#define CCCHACHA20_NONCE_SIZE 12
#define CCCHACHA20_BLOCK_SIZE 64
#define CCCHACHA20_STATE_WORDS 16

#define CCCHACHA20_KEY_SET 0x1u

struct ccchacha20_ctx {
    uint32_t state[CCCHACHA20_STATE_WORDS];
    unsigned char keystream[CCCHACHA20_BLOCK_SIZE];
    uint64_t blocks; /* blocks generated since the counter was last set */
    size_t used;     /* keystream bytes already consumed */
    unsigned flags;
};

/* The raw block function over the 16-word state: out is 64 bytes. */
void ccchacha20_block(const uint32_t state[CCCHACHA20_STATE_WORDS], void *out);

/* Fills `state` from a 32-byte key, a counter and a 96-bit nonce. */
void ccchacha20_setup_state(uint32_t state[CCCHACHA20_STATE_WORDS], const void *key,
                            uint32_t counter, const void *nonce);

/* Key setup; the nonce defaults to zero and the counter to 0. */
int ccchacha20_init(struct ccchacha20_ctx *ctx, size_t key_len, const void *key);
/* Sets the 96-bit nonce and keeps the counter; returns -1 for a null nonce. */
int ccchacha20_set_nonce(struct ccchacha20_ctx *ctx, const void *nonce);
/* Sets the 32-bit block counter; a wrapped counter is refused at crypt time. */
int ccchacha20_set_counter(struct ccchacha20_ctx *ctx, uint32_t counter);

/*
 * XOR `nbytes` of `in` with the keystream into `out`; `in` and `out` may be
 * the same buffer. Returns -1 if the key is unset or the counter would wrap.
 */
int ccchacha20_crypt(struct ccchacha20_ctx *ctx, size_t nbytes, const void *in, void *out);

/*
 * All of it in one call, for a 32-byte key and a 12-byte nonce, from block
 * `counter` on. Returns 0, or -1 with `out` untouched for a missing buffer or a
 * message that needs more blocks than the counter has left.
 */
int ccchacha20(const void *key, const void *nonce, uint32_t counter, size_t nbytes, const void *in,
               void *out);

#endif /* _CORECRYPTO_CCHACHA_H_ */
