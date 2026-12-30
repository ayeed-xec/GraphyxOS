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
 * Both keys are `key_len` bytes: 16, 24 or 32.
 *
 * `xts` works on whole blocks, `nblocks` of them, and moves the tweak on, so a
 * data unit may be processed in several calls. A data unit that ends in a
 * partial block goes through `ccpad_xts_encrypt()` and `ccpad_xts_decrypt()`
 * in <corecrypto/ccpad.h>.
 *
 * Equal keys make `init` return CCERR_PARAMETER, as FIPS 140 implementation
 * guidance C.I requires, after both schedules are in place. CommonCrypto's
 * ccInitCryptor() (`CommonCryptor.c`) names that error as one it ignores "so as
 * not to break clients", so data written with such a key has to stay readable; a
 * caller that checks the result refuses it.
 */

#ifndef _CORECRYPTO_CCXTS_H_
#define _CORECRYPTO_CCXTS_H_

#include <corecrypto/ccaes.h>

struct ccxts_ctx {
    struct ccaes_key data_key;
    struct ccaes_key tweak_key;
};
typedef struct ccxts_ctx ccxts_ctx;

const struct ccmode_xts *ccaes_xts_encrypt_mode(void);
const struct ccmode_xts *ccaes_xts_decrypt_mode(void);

#define ccxts_context_size(mode) ((mode)->size)
#define ccxts_block_size(mode) ((mode)->block_size)
#define ccxts_tweak_size(mode) ((mode)->tweak_size)

/* The context is fixed-size, so the declaration takes no run-time argument.
 * The bridge asks for a tweak with the size of a context: the tweak is one
 * block whatever number is given. */
#define ccxts_ctx_decl(_size_, _name_) unsigned char _name_[sizeof(struct ccxts_ctx)] CC_ALIGNED(8)
#define ccxts_tweak_decl(_size_, _name_) unsigned char _name_[CCAES_BLOCK_SIZE] CC_ALIGNED(8)

#define ccxts_init(mode, ctx, key_len, data_key, tweak_key)                                        \
    ((mode)->init((mode), (ctx), (key_len), (data_key), (tweak_key)))
#define ccxts_set_tweak(mode, ctx, tweak, iv) ((mode)->set_tweak((ctx), (tweak), (iv)))
#define ccxts_update(mode, ctx, tweak, nblocks, in, out)                                           \
    ((mode)->xts((ctx), (tweak), (nblocks), (in), (out)))

#endif /* _CORECRYPTO_CCXTS_H_ */
