/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The GF(2^128) core of GHASH on `pmull`, shared by the standalone fold and
 * the fused AES-CTR + GHASH batch so the reduction exists once. Blocks are
 * bit-reversed into the integer order `pmull` works in; the H powers let a
 * run of blocks fold in one dependency step per group. This internal header
 * is not part of the kernel's corecrypto headers.
 */

#ifndef _CORECRYPTO_ARCH_ARM64_GHASH_PMULL_PRIV_H_
#define _CORECRYPTO_ARCH_ARM64_GHASH_PMULL_PRIV_H_

#if defined(__aarch64__)

#include <arm_neon.h>

#define CC_GHASH_PMULL_TARGET __attribute__((target("+crypto")))

CC_GHASH_PMULL_TARGET static inline uint64_t load_be64(const unsigned char *p)
{
    return (uint64_t)p[0] << 56 | (uint64_t)p[1] << 48 | (uint64_t)p[2] << 40 |
           (uint64_t)p[3] << 32 | (uint64_t)p[4] << 24 | (uint64_t)p[5] << 16 |
           (uint64_t)p[6] << 8 | (uint64_t)p[7];
}

CC_GHASH_PMULL_TARGET static inline void store_be64(unsigned char *p, uint64_t v)
{
    p[0] = (unsigned char)(v >> 56);
    p[1] = (unsigned char)(v >> 48);
    p[2] = (unsigned char)(v >> 40);
    p[3] = (unsigned char)(v >> 32);
    p[4] = (unsigned char)(v >> 24);
    p[5] = (unsigned char)(v >> 16);
    p[6] = (unsigned char)(v >> 8);
    p[7] = (unsigned char)v;
}

/* Reverse the bits in every byte: the register counterpart of the x86 path's
 * `bitrev_bytes`, and the map between the spec's MSB-first bit order and the
 * integer order `pmull` reduces in. It is a `tbl` in a register, so the
 * reversal is constant-time. */
CC_GHASH_PMULL_TARGET static inline uint8x16_t bitrev_bytes(uint8x16_t v)
{
    const uint8x16_t nibble = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};
    uint8x16_t lo = vqtbl1q_u8(nibble, vandq_u8(v, vdupq_n_u8(0x0f)));
    uint8x16_t hi = vqtbl1q_u8(nibble, vshrq_n_u8(v, 4));

    return vorrq_u8(vshlq_n_u8(lo, 4), hi);
}

CC_GHASH_PMULL_TARGET static inline uint64x2_t rev_block(uint8x16_t v)
{
    return vreinterpretq_u64_u8(bitrev_bytes(v));
}

CC_GHASH_PMULL_TARGET static inline uint64x2_t load_rev(const unsigned char *p)
{
    return rev_block(vld1q_u8(p));
}

/* The two halves of a 128-bit value moved by one 64-bit lane. */
CC_GHASH_PMULL_TARGET static inline uint64x2_t shift_left_8(uint64x2_t v)
{
    return vextq_u64(vdupq_n_u64(0), v, 1);
}

CC_GHASH_PMULL_TARGET static inline uint64x2_t shift_right_8(uint64x2_t v)
{
    return vextq_u64(v, vdupq_n_u64(0), 1);
}

/* Carry-less 64 x 64 -> 128 of one lane pair, with both operands staying in
 * vector registers: vzip broadcasts the chosen lane and pmull takes the high
 * half, so no lane ever crosses the general-purpose register file. */
CC_GHASH_PMULL_TARGET static inline uint64x2_t clmul_lo(uint64x2_t a, uint64x2_t b)
{
    return vreinterpretq_u64_p128(vmull_high_p64(vreinterpretq_p64_u64(vzip1q_u64(a, a)),
                                                 vreinterpretq_p64_u64(vzip1q_u64(b, b))));
}

CC_GHASH_PMULL_TARGET static inline uint64x2_t clmul_hi(uint64x2_t a, uint64x2_t b)
{
    return vreinterpretq_u64_p128(vmull_high_p64(vreinterpretq_p64_u64(vzip2q_u64(a, a)),
                                                 vreinterpretq_p64_u64(vzip2q_u64(b, b))));
}

/* Karatsuba for the 128 x 128 product, left unreduced so a group of blocks can
 * share one reduction: x^128 = x^7 + x^2 + x + 1 is linear over GF(2). */
CC_GHASH_PMULL_TARGET static inline void gh_mul(uint64x2_t a, uint64x2_t b, uint64x2_t *lo,
                                                uint64x2_t *hi)
{
    uint64x2_t am = veorq_u64(a, vextq_u64(a, a, 1));
    uint64x2_t bm = veorq_u64(b, vextq_u64(b, b, 1));
    uint64x2_t t0 = clmul_lo(a, b);
    uint64x2_t t1 = clmul_hi(a, b);
    uint64x2_t t2 = clmul_lo(am, bm);
    uint64x2_t mid = veorq_u64(t2, veorq_u64(t0, t1));

    *lo = veorq_u64(t0, shift_left_8(mid));
    *hi = veorq_u64(t1, shift_right_8(mid));
}

CC_GHASH_PMULL_TARGET static inline uint64x2_t gh_reduce(uint64x2_t lo, uint64x2_t hi)
{
    const uint64x2_t r87 = vdupq_n_u64(0x87);
    uint64x2_t u0 = clmul_lo(hi, r87);
    uint64x2_t u1 = clmul_hi(hi, r87);
    uint64x2_t c = veorq_u64(u0, shift_left_8(u1));
    uint64x2_t red = clmul_hi(u1, r87);

    return veorq_u64(lo, veorq_u64(c, red));
}

CC_GHASH_PMULL_TARGET static inline uint64x2_t gfmul(uint64x2_t a, uint64x2_t b)
{
    uint64x2_t lo, hi;

    gh_mul(a, b, &lo, &hi);

    return gh_reduce(lo, hi);
}

CC_GHASH_PMULL_TARGET static inline void gh_acc(uint64x2_t a, uint64x2_t b, uint64x2_t *lo,
                                                uint64x2_t *hi)
{
    uint64x2_t l, h;

    gh_mul(a, b, &l, &h);
    *lo = veorq_u64(*lo, l);
    *hi = veorq_u64(*hi, h);
}

/* H and the accumulator travel as two big-endian words, as the mode keeps
 * them; these two are the only places the byte order is touched. */
CC_GHASH_PMULL_TARGET static inline uint64x2_t gh_load(const uint64_t w[2])
{
    unsigned char be[16];

    store_be64(be, w[0]);
    store_be64(be + 8, w[1]);

    return load_rev(be);
}

CC_GHASH_PMULL_TARGET static inline void gh_store(uint64_t w[2], uint64x2_t v)
{
    unsigned char be[16];

    vst1q_u8(be, bitrev_bytes(vreinterpretq_u8_u64(v)));
    w[0] = load_be64(be);
    w[1] = load_be64(be + 8);
}

CC_GHASH_PMULL_TARGET static inline void gh_powers(uint64x2_t *hp, size_t count, uint64x2_t hv)
{
    hp[0] = hv;
    for (size_t k = 1; k < count; k++) {
        hp[k] = gfmul(hp[k - 1], hv);
    }
}

/* One group of four blocks in a single dependency step: with H^1..H^4 in hand,
 * Y' = (Y xor X1)*H^4 xor X2*H^3 xor X3*H^2 xor X4*H. */
CC_GHASH_PMULL_TARGET static inline uint64x2_t gh_fold4(const uint64x2_t hp[4], uint64x2_t yv,
                                                        const uint64x2_t x[4])
{
    uint64x2_t lo, hi;

    gh_mul(veorq_u64(yv, x[0]), hp[3], &lo, &hi);
    gh_acc(x[1], hp[2], &lo, &hi);
    gh_acc(x[2], hp[1], &lo, &hi);
    gh_acc(x[3], hp[0], &lo, &hi);

    return gh_reduce(lo, hi);
}

CC_GHASH_PMULL_TARGET static inline uint64x2_t gh_fold8(const uint64x2_t hp[8], uint64x2_t yv,
                                                        const uint64x2_t x[8])
{
    uint64x2_t lo, hi;

    gh_mul(veorq_u64(yv, x[0]), hp[7], &lo, &hi);
    gh_acc(x[1], hp[6], &lo, &hi);
    gh_acc(x[2], hp[5], &lo, &hi);
    gh_acc(x[3], hp[4], &lo, &hi);
    gh_acc(x[4], hp[3], &lo, &hi);
    gh_acc(x[5], hp[2], &lo, &hi);
    gh_acc(x[6], hp[1], &lo, &hi);
    gh_acc(x[7], hp[0], &lo, &hi);

    return gh_reduce(lo, hi);
}

#endif /* __aarch64__ */

#endif /* _CORECRYPTO_ARCH_ARM64_GHASH_PMULL_PRIV_H_ */
