/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <corecrypto/ccmem.h>
#include <corecrypto/ccpoly1305.h>

#if defined(__aarch64__)

#include "poly1305_64_priv.h"

#include <arm_neon.h>

#define CC_POLY64_WIDE_BYTES (4 * CCPOLY1305_BLOCK_SIZE)
#define CC_POLY64_WIDE_MIN (16 * CCPOLY1305_BLOCK_SIZE)
#define CC_POLY64_WIDER_MIN (128 * CCPOLY1305_BLOCK_SIZE)

struct cc_poly64_power {
    uint64_t k0, k1, k2;
};

struct cc_poly64_col {
    uint64_t lo, hi, top;
};

static inline __attribute__((always_inline)) void cc_poly64_put(struct cc_poly64_col *c, uint64_t x,
                                                                uint64_t y)
{
    const cc_poly64_wide p = (cc_poly64_wide)x * y;
    cc_poly64_wide t = (cc_poly64_wide)c->lo + (uint64_t)p;

    c->lo = (uint64_t)t;
    t = (cc_poly64_wide)c->hi + (uint64_t)(p >> 64) + (uint64_t)(t >> 64);
    c->hi = (uint64_t)t;
    c->top += (uint64_t)(t >> 64);
}

static inline __attribute__((always_inline)) void
cc_poly64_term(struct cc_poly64_col c[4], uint64_t *c4, uint64_t a0, uint64_t a1, uint64_t a2,
               uint64_t k0, uint64_t k1, uint64_t k2)
{
    cc_poly64_put(&c[0], a0, k0);
    cc_poly64_put(&c[1], a0, k1);
    cc_poly64_put(&c[1], a1, k0);
    cc_poly64_put(&c[2], a1, k1);
    cc_poly64_put(&c[2], a0, k2);
    cc_poly64_put(&c[2], a2, k0);
    cc_poly64_put(&c[3], a1, k2);
    cc_poly64_put(&c[3], a2, k1);
    *c4 += a2 * k2;
}

static inline __attribute__((always_inline)) void
cc_poly64_fold(uint64_t h[3], const struct cc_poly64_col c[4], uint64_t c4)
{
    cc_poly64_wide t;
    uint64_t p0, p1, p2, p3, p4, f;

    p0 = c[0].lo;
    t = (cc_poly64_wide)c[0].hi + c[1].lo;
    p1 = (uint64_t)t;
    t = (t >> 64) + c[0].top + c[1].hi + c[2].lo;
    p2 = (uint64_t)t;
    t = (t >> 64) + c[1].top + c[2].hi + c[3].lo;
    p3 = (uint64_t)t;
    p4 = (uint64_t)(t >> 64) + c[2].top + c[3].hi + c4;

    t = (cc_poly64_wide)p0 + (p2 & ~(uint64_t)3) + ((p2 >> 2) | (p3 << 62));
    h[0] = (uint64_t)t;
    t = (t >> 64) + p1 + p3 + ((p3 >> 2) | (p4 << 62));
    h[1] = (uint64_t)t;
    h[2] = (uint64_t)(t >> 64) + (p2 & 3) + p4 + (p4 >> 2);

    f = (h[2] >> 2) * 5;
    h[2] &= 3;
    t = (cc_poly64_wide)h[0] + f;
    h[0] = (uint64_t)t;
    t = (cc_poly64_wide)h[1] + (uint64_t)(t >> 64);
    h[1] = (uint64_t)t;
    h[2] += (uint64_t)(t >> 64);
}

static void cc_poly64_power_mul(struct cc_poly64_power *out, const struct cc_poly64_power *a,
                                const struct cc_poly64_power *b)
{
    struct cc_poly64_col c[4] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
    uint64_t h[3];
    uint64_t c4 = 0;

    cc_poly64_term(c, &c4, a->k0, a->k1, a->k2, b->k0, b->k1, b->k2);
    cc_poly64_fold(h, c, c4);
    out->k0 = h[0];
    out->k1 = h[1];
    out->k2 = h[2];
    cc_clear(sizeof(c), c);
    cc_clear(sizeof(h), h);
}

static void cc_poly64_pad_sum(uint64_t sum[3], const struct cc_poly64_power *k, unsigned count)
{
    cc_poly64_wide t;

    sum[0] = 0;
    sum[1] = 0;
    sum[2] = 0;
    for (unsigned i = 0; i < count; i++) {
        t = (cc_poly64_wide)sum[0] + k[i].k0;
        sum[0] = (uint64_t)t;
        t = (cc_poly64_wide)sum[1] + k[i].k1 + (uint64_t)(t >> 64);
        sum[1] = (uint64_t)t;
        sum[2] += k[i].k2 + (uint64_t)(t >> 64);
    }
}

static inline __attribute__((always_inline)) void
cc_poly64_step(uint64_t h[3], const unsigned char *m, const struct cc_poly64_power *k,
               const uint32x4_t *tops, const uint64_t pad[3], unsigned blocks)
{
    struct cc_poly64_col c[4] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
    uint64x2_t qlo = vdupq_n_u64(0), qhi = vdupq_n_u64(0);
    uint64_t q0, q2;
    uint64_t c4 = 0;
    cc_poly64_wide t;

    for (unsigned i = 1; i + 1 < blocks; i++) {
        const unsigned char *b = m + CCPOLY1305_BLOCK_SIZE * i;
        const uint32x4_t v = vreinterpretq_u32_u8(vld1q_u8(b));
        const uint32x4_t top = tops[blocks - 1 - i];

        cc_poly64_term(c, &c4, cc_poly64_load(b), cc_poly64_load(b + 8), 0, k[blocks - 1 - i].k0,
                       k[blocks - 1 - i].k1, 0);
        qlo = vmlal_u32(qlo, vget_low_u32(v), vget_low_u32(top));
        qhi = vmlal_high_u32(qhi, v, top);
    }
    cc_poly64_term(c, &c4, cc_poly64_load(m + CCPOLY1305_BLOCK_SIZE * (blocks - 1)),
                   cc_poly64_load(m + CCPOLY1305_BLOCK_SIZE * (blocks - 1) + 8), 0, k[0].k0,
                   k[0].k1, 0);

    t = (cc_poly64_wide)vgetq_lane_u64(qlo, 0) + ((cc_poly64_wide)vgetq_lane_u64(qlo, 1) << 32) +
        pad[0];
    q0 = (uint64_t)t;
    t = (t >> 64) + vgetq_lane_u64(qhi, 0) + ((cc_poly64_wide)vgetq_lane_u64(qhi, 1) << 32) +
        pad[1];
    q2 = (uint64_t)t;
    c4 += (uint64_t)(t >> 64) + pad[2];
    cc_poly64_put(&c[2], q0, 1);
    cc_poly64_put(&c[3], q2, 1);

    t = (cc_poly64_wide)h[0] + cc_poly64_load(m);
    h[0] = (uint64_t)t;
    t = (cc_poly64_wide)h[1] + cc_poly64_load(m + 8) + (uint64_t)(t >> 64);
    h[1] = (uint64_t)t;
    h[2] += 1 + (uint64_t)(t >> 64);
    cc_poly64_term(c, &c4, h[0], h[1], h[2], k[blocks - 1].k0, k[blocks - 1].k1, k[blocks - 1].k2);
    cc_poly64_fold(h, c, c4);
}

static size_t cc_poly64_wide_run(struct cc_poly64 *acc, const unsigned char *m, size_t nbytes)
{
    struct cc_poly64_power k[8];
    uint64_t h[3] = {acc->h0, acc->h1, acc->h2};
    uint32x4_t tops[8];
    uint64_t pad[3];
    size_t done = 0;

    k[0].k0 = acc->r0;
    k[0].k1 = acc->r1;
    k[0].k2 = 0;
    cc_poly64_power_mul(&k[1], &k[0], &k[0]);
    cc_poly64_power_mul(&k[2], &k[1], &k[0]);
    cc_poly64_power_mul(&k[3], &k[1], &k[1]);
    if (nbytes >= CC_POLY64_WIDER_MIN) {
        cc_poly64_power_mul(&k[4], &k[3], &k[0]);
        cc_poly64_power_mul(&k[5], &k[2], &k[2]);
        cc_poly64_power_mul(&k[6], &k[3], &k[2]);
        cc_poly64_power_mul(&k[7], &k[3], &k[3]);
        cc_poly64_pad_sum(pad, k, 7);
        for (unsigned i = 0; i < 8; i++) {
            tops[i] = vdupq_n_u32((uint32_t)k[i].k2);
        }
        for (; nbytes - done >= 2 * CC_POLY64_WIDE_BYTES; done += 2 * CC_POLY64_WIDE_BYTES) {
            cc_poly64_step(h, m + done, k, tops, pad, 8);
        }
    }
    cc_poly64_pad_sum(pad, k, 3);
    for (unsigned i = 0; i < 4; i++) {
        tops[i] = vdupq_n_u32((uint32_t)k[i].k2);
    }
    for (; nbytes - done >= CC_POLY64_WIDE_BYTES; done += CC_POLY64_WIDE_BYTES) {
        cc_poly64_step(h, m + done, k, tops, pad, 4);
    }
    acc->h0 = h[0];
    acc->h1 = h[1];
    acc->h2 = h[2];
    cc_clear(sizeof(k), k);
    cc_clear(sizeof(h), h);
    cc_clear(sizeof(pad), pad);
    cc_clear(sizeof(tops), tops);
    return done;
}

void ccpoly1305_update_neon(struct ccpoly1305_ctx *ctx, size_t nbytes, const void *data)
{
    const unsigned char *p = (const unsigned char *)data;
    struct cc_poly64 acc;

    if (ctx->used != 0 || nbytes < CCPOLY1305_BLOCK_SIZE) {
        size_t take = CCPOLY1305_BLOCK_SIZE - ctx->used;

        if (take > nbytes) {
            take = nbytes;
        }
        memcpy(ctx->buf + ctx->used, p, take);
        ctx->used += take;
        p += take;
        nbytes -= take;
        if (ctx->used != CCPOLY1305_BLOCK_SIZE) {
            return;
        }
        cc_poly64_enter(&acc, ctx);
        cc_poly64_block(&acc, ctx->buf);
        ctx->used = 0;
    }
    else {
        cc_poly64_enter(&acc, ctx);
    }

    if (nbytes >= CC_POLY64_WIDE_MIN) {
        const size_t done = cc_poly64_wide_run(&acc, p, nbytes);

        p += done;
        nbytes -= done;
    }
    while (nbytes >= CCPOLY1305_BLOCK_SIZE) {
        cc_poly64_block(&acc, p);
        p += CCPOLY1305_BLOCK_SIZE;
        nbytes -= CCPOLY1305_BLOCK_SIZE;
    }
    cc_poly64_leave(&acc, ctx);
    cc_clear(sizeof(acc), &acc);

    if (nbytes != 0) {
        memcpy(ctx->buf, p, nbytes);
        ctx->used = nbytes;
    }
}

#else /* !__aarch64__ */

typedef int cc_poly1305_neon_unused;

#endif /* __aarch64__ */
