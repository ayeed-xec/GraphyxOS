/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <corecrypto/cc_priv.h>
#include <corecrypto/cchacha.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccpoly1305.h>

#if defined(__aarch64__)

#include <arm_neon.h>

#include "poly1305_64_priv.h"

#define CC_CHACHA_PASS_BYTES (4 * CCCHACHA20_BLOCK_SIZE)

static const uint8_t cc_chacha_rot8[16] = {3, 0, 1, 2, 7, 4, 5, 6, 11, 8, 9, 10, 15, 12, 13, 14};
static const uint32_t cc_chacha_lane[4] = {0, 1, 2, 3};

#define VROT16(v) vreinterpretq_u32_u16(vrev32q_u16(vreinterpretq_u16_u32(v)))
#define VROT8(v) vreinterpretq_u32_u8(vqtbl1q_u8(vreinterpretq_u8_u32(v), rot8))
#define VROT12(v) vsriq_n_u32(vshlq_n_u32((v), 12), (v), 20)
#define VROT7(v) vsriq_n_u32(vshlq_n_u32((v), 7), (v), 25)

#define VALL(stmt)                                                                                 \
    for (unsigned g = 0; g < GROUPS; g++) {                                                        \
        stmt;                                                                                      \
    }

#define VQR(a, b, c, d)                                                                            \
    VALL(x[g][a] = vaddq_u32(x[g][a], x[g][b]))                                                    \
    VALL(x[g][d] = veorq_u32(x[g][d], x[g][a]))                                                    \
    VALL(x[g][d] = VROT16(x[g][d]))                                                                \
    VALL(x[g][c] = vaddq_u32(x[g][c], x[g][d]))                                                    \
    VALL(x[g][b] = veorq_u32(x[g][b], x[g][c]))                                                    \
    VALL(x[g][b] = VROT12(x[g][b]))                                                                \
    VALL(x[g][a] = vaddq_u32(x[g][a], x[g][b]))                                                    \
    VALL(x[g][d] = veorq_u32(x[g][d], x[g][a]))                                                    \
    VALL(x[g][d] = VROT8(x[g][d]))                                                                 \
    VALL(x[g][c] = vaddq_u32(x[g][c], x[g][d]))                                                    \
    VALL(x[g][b] = veorq_u32(x[g][b], x[g][c]))                                                    \
    VALL(x[g][b] = VROT7(x[g][b]))

#define VMAC(index, mask)                                                                          \
    if ((((mask) >> (index)) & 1) != 0) {                                                          \
        cc_poly64_block(&acc, macp);                                                               \
        macp += CCPOLY1305_BLOCK_SIZE;                                                             \
    }

#define VROUND(mask)                                                                               \
    VQR(0, 4, 8, 12)                                                                               \
    VMAC(0, mask)                                                                                  \
    VQR(1, 5, 9, 13)                                                                               \
    VMAC(1, mask)                                                                                  \
    VQR(2, 6, 10, 14)                                                                              \
    VMAC(2, mask)                                                                                  \
    VQR(3, 7, 11, 15)                                                                              \
    VMAC(3, mask)                                                                                  \
    VQR(0, 5, 10, 15)                                                                              \
    VMAC(4, mask)                                                                                  \
    VQR(1, 6, 11, 12)                                                                              \
    VMAC(5, mask)                                                                                  \
    VQR(2, 7, 8, 13)                                                                               \
    VMAC(6, mask)                                                                                  \
    VQR(3, 4, 9, 14)                                                                               \
    VMAC(7, mask)

#define VXOR(at, v) vst1q_u8(dst + (at), veorq_u8(vld1q_u8(src + (at)), vreinterpretq_u8_u64(v)))

#define CC_CHACHA_PASS(name, groups, mask)                                                         \
    static void name(const uint32_t state[CCCHACHA20_STATE_WORDS], const unsigned char *src,       \
                     unsigned char *dst, struct cc_poly64 *mac, const unsigned char *macp)         \
    {                                                                                              \
        enum { GROUPS = groups };                                                                  \
        const uint8x16_t rot8 = vld1q_u8(cc_chacha_rot8);                                          \
        const uint32x4_t first = vaddq_u32(vdupq_n_u32(state[12]), vld1q_u32(cc_chacha_lane));     \
        struct cc_poly64 acc = *mac;                                                               \
        uint32x4_t k[CCCHACHA20_STATE_WORDS];                                                      \
        uint32x4_t x[GROUPS][CCCHACHA20_STATE_WORDS];                                              \
        uint32x4_t counter[GROUPS];                                                                \
                                                                                                   \
        for (unsigned i = 0; i < CCCHACHA20_STATE_WORDS; i++) {                                    \
            k[i] = vdupq_n_u32(state[i]);                                                          \
        }                                                                                          \
        for (unsigned g = 0; g < GROUPS; g++) {                                                    \
            for (unsigned i = 0; i < CCCHACHA20_STATE_WORDS; i++) {                                \
                x[g][i] = k[i];                                                                    \
            }                                                                                      \
            counter[g] = vaddq_u32(first, vdupq_n_u32(4 * g));                                     \
            x[g][12] = counter[g];                                                                 \
        }                                                                                          \
        for (unsigned r = 0; r < 8; r++) {                                                         \
            VROUND(mask)                                                                           \
        }                                                                                          \
        for (unsigned r = 0; r < 2; r++) {                                                         \
            VROUND(0)                                                                              \
        }                                                                                          \
        *mac = acc;                                                                                \
        for (unsigned g = 0; g < GROUPS; g++) {                                                    \
            for (unsigned i = 0; i < CCCHACHA20_STATE_WORDS; i++) {                                \
                x[g][i] = vaddq_u32(x[g][i], i == 12 ? counter[g] : k[i]);                         \
            }                                                                                      \
            for (unsigned q = 0; q < 4; q++) {                                                     \
                const uint32x4_t t0 = vtrn1q_u32(x[g][4 * q], x[g][4 * q + 1]);                    \
                const uint32x4_t t1 = vtrn2q_u32(x[g][4 * q], x[g][4 * q + 1]);                    \
                const uint32x4_t t2 = vtrn1q_u32(x[g][4 * q + 2], x[g][4 * q + 3]);                \
                const uint32x4_t t3 = vtrn2q_u32(x[g][4 * q + 2], x[g][4 * q + 3]);                \
                const uint64x2_t b0 =                                                              \
                    vtrn1q_u64(vreinterpretq_u64_u32(t0), vreinterpretq_u64_u32(t2));              \
                const uint64x2_t b1 =                                                              \
                    vtrn1q_u64(vreinterpretq_u64_u32(t1), vreinterpretq_u64_u32(t3));              \
                const uint64x2_t b2 =                                                              \
                    vtrn2q_u64(vreinterpretq_u64_u32(t0), vreinterpretq_u64_u32(t2));              \
                const uint64x2_t b3 =                                                              \
                    vtrn2q_u64(vreinterpretq_u64_u32(t1), vreinterpretq_u64_u32(t3));              \
                                                                                                   \
                VXOR(16 * q, b0);                                                                  \
                VXOR(CCCHACHA20_BLOCK_SIZE + 16 * q, b1);                                          \
                VXOR(2 * CCCHACHA20_BLOCK_SIZE + 16 * q, b2);                                      \
                VXOR(3 * CCCHACHA20_BLOCK_SIZE + 16 * q, b3);                                      \
            }                                                                                      \
            src += CC_CHACHA_PASS_BYTES;                                                           \
            dst += CC_CHACHA_PASS_BYTES;                                                           \
        }                                                                                          \
    }

CC_CHACHA_PASS(cc_chacha_pass1, 1, 0)
CC_CHACHA_PASS(cc_chacha_pass2, 2, 0)
CC_CHACHA_PASS(cc_chacha_pass4, 4, 0)
CC_CHACHA_PASS(cc_chacha_pass1_mac, 1, 0x11)
CC_CHACHA_PASS(cc_chacha_pass2_mac, 2, 0x55)

static size_t cc_chacha_room(const struct ccchacha20_ctx *ctx, size_t want)
{
    const uint32_t start = ctx->state[12] - (uint32_t)ctx->blocks;
    const uint64_t room = 0x100000000ULL - ((uint64_t)start + (uint64_t)ctx->blocks);

    return want > room ? (size_t)room : want;
}

static void cc_chacha_run(struct ccchacha20_ctx *ctx, const unsigned char *src, unsigned char *dst,
                          size_t blocks, struct cc_poly64 *mac, const unsigned char *macp,
                          int lagged)
{
    unsigned char last[CCCHACHA20_BLOCK_SIZE];
    const size_t nbytes = blocks * CCCHACHA20_BLOCK_SIZE;
    unsigned char *tail = dst + nbytes - CCCHACHA20_BLOCK_SIZE;
    size_t left = blocks;
    size_t pending = 0;

    memcpy(last, src + nbytes - CCCHACHA20_BLOCK_SIZE, CCCHACHA20_BLOCK_SIZE);
    while (left >= 4) {
        const unsigned groups = left >= 16 && macp == NULL ? 4 : left >= 8 ? 2 : 1;
        const size_t cap = (size_t)groups * 16;
        const int fused = macp != NULL && (!lagged || pending >= cap);

        if (groups == 4) {
            cc_chacha_pass4(ctx->state, src, dst, mac, macp);
        }
        else if (groups == 2 && fused) {
            cc_chacha_pass2_mac(ctx->state, src, dst, mac, macp);
        }
        else if (groups == 2) {
            cc_chacha_pass2(ctx->state, src, dst, mac, macp);
        }
        else if (fused) {
            cc_chacha_pass1_mac(ctx->state, src, dst, mac, macp);
        }
        else {
            cc_chacha_pass1(ctx->state, src, dst, mac, macp);
        }
        if (fused) {
            macp += cap * CCPOLY1305_BLOCK_SIZE;
        }
        else if (macp != NULL) {
            pending += cap;
        }
        ctx->state[12] = ctx->state[12] + 4 * groups;
        src += (size_t)groups * CC_CHACHA_PASS_BYTES;
        dst += (size_t)groups * CC_CHACHA_PASS_BYTES;
        left -= 4 * (size_t)groups;
    }
    while (lagged && pending != 0) {
        cc_poly64_block(mac, macp);
        macp += CCPOLY1305_BLOCK_SIZE;
        pending--;
    }
    for (size_t i = 0; i < CCCHACHA20_BLOCK_SIZE; i++) {
        ctx->keystream[i] = (unsigned char)(last[i] ^ tail[i]);
    }
    cc_clear(sizeof(last), last);
    ctx->blocks += (uint64_t)blocks;
}

void ccchacha20_blocks4_neon(const uint32_t state[CCCHACHA20_STATE_WORDS], void *out)
{
    unsigned char zero[CC_CHACHA_PASS_BYTES];
    struct cc_poly64 idle;

    memset(zero, 0, sizeof(zero));
    memset(&idle, 0, sizeof(idle));
    cc_chacha_pass1(state, zero, (unsigned char *)out, &idle, zero);
}

size_t ccchacha20poly1305_bulk_neon(struct ccchacha20_ctx *ctx, struct ccpoly1305_ctx *poly,
                                    size_t nbytes, const void *in, void *out, int encrypt)
{
    struct cc_poly64 acc;
    size_t blocks;

    if (ctx->used != CCCHACHA20_BLOCK_SIZE || poly->used != 0) {
        return 0;
    }
    blocks = cc_chacha_room(ctx, nbytes / CCCHACHA20_BLOCK_SIZE) & ~(size_t)3;
    if (blocks == 0) {
        return 0;
    }
    cc_poly64_enter(&acc, poly);
    cc_chacha_run(ctx, (const unsigned char *)in, (unsigned char *)out, blocks, &acc,
                  encrypt ? (const unsigned char *)out : (const unsigned char *)in, encrypt);
    cc_poly64_leave(&acc, poly);
    cc_clear(sizeof(acc), &acc);
    return blocks * CCCHACHA20_BLOCK_SIZE;
}

int ccchacha20_crypt_neon(struct ccchacha20_ctx *ctx, size_t nbytes, const void *in, void *out)
{
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    struct cc_poly64 idle;
    size_t left = nbytes;
    size_t blocks;

    if (ctx == NULL) {
        return CCERR_PARAMETER;
    }
    if ((ctx->flags & CCCHACHA20_KEY_SET) == 0) {
        return CCERR_CALL_SEQUENCE;
    }
    if (nbytes != 0 && (in == NULL || out == NULL)) {
        return CCERR_PARAMETER;
    }

    while (left > 0 && ctx->used < CCCHACHA20_BLOCK_SIZE) {
        *dst++ = (unsigned char)(*src++ ^ ctx->keystream[ctx->used++]);
        left--;
    }

    memset(&idle, 0, sizeof(idle));
    blocks = cc_chacha_room(ctx, left / CCCHACHA20_BLOCK_SIZE) & ~(size_t)3;
    if (blocks != 0) {
        cc_chacha_run(ctx, src, dst, blocks, &idle, NULL, 0);
        src += blocks * CCCHACHA20_BLOCK_SIZE;
        dst += blocks * CCCHACHA20_BLOCK_SIZE;
        left -= blocks * CCCHACHA20_BLOCK_SIZE;
    }

    blocks = (left + CCCHACHA20_BLOCK_SIZE - 1) / CCCHACHA20_BLOCK_SIZE;
    if (blocks >= 2 && blocks <= 4 && cc_chacha_room(ctx, blocks) == blocks) {
        unsigned char zero[CC_CHACHA_PASS_BYTES];
        unsigned char stream[CC_CHACHA_PASS_BYTES];
        const size_t whole = (blocks - 1) * CCCHACHA20_BLOCK_SIZE;

        memset(zero, 0, sizeof(zero));
        cc_chacha_pass1(ctx->state, zero, stream, &idle, zero);
        for (size_t i = 0; i < left; i++) {
            dst[i] = (unsigned char)(src[i] ^ stream[i]);
        }
        memcpy(ctx->keystream, stream + whole, CCCHACHA20_BLOCK_SIZE);
        cc_clear(sizeof(stream), stream);
        ctx->state[12] = ctx->state[12] + (uint32_t)blocks;
        ctx->blocks += (uint64_t)blocks;
        ctx->used = left - whole;
        return 0;
    }

    while (left > 0) {
        size_t take;

        if (ctx->used == CCCHACHA20_BLOCK_SIZE) {
            if (cc_chacha_room(ctx, 1) == 0) {
                return CCERR_PARAMETER;
            }
            ccchacha20_block(ctx->state, ctx->keystream);
            ctx->state[12] = ctx->state[12] + 1;
            ctx->blocks++;
            ctx->used = 0;
        }
        take = CCCHACHA20_BLOCK_SIZE - ctx->used;
        if (take > left) {
            take = left;
        }
        for (size_t i = 0; i < take; i++) {
            dst[i] = (unsigned char)(src[i] ^ ctx->keystream[ctx->used + i]);
        }
        ctx->used += take;
        src += take;
        dst += take;
        left -= take;
    }
    return 0;
}

#else /* !__aarch64__ */

typedef int cc_chacha20_neon_unused;

#endif /* __aarch64__ */
