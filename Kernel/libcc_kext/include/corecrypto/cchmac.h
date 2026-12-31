/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * HMAC (RFC 2104) over a `struct ccdigest_info`, in the contract's shape: one
 * digest context (the inner hash) followed at `cc_pad_align(ccdigest_di_size)`
 * by the outer hash's *state*, already holding the one block of the outer pad.
 * Keeping the state rather than a second full context is what the contract
 * does, and a kernel unit sizes its `cchmac_di_decl` block with those macros,
 * so this file must lay the bytes out the same way.
 *
 * `cchmac_ctx_decl` is as large as its two sizes ask for: CommonCrypto keeps one
 * in the CCHmacContext of its callers. `cchmac_di_decl` is no VLA, unlike the
 * contract's: it has room for the widest digest.
 */

#ifndef _CORECRYPTO_CCHMAC_H_
#define _CORECRYPTO_CCHMAC_H_

#include <corecrypto/ccdigest.h>

struct cchmac_ctx {
    uint8_t b[1];
} CC_ALIGNED(8);

typedef struct cchmac_ctx *cchmac_ctx_t;

#define cchmac_ctx_size(_state_size_, _block_size_)                                                \
    (cc_pad_align(ccdigest_ctx_size((_state_size_), (_block_size_))) + (_state_size_))
#define cchmac_di_size(_di_) cchmac_ctx_size((_di_)->state_size, (_di_)->block_size)

/* Ours, not the contract's: the widest context the two macros above can ask
 * for, so that declaration is a fixed array rather than a VLA. */
#define CCK_MAX_HMAC_CTX (cc_pad_align(CCK_MAX_CTX) + CCK_MAX_STATE)

#define cchmac_ctx_decl(_state_size_, _block_size_, _name_)                                        \
    cc_ctx_decl_vla(struct cchmac_ctx, cchmac_ctx_size((_state_size_), (_block_size_)), _name_)
#define cchmac_ctx_clear(_state_size_, _block_size_, _name_)                                       \
    cc_clear(cchmac_ctx_size((_state_size_), (_block_size_)), _name_)
#define cchmac_di_decl(_di_, _name_) cc_ctx_decl(struct cchmac_ctx, CCK_MAX_HMAC_CTX, _name_)
#define cchmac_di_clear(_di_, _name_)                                                              \
    cchmac_ctx_clear((_di_)->state_size, (_di_)->block_size, _name_)

/* The inner hash's context is the first `ccdigest_di_size` bytes. */
#define cchmac_digest_ctx(_di_, _ctx_) ((ccdigest_ctx_t)(_ctx_))
#define cchmac_istate(_di_, _ctx_) ccdigest_state(_di_, ((ccdigest_ctx_t)(_ctx_)))
#define cchmac_data(_di_, _ctx_) ccdigest_data(_di_, ((ccdigest_ctx_t)(_ctx_)))
#define cchmac_num(_di_, _ctx_) ccdigest_num(_di_, ((ccdigest_ctx_t)(_ctx_)))
#define cchmac_nbits(_di_, _ctx_) ccdigest_nbits(_di_, ((ccdigest_ctx_t)(_ctx_)))

/* The outer hash's chaining value follows it, block-aligned. */
#define cchmac_ostate(_di_, _ctx_)                                                                 \
    ((ccdigest_state_t)(((cchmac_ctx_t)(_ctx_))->b + cc_pad_align(ccdigest_di_size(_di_))))

void cchmac_init(const struct ccdigest_info *di, cchmac_ctx_t ctx, size_t key_len, const void *key);
void cchmac_update(const struct ccdigest_info *di, cchmac_ctx_t ctx, size_t data_len,
                   const void *data);
/* Writes the final MAC; `mac` receives di->output_size bytes. */
void cchmac_final(const struct ccdigest_info *di, cchmac_ctx_t ctx, unsigned char *mac);
void cchmac(const struct ccdigest_info *di, size_t key_len, const void *key, size_t data_len,
            const void *data, unsigned char *mac);

#endif /* _CORECRYPTO_CCHMAC_H_ */
