/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ECDSA nonces from RFC 6979. The same key and hash give the same nonce, so a
 * weak generator gives no key away; the caller's random bytes, mixed in, keep a
 * fault in one of two such signatures from doing it.
 */

#include "curve.h"

#include <corecrypto/cchmac.h>
#include <corecrypto/ccmem.h>

static void update_v(struct ecdsa_nonce *nonce)
{
    cchmac(nonce->di, nonce->di->output_size, nonce->key, nonce->di->output_size, nonce->v,
           nonce->v);
}

void ecdsa_nonce_init(struct ecdsa_nonce *nonce, const struct ccdigest_info *di, size_t len,
                      const uint8_t *k, const uint8_t *e, const uint8_t *hedge)
{
    const size_t hash = di->output_size;
    uint8_t block[64 + 1 + 2 * CURVE_MAX_BYTES + CURVE_HEDGE_BYTES];
    size_t used = hash + 1 + 2 * len;

    nonce->di = di;
    nonce->again = 0;
    memset(nonce->v, 1, sizeof(nonce->v));
    memset(nonce->key, 0, sizeof(nonce->key));
    memcpy(block + hash + 1, k, len);
    memcpy(block + hash + 1 + len, e, len);
    if (hedge != NULL) {
        memcpy(block + used, hedge, CURVE_HEDGE_BYTES);
        used += CURVE_HEDGE_BYTES;
    }
    for (uint8_t round = 0; round < 2; round++) {
        memcpy(block, nonce->v, hash);
        block[hash] = round;
        cchmac(di, hash, nonce->key, used, block, nonce->key);
        update_v(nonce);
    }
    cc_clear(sizeof(block), block);
}

void ecdsa_nonce_next(struct ecdsa_nonce *nonce, size_t bits, uint8_t *out)
{
    const size_t hash = nonce->di->output_size;
    const size_t len = CC_BITLEN_TO_BYTELEN(bits);
    const unsigned extra = (unsigned)(8 * len - bits);

    if (nonce->again) {
        uint8_t block[64 + 1];

        memcpy(block, nonce->v, hash);
        block[hash] = 0;
        cchmac(nonce->di, hash, nonce->key, hash + 1, block, nonce->key);
        update_v(nonce);
        cc_clear(sizeof(block), block);
    }
    nonce->again = 1;
    for (size_t done = 0; done < len; done += hash) {
        update_v(nonce);
        memcpy(out + done, nonce->v, len - done < hash ? len - done : hash);
    }
    if (extra != 0) {
        for (size_t i = len; i-- > 0;) {
            out[i] = (uint8_t)(out[i] >> extra | (i > 0 ? out[i - 1] << (8 - extra) : 0));
        }
    }
}
