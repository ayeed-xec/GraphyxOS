/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Luby-Rackoff: a Feistel network whose round function is AES, for blocks
 * wider than a cipher block. XNU's kext interface does not call this module;
 * it is here for parity with Apple's `cclr` and for callers that need a
 * tweakable wide-block cipher over a 256- or 512-bit block.
 *
 * The construction is the one Luby and Rackoff proved: for `nrounds` rounds
 * over a block split into a left and a right half,
 *
 *     (L, R) <- (R, L xor F(R, round))
 *
 * with F(R, round) the first half-length bytes of
 *
 *     AES-ECB(round || 0^... || R || 0^...)
 *
 * i.e. the round number in the first byte, the half in the bytes after it, and
 * zero fill. Three rounds give birthday-bound security against a chosen
 * plaintext attack, four against a chosen ciphertext one; the default of ten
 * leaves a margin. `block_nbits` must be a multiple of 16 and at least 128, so
 * both halves are whole bytes.
 */

#ifndef _CORECRYPTO_CCLR_H_
#define _CORECRYPTO_CCLR_H_

#include <corecrypto/cc.h>
#include <corecrypto/ccaes.h>

#define CCLR_DEFAULT_NROUNDS 10

/* One AES key, expanded once and reused for every round. */
struct cclr_info {
    struct ccaes_key key;
};

typedef struct cclr_info cclr_info_t;

struct cclr_ctx {
    const cclr_info_t *info;
    size_t block_nbits;
    size_t nrounds;
};

typedef struct cclr_ctx cclr_ctx_t;

/* The AES key is expanded into `info`, which the caller must keep alive for as
 * long as `ctx`. Returns 0, or -1 on a bad key size, a block width that is not
 * a whole number of 16-bit words of at least two, or a round count of zero. */
int cclr_aes_init(cclr_ctx_t *ctx, cclr_info_t *info, size_t aes_key_nbytes, const void *aes_key,
                  size_t block_nbits, size_t nrounds);

/* The block width in bytes, or 0 when `ctx` is malformed. */
size_t cclr_block_nbytes(const cclr_ctx_t *ctx);

/* Encrypt or decrypt one block. `block_nbytes` must be the block width; a
 * mismatch returns -1 and writes nothing. */
int cclr_encrypt_block(const cclr_ctx_t *ctx, size_t block_nbytes, void *ctext_block,
                       const void *ptext_block);
int cclr_decrypt_block(const cclr_ctx_t *ctx, size_t block_nbytes, void *ptext_block,
                       const void *ctext_block);

#endif /* _CORRYPTO_CCLR_H_ */
