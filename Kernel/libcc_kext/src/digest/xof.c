/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The absorb/squeeze state machine over the byte-level Keccak sponge in
 * keccak.c. The sponge there pads on demand (cckeccak_pad), so the first
 * squeeze flips the phase, pads, and starts draining.
 */

#include <corecrypto/ccxof.h>
#include <stddef.h>

const struct ccxof_info *ccxof_shake128_info(void)
{
    static const struct ccxof_info info = {.rate = 168}; /* (1600 - 2*128) / 8 */

    return &info;
}

const struct ccxof_info *ccxof_shake256_info(void)
{
    static const struct ccxof_info info = {.rate = 136}; /* (1600 - 2*256) / 8 */

    return &info;
}

void ccxof_init(const struct ccxof_info *xi, struct ccxof_ctx *ctx)
{
    cckeccak_init(&ctx->sponge, xi->rate, CCSHA3_DOMAIN_SHAKE);
    ctx->squeezing = 0;
}

void ccxof_absorb(const struct ccxof_info *xi, struct ccxof_ctx *ctx, size_t in_nbytes,
                  const void *in)
{
    (void)xi;

    if (ctx->squeezing) {
        return; /* the phase is over; refuse instead of corrupting the stream */
    }
    cckeccak_absorb(&ctx->sponge, in_nbytes, in);
}

int ccxof_squeezing(const struct ccxof_info *xi, const struct ccxof_ctx *ctx)
{
    (void)xi;

    return ctx->squeezing;
}

void ccxof_squeeze(const struct ccxof_info *xi, struct ccxof_ctx *ctx, size_t out_nbytes, void *out)
{
    (void)xi;

    if (!ctx->squeezing) {
        cckeccak_pad(&ctx->sponge);
        ctx->squeezing = 1;
    }
    cckeccak_squeeze(&ctx->sponge, out_nbytes, out);
}

void ccxof(const struct ccxof_info *xi, size_t out_nbytes, void *out, size_t in_nbytes,
           const void *in)
{
    struct ccxof_ctx ctx;

    ccxof_init(xi, &ctx);
    ccxof_absorb(xi, &ctx, in_nbytes, in);
    ccxof_squeeze(xi, &ctx, out_nbytes, out);
    cc_clear(sizeof(ctx), &ctx);
}
