/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CTR_DRBG with AES, NIST SP 800-90A Rev 1 section 10.2.1, using the block
 * cipher derivation function of section 10.3.2. AES-128 and AES-256 are the
 * two key sizes; AES-192 is not provided because nothing in the kernel asks
 * for it.
 *
 * The interface mirrors <corecrypto/ccdrbg.h>: the caller owns the state
 * struct, instantiation and reseeding are handed entropy that the caller has
 * already gathered, and every call that can fail returns 0 or -1.
 *
 * Prediction resistance is optional and off by default. When an entropy
 * source is installed with ccctrdrbg_set_entropy_source(), every generate
 * first reseeds from it (SP 800-90A section 10.2.1.5.1), so a compromise of
 * the state does not expose later output. The source fills `len` bytes and
 * returns 0, or returns non-zero to fail the generate call.
 */

#ifndef _CORECRYPTO_CCCTRDRBG_H_
#define _CORECRYPTO_CCCTRDRBG_H_

#include <corecrypto/cc.h>

#include <stddef.h>
#include <stdint.h>

#define CCCTRDRBG_AES128_KEY_SIZE 16
#define CCCTRDRBG_AES256_KEY_SIZE 32
#define CCCTRDRBG_MAX_KEY_SIZE 32
#define CCCTRDRBG_BLOCK_SIZE 16
#define CCCTRDRBG_MAX_SEED_SIZE (CCCTRDRBG_MAX_KEY_SIZE + CCCTRDRBG_BLOCK_SIZE)

/* 2^19 bits, the per-request limit for both key sizes. */
#define CCCTRDRBG_MAX_REQUEST_BYTES ((size_t)65536)
#define CCCTRDRBG_MAX_RESEED_INTERVAL ((uint64_t)1 << 48)

/*
 * The factory output. `key_size` is CCCTRDRBG_AES128_KEY_SIZE or
 * CCCTRDRBG_AES256_KEY_SIZE; `size` is the number of bytes the caller must
 * provide for a struct ccctrdrbg_state.
 */
struct ccctrdrbg_info {
    size_t size;
    size_t key_size;
    size_t max_request_bytes;
    int (*get_entropy)(void *ctx, size_t len, void *out);
    void *entropy_ctx;
};

struct ccctrdrbg_state {
    unsigned char key[CCCTRDRBG_MAX_KEY_SIZE];
    unsigned char v[CCCTRDRBG_BLOCK_SIZE];
    uint64_t reseed_counter;
    uint64_t magic;
    size_t key_size;
    int prediction_resistance;
    int (*get_entropy)(void *ctx, size_t len, void *out);
    void *entropy_ctx;
};

/* Sizes `info` for `key_size`; a key size other than 16 or 32 makes init fail. */
void ccctrdrbg_init_info(struct ccctrdrbg_info *info, size_t key_size);

/*
 * Installs a prediction-resistance entropy source in `info`. `get_entropy`
 * must fill `len` bytes and return 0 on success. A NULL callback disables
 * prediction resistance again.
 */
void ccctrdrbg_set_entropy_source(struct ccctrdrbg_info *info,
                                  int (*get_entropy)(void *ctx, size_t len, void *out), void *ctx);

/*
 * CTR_DRBG_Instantiate_algorithm. `entropy_len` must be at least the key size
 * (128 or 256 bits); `nonce` and `personalization` may be NULL when their
 * lengths are zero. Returns 0, or -1 for a bad parameter or short entropy.
 */
int ccctrdrbg_init(const struct ccctrdrbg_info *info, struct ccctrdrbg_state *state,
                   size_t entropy_len, const void *entropy, size_t nonce_len, const void *nonce,
                   size_t ps_len, const void *personalization);

/*
 * CTR_DRBG_Reseed_algorithm. Folds entropy || additional input into the state
 * and resets the reseed counter. Returns 0, or -1 when the state was not
 * instantiated or a parameter is bad.
 */
int ccctrdrbg_reseed(const struct ccctrdrbg_info *info, struct ccctrdrbg_state *state,
                     size_t entropy_len, const void *entropy, size_t additional_len,
                     const void *additional);

/*
 * CTR_DRBG_Generate_algorithm. `additional_len == 0` means no additional
 * input. Requests above `max_request_bytes` are refused. Returns 0, or -1.
 */
int ccctrdrbg_generate(const struct ccctrdrbg_info *info, struct ccctrdrbg_state *state,
                       size_t out_len, void *out, size_t additional_len, const void *additional);

/* Zeroises the state; a later reseed or generate is refused. */
void ccctrdrbg_uninstantiate(struct ccctrdrbg_state *state);

#endif /* _CORECRYPTO_CCCTRDRBG_H_ */
