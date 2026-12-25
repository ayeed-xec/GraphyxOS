/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The interposers the routing check links between the seams and the arm64
 * backends.
 *
 * run.sh compiles src/arch/arm64 with a -D rename per entry point, so the
 * definition there becomes cc_route_real_* and the name the seam calls is left
 * unbound. This file binds it: raise the primitive's bit, then hand the call to
 * the real definition. Nothing in the library is compiled differently for the
 * seam, so what the tally reports is exactly what the dispatch chose.
 */

#include <corecrypto/ccaes.h>
#include <corecrypto/ccchacha20poly1305.h>
#include <corecrypto/ccdigest.h>
#include <stddef.h>
#include <stdint.h>

#include "route.h"

extern void cc_route_real_sha1(ccdigest_state_t state, size_t nblocks, const void *data);
extern void cc_route_real_sha256(ccdigest_state_t state, size_t nblocks, const void *data);
extern void cc_route_real_sha512(ccdigest_state_t state, size_t nblocks, const void *data);
extern void cc_route_real_keccak(uint64_t state[25]);
extern void cc_route_real_ghash(const uint64_t h[2], uint64_t y[2], size_t nblocks,
                                const unsigned char *data);
extern int cc_route_real_chacha(struct ccchacha20_ctx *ctx, size_t nbytes, const void *in,
                                void *out);
extern void cc_route_real_chacha_blocks4(const uint32_t state[CCCHACHA20_STATE_WORDS], void *out);
extern void cc_route_real_poly1305(struct ccpoly1305_ctx *ctx, size_t nbytes, const void *data);
extern const struct ccaes_impl *cc_route_real_aes(void);

static unsigned tally;

void route_reset(void)
{
    tally = 0;
}

unsigned route_taken(void)
{
    return tally;
}

void ccsha1_compress_ce(ccdigest_state_t state, size_t nblocks, const void *data)
{
    tally |= ROUTE_SHA1;
    cc_route_real_sha1(state, nblocks, data);
}

void ccsha256_compress_ce(ccdigest_state_t state, size_t nblocks, const void *data)
{
    tally |= ROUTE_SHA256;
    cc_route_real_sha256(state, nblocks, data);
}

void ccsha512_compress_ce(ccdigest_state_t state, size_t nblocks, const void *data)
{
    tally |= ROUTE_SHA512;
    cc_route_real_sha512(state, nblocks, data);
}

void cckeccak_f1600_armv82(uint64_t state[25])
{
    tally |= ROUTE_KECCAK;
    cc_route_real_keccak(state);
}

void ccghash_pmull_blocks(const uint64_t h[2], uint64_t y[2], size_t nblocks,
                          const unsigned char *data)
{
    tally |= ROUTE_GHASH;
    cc_route_real_ghash(h, y, nblocks, data);
}

int ccchacha20_crypt_neon(struct ccchacha20_ctx *ctx, size_t nbytes, const void *in, void *out)
{
    tally |= ROUTE_CHACHA;
    return cc_route_real_chacha(ctx, nbytes, in, out);
}

void ccchacha20_blocks4_neon(const uint32_t state[CCCHACHA20_STATE_WORDS], void *out)
{
    tally |= ROUTE_CHACHA;
    cc_route_real_chacha_blocks4(state, out);
}

void ccpoly1305_update_neon(struct ccpoly1305_ctx *ctx, size_t nbytes, const void *data)
{
    tally |= ROUTE_POLY1305;
    cc_route_real_poly1305(ctx, nbytes, data);
}

const struct ccaes_impl *ccaes_armv8_impl(void)
{
    tally |= ROUTE_AES;
    return cc_route_real_aes();
}
