/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * HMAC (RFC 2104) in the shape the kernel builds it (RFC 4231's own examples
 * are the vectors). `cchmac_init` hashes a key longer than one block first,
 * absorbs the inner pad, and leaves the outer pad already compressed into the
 * outer state; `cchmac_update` may then be called any number of times before
 * `cchmac_final` puts the two halves together.
 *
 * The context layout is `cchmac.h`'s, which is the contract's. The scratch
 * blocks take ccdigest.h's maxima rather than a local 64/128: SHA3-256 pads to
 * its 136-byte rate, and a 128-byte scratch block would both truncate the pad
 * and overflow the stack.
 */

#include <corecrypto/cchmac.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha.h>

#define HMAC_MAX_BLOCK CCK_MAX_BLOCK
#define HMAC_MAX_STATE CCK_MAX_DIGEST_OUTPUT

void cchmac_init(const struct ccdigest_info *di, cchmac_ctx_t ctx, size_t key_len, const void *key)
{
    unsigned char k[HMAC_MAX_BLOCK];
    unsigned char hashed[HMAC_MAX_STATE];
    unsigned char pad[HMAC_MAX_BLOCK];
    ccdigest_state_t ostate = cchmac_ostate(di, ctx);

    memset(k, 0, sizeof(k));
    if (key_len > di->block_size) {
        ccdigest(di, key_len, key, hashed);
        memcpy(k, hashed, di->output_size);
        cc_clear(sizeof(hashed), hashed);
    }
    else if (key_len != 0) {
        memcpy(k, key, key_len);
    }

    for (size_t i = 0; i < di->block_size; i++) {
        pad[i] = (unsigned char)(k[i] ^ 0x36);
    }
    ccdigest_init(di, cchmac_digest_ctx(di, ctx));
    ccdigest_update(di, cchmac_digest_ctx(di, ctx), di->block_size, pad);

    for (size_t i = 0; i < di->block_size; i++) {
        pad[i] = (unsigned char)(k[i] ^ 0x5c);
    }
    memcpy(ostate, di->initial_state, di->state_size);
    di->compress(ostate, 1, pad);

    cc_clear(sizeof(pad), pad);
    cc_clear(sizeof(k), k);
}

void cchmac_update(const struct ccdigest_info *di, cchmac_ctx_t ctx, size_t data_len,
                   const void *data)
{
    ccdigest_update(di, cchmac_digest_ctx(di, ctx), data_len, data);
}

void cchmac_final(const struct ccdigest_info *di, cchmac_ctx_t ctx, unsigned char *mac)
{
    unsigned char inner[HMAC_MAX_STATE];
    ccdigest_di_decl(di, outer);

    ccdigest_final(di, cchmac_digest_ctx(di, ctx), inner);

    /* The outer hash has absorbed its pad block already: give a fresh context
     * that state, that bit count, and the inner digest as the rest. */
    ccdigest_init(di, outer);
    memcpy(ccdigest_state(di, outer), cchmac_ostate(di, ctx), di->state_size);
    ccdigest_nbits(di, outer) = (uint64_t)di->block_size * 8;
    ccdigest_update(di, outer, di->output_size, inner);
    ccdigest_final(di, outer, mac);

    ccdigest_di_clear(di, outer);
    cc_clear(sizeof(inner), inner);
    cchmac_di_clear(di, ctx);
}

void cchmac(const struct ccdigest_info *di, size_t key_len, const void *key, size_t data_len,
            const void *data, unsigned char *mac)
{
    cchmac_di_decl(di, ctx);

    cchmac_init(di, ctx, key_len, key);
    cchmac_update(di, ctx, data_len, data);
    cchmac_final(di, ctx, mac);
}
