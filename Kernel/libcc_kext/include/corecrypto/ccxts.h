/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-XTS (IEEE 1619-2007): the XEX tweaked codebook with ciphertext stealing
 * that protects fixed-size data units on block storage. A data unit is
 * encrypted under a 256-bit or 512-bit key made of two AES keys: the first
 * encrypts the data, the second turns the data unit number into a tweak that
 * is multiplied by x in GF(2^128) for each successive block.
 *
 * The call shape follows the other corecrypto modes: `ccaes_xts_encrypt_mode()`
 * returns a `const struct ccmode_xts *`, and the `ccxts_*` macros drive it.
 * The raw key is a double key: `key_len` bytes of data key followed by the same
 * number of tweak key bytes. `key_len` itself may be 16, 24 or 32.
 *
 * IEEE 1619 requires a data unit of at least one 16-byte block. A length below
 * that is outside the standard, and `crypt` leaves the output untouched.
 */

#ifndef _CORECRYPTO_CCXTS_H_
#define _CORECRYPTO_CCXTS_H_

#include <corecrypto/ccaes.h>

struct ccxts_ctx {
    struct ccaes_key data_key;
    struct ccaes_key tweak_key;
};

struct ccmode_xts {
    size_t size; /* sizeof(struct ccxts_ctx) */
    size_t block_size;
    size_t key_size; /* data key length; the raw key is twice this */
    size_t custom;
    int (*init)(const struct ccmode_xts *mode, void *ctx, size_t key_len, const void *key1,
                const void *key2);
    int (*set_tweak)(const void *ctx, void *tweak, const void *raw);
    void (*xts)(const void *ctx, const void *tweak, size_t nblocks, const void *in, void *out);
};

const struct ccmode_xts *ccaes_xts_encrypt_mode(void);
const struct ccmode_xts *ccaes_xts_decrypt_mode(void);

#define ccxts_ctx_size(mode) ((mode)->size)
#define ccxts_tweak_size(mode) ((mode)->block_size)

/* The context is fixed-size, so the declaration takes no run-time argument. */
#define ccxts_ctx_decl(_size_, _name_) unsigned char _name_[sizeof(struct ccxts_ctx)] CC_ALIGNED(8)
#define ccxts_tweak_decl(_size_, _name_) unsigned char _name_[CCAES_BLOCK_SIZE] CC_ALIGNED(8)

#define ccxts_init(mode, ctx, key_len, key1, key2)                                                 \
    ((mode)->init((mode), (ctx), (key_len), (key1), (key2)))
#define ccxts_set_tweak(mode, tweak, raw) ((mode)->set_tweak((mode), (tweak), (raw)))
#define ccxts_update(mode, ctx, tweak, nbytes, in, out)                                            \
    ((mode)->xts((ctx), (tweak), (nbytes), (in), (out)))

#endif /* _CORECRYPTO_CCXTS_H_ */
