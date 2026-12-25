/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LIBCC_KEXT_SRC_ARCH_ARM64_POLY1305_64_PRIV_H
#define LIBCC_KEXT_SRC_ARCH_ARM64_POLY1305_64_PRIV_H

#include <corecrypto/ccpoly1305.h>

#if defined(__aarch64__)

typedef unsigned __int128 cc_poly64_wide;

struct cc_poly64 {
    uint64_t h0, h1, h2;
    uint64_t r0, r1, s1;
};

static inline uint64_t cc_poly64_load(const unsigned char *p)
{
    return (uint64_t)p[0] | ((uint64_t)p[1] << 8) | ((uint64_t)p[2] << 16) |
           ((uint64_t)p[3] << 24) | ((uint64_t)p[4] << 32) | ((uint64_t)p[5] << 40) |
           ((uint64_t)p[6] << 48) | ((uint64_t)p[7] << 56);
}

static inline void cc_poly64_enter(struct cc_poly64 *p, const struct ccpoly1305_ctx *ctx)
{
    cc_poly64_wide t;

    t = (cc_poly64_wide)ctx->h[0] + ((cc_poly64_wide)ctx->h[1] << 26) +
        ((cc_poly64_wide)ctx->h[2] << 52);
    p->h0 = (uint64_t)t;
    t = (t >> 64) + ((cc_poly64_wide)ctx->h[3] << 14) + ((cc_poly64_wide)ctx->h[4] << 40);
    p->h1 = (uint64_t)t;
    p->h2 = (uint64_t)(t >> 64);

    t = (cc_poly64_wide)ctx->r[0] + ((cc_poly64_wide)ctx->r[1] << 26) +
        ((cc_poly64_wide)ctx->r[2] << 52);
    p->r0 = (uint64_t)t;
    t = (t >> 64) + ((cc_poly64_wide)ctx->r[3] << 14) + ((cc_poly64_wide)ctx->r[4] << 40);
    p->r1 = (uint64_t)t;
    p->s1 = p->r1 + (p->r1 >> 2);
}

static inline void cc_poly64_leave(const struct cc_poly64 *p, struct ccpoly1305_ctx *ctx)
{
    ctx->h[0] = (uint32_t)p->h0 & 0x3ffffffu;
    ctx->h[1] = (uint32_t)(p->h0 >> 26) & 0x3ffffffu;
    ctx->h[2] = (uint32_t)((p->h0 >> 52) | (p->h1 << 12)) & 0x3ffffffu;
    ctx->h[3] = (uint32_t)(p->h1 >> 14) & 0x3ffffffu;
    ctx->h[4] = (uint32_t)((p->h1 >> 40) | (p->h2 << 24));
}

static inline void cc_poly64_block(struct cc_poly64 *p, const unsigned char *m)
{
    cc_poly64_wide d0, d1, t;
    uint64_t h0, h1, h2, c;

    t = (cc_poly64_wide)p->h0 + cc_poly64_load(m);
    h0 = (uint64_t)t;
    t = (cc_poly64_wide)p->h1 + cc_poly64_load(m + 8) + (uint64_t)(t >> 64);
    h1 = (uint64_t)t;
    h2 = p->h2 + 1 + (uint64_t)(t >> 64);

    d0 = (cc_poly64_wide)h0 * p->r0 + (cc_poly64_wide)h1 * p->s1;
    d1 = (cc_poly64_wide)h0 * p->r1 + (cc_poly64_wide)h1 * p->r0 + h2 * p->s1;
    h2 = h2 * p->r0;

    h0 = (uint64_t)d0;
    d1 += (uint64_t)(d0 >> 64);
    h1 = (uint64_t)d1;
    h2 += (uint64_t)(d1 >> 64);

    c = (h2 >> 2) + (h2 & ~(uint64_t)3);
    h2 &= 3;
    t = (cc_poly64_wide)h0 + c;
    p->h0 = (uint64_t)t;
    t = (cc_poly64_wide)h1 + (uint64_t)(t >> 64);
    p->h1 = (uint64_t)t;
    p->h2 = h2 + (uint64_t)(t >> 64);
}

#endif /* __aarch64__ */

#endif /* LIBCC_KEXT_SRC_ARCH_ARM64_POLY1305_64_PRIV_H */
