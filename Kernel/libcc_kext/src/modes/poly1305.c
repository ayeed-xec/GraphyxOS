/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Poly1305, written from RFC 8439 section 2.5 with the 5x26-bit limb form the
 * reference description uses: r is clamped to 2^124-8, h accumulates
 * (h + block + 2^128) * r mod 2^130-5 per 16-byte block and is fully reduced
 * before the final pad is added.
 *
 * A partial last block is zero-filled after the 0x01 byte, which is the same
 * statement as "append a 1 bit and pad with zeros". `ccpoly1305_finalize`
 * leaves the context usable for nothing else, but it does not zero it: the
 * caller owns the key material.
 *
 * On x86 with AVX2 an update of a whole number of four-block groups runs the
 * four 26-bit-limb accumulators in the four 64-bit lanes of a vector: lane j
 * multiplies by r^(4-j), so the group's four blocks are folded with one
 * convolution and one carry chain, and the lanes are summed into the single
 * accumulator when the group ends. r^2, r^3 and r^4 are derived once per call.
 * The scalar block above stays the fallback and the oracle, every path shares
 * `ccpoly1305_finalize`, and the tag does not depend on which one ran.
 */

#include "../cpu/cc_cpu.h"
#include <corecrypto/ccmem.h>
#include <corecrypto/ccpoly1305.h>

#if defined(__aarch64__)
#include "../cpu/cc_cpu.h"
void ccpoly1305_update_neon(struct ccpoly1305_ctx *ctx, size_t nbytes, const void *data);
#endif

#if defined(__x86_64__) || defined(__i386__)
#define CCPOLY1305_X86_SIMD 1
#include <immintrin.h>
#endif

static uint32_t load32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void ccpoly1305_init(struct ccpoly1305_ctx *ctx, const void *key)
{
    const unsigned char *k = (const unsigned char *)key;
    uint32_t t0 = load32(k);
    uint32_t t1 = load32(k + 4);
    uint32_t t2 = load32(k + 8);
    uint32_t t3 = load32(k + 12);

    ctx->r[0] = t0 & 0x3ffffffu;
    ctx->r[1] = ((t0 >> 26) | (t1 << 6)) & 0x3ffff03u;
    ctx->r[2] = ((t1 >> 20) | (t2 << 12)) & 0x3ffc0ffu;
    ctx->r[3] = ((t2 >> 14) | (t3 << 18)) & 0x3f03fffu;
    ctx->r[4] = (t3 >> 8) & 0x00fffffu;

    memset(ctx->h, 0, sizeof(ctx->h));
    ctx->pad[0] = load32(k + 16);
    ctx->pad[1] = load32(k + 20);
    ctx->pad[2] = load32(k + 24);
    ctx->pad[3] = load32(k + 28);
    ctx->used = 0;
}

/* h = (h + block) * r mod 2^130-5, with the block's 0x01 bit set. */
static void block(struct ccpoly1305_ctx *ctx, const unsigned char *m, uint32_t hibit)
{
    uint64_t d0, d1, d2, d3, d4;
    uint64_t c;
    uint32_t t0, t1, t2, t3;
    uint64_t s1 = (uint64_t)ctx->r[1] * 5;
    uint64_t s2 = (uint64_t)ctx->r[2] * 5;
    uint64_t s3 = (uint64_t)ctx->r[3] * 5;
    uint64_t s4 = (uint64_t)ctx->r[4] * 5;

    t0 = load32(m);
    t1 = load32(m + 4);
    t2 = load32(m + 8);
    t3 = load32(m + 12);

    ctx->h[0] += t0 & 0x3ffffffu;
    ctx->h[1] += ((t0 >> 26) | (t1 << 6)) & 0x3ffffffu;
    ctx->h[2] += ((t1 >> 20) | (t2 << 12)) & 0x3ffffffu;
    ctx->h[3] += ((t2 >> 14) | (t3 << 18)) & 0x3ffffffu;
    ctx->h[4] += (t3 >> 8) | hibit;

    d0 = (uint64_t)ctx->h[0] * ctx->r[0] + (uint64_t)ctx->h[1] * s4 + (uint64_t)ctx->h[2] * s3 +
         (uint64_t)ctx->h[3] * s2 + (uint64_t)ctx->h[4] * s1;
    d1 = (uint64_t)ctx->h[0] * ctx->r[1] + (uint64_t)ctx->h[1] * ctx->r[0] +
         (uint64_t)ctx->h[2] * s4 + (uint64_t)ctx->h[3] * s3 + (uint64_t)ctx->h[4] * s2;
    d2 = (uint64_t)ctx->h[0] * ctx->r[2] + (uint64_t)ctx->h[1] * ctx->r[1] +
         (uint64_t)ctx->h[2] * ctx->r[0] + (uint64_t)ctx->h[3] * s4 + (uint64_t)ctx->h[4] * s3;
    d3 = (uint64_t)ctx->h[0] * ctx->r[3] + (uint64_t)ctx->h[1] * ctx->r[2] +
         (uint64_t)ctx->h[2] * ctx->r[1] + (uint64_t)ctx->h[3] * ctx->r[0] +
         (uint64_t)ctx->h[4] * s4;
    d4 = (uint64_t)ctx->h[0] * ctx->r[4] + (uint64_t)ctx->h[1] * ctx->r[3] +
         (uint64_t)ctx->h[2] * ctx->r[2] + (uint64_t)ctx->h[3] * ctx->r[1] +
         (uint64_t)ctx->h[4] * ctx->r[0];

    c = d0 >> 26;
    ctx->h[0] = (uint32_t)d0 & 0x3ffffffu;
    d1 += c;
    c = d1 >> 26;
    ctx->h[1] = (uint32_t)d1 & 0x3ffffffu;
    d2 += c;
    c = d2 >> 26;
    ctx->h[2] = (uint32_t)d2 & 0x3ffffffu;
    d3 += c;
    c = d3 >> 26;
    ctx->h[3] = (uint32_t)d3 & 0x3ffffffu;
    d4 += c;
    c = d4 >> 26;
    ctx->h[4] = (uint32_t)d4 & 0x3ffffffu;
    ctx->h[0] += (uint32_t)c * 5;
    c = ctx->h[0] >> 26;
    ctx->h[0] &= 0x3ffffffu;
    ctx->h[1] += (uint32_t)c;
}

#ifdef CCPOLY1305_X86_SIMD

#define POLY1305_AVX2 __attribute__((target("avx2")))
#define POLY1305_M26 0x3ffffffu

static int poly1305_have_avx2(void)
{
    return cc_cpu_has(CC_CPU_AVX2) ? 1 : 0;
}

/* out = a * b mod 2^130-5: the five-term limb convolution `block` runs, with
 * no message folded in. Called once per update to derive the r^2, r^3 and r^4
 * the four vector lanes multiply by. */
static void poly1305_mul(uint32_t out[5], const uint32_t a[5], const uint32_t b[5])
{
    uint64_t s1 = (uint64_t)b[1] * 5u;
    uint64_t s2 = (uint64_t)b[2] * 5u;
    uint64_t s3 = (uint64_t)b[3] * 5u;
    uint64_t s4 = (uint64_t)b[4] * 5u;
    uint64_t d0 = (uint64_t)a[0] * b[0] + (uint64_t)a[1] * s4 + (uint64_t)a[2] * s3 +
                  (uint64_t)a[3] * s2 + (uint64_t)a[4] * s1;
    uint64_t d1 = (uint64_t)a[0] * b[1] + (uint64_t)a[1] * b[0] + (uint64_t)a[2] * s4 +
                  (uint64_t)a[3] * s3 + (uint64_t)a[4] * s2;
    uint64_t d2 = (uint64_t)a[0] * b[2] + (uint64_t)a[1] * b[1] + (uint64_t)a[2] * b[0] +
                  (uint64_t)a[3] * s4 + (uint64_t)a[4] * s3;
    uint64_t d3 = (uint64_t)a[0] * b[3] + (uint64_t)a[1] * b[2] + (uint64_t)a[2] * b[1] +
                  (uint64_t)a[3] * b[0] + (uint64_t)a[4] * s4;
    uint64_t d4 = (uint64_t)a[0] * b[4] + (uint64_t)a[1] * b[3] + (uint64_t)a[2] * b[2] +
                  (uint64_t)a[3] * b[1] + (uint64_t)a[4] * b[0];
    uint64_t c;
    uint64_t t;

    c = d0 >> 26;
    out[0] = (uint32_t)d0 & POLY1305_M26;
    d1 += c;
    c = d1 >> 26;
    out[1] = (uint32_t)d1 & POLY1305_M26;
    d2 += c;
    c = d2 >> 26;
    out[2] = (uint32_t)d2 & POLY1305_M26;
    d3 += c;
    c = d3 >> 26;
    out[3] = (uint32_t)d3 & POLY1305_M26;
    d4 += c;
    c = d4 >> 26;
    out[4] = (uint32_t)d4 & POLY1305_M26;
    t = (uint64_t)out[0] + c * 5u;
    out[0] = (uint32_t)t & POLY1305_M26;
    out[1] += (uint32_t)(t >> 26);
}

POLY1305_AVX2 static uint64_t poly1305_hsum(__m256i v)
{
    __m128i t = _mm_add_epi64(_mm256_castsi256_si128(v), _mm256_extracti128_si256(v, 1));

    t = _mm_add_epi64(t, _mm_unpackhi_epi64(t, t));
    return (uint64_t)_mm_cvtsi128_si64(t);
}

POLY1305_AVX2 static void poly1305_blocks_avx2(struct ccpoly1305_ctx *ctx, const unsigned char *p,
                                               size_t groups)
{
    const __m256i m26 = _mm256_set1_epi64x((long long)POLY1305_M26);
    const __m256i hibit = _mm256_set1_epi64x((long long)(1u << 24));
    uint32_t pw[4][5];
    __m256i r[5], s[5], r4[5], s4[5];
    __m256i h0, h1, h2, h3, h4, d0, d1, d2, d3, d4, carry;
    uint64_t e0, e1, e2, e3, e4, c, t;
    unsigned k;

    memcpy(pw[0], ctx->r, sizeof pw[0]);
    poly1305_mul(pw[1], pw[0], pw[0]);
    poly1305_mul(pw[2], pw[1], pw[0]);
    poly1305_mul(pw[3], pw[1], pw[1]);
    for (k = 0; k < 5; k++) {
        r[k] = _mm256_set_epi64x((long long)pw[0][k], (long long)pw[2][k], (long long)pw[1][k],
                                 (long long)pw[3][k]);
        s[k] = _mm256_add_epi64(r[k], _mm256_slli_epi64(r[k], 2));
        r4[k] = _mm256_set1_epi64x((long long)pw[3][k]);
        s4[k] = _mm256_add_epi64(r4[k], _mm256_slli_epi64(r4[k], 2));
    }
    h0 = _mm256_set_epi64x(0, 0, 0, (long long)ctx->h[0]);
    h1 = _mm256_set_epi64x(0, 0, 0, (long long)ctx->h[1]);
    h2 = _mm256_set_epi64x(0, 0, 0, (long long)ctx->h[2]);
    h3 = _mm256_set_epi64x(0, 0, 0, (long long)ctx->h[3]);
    h4 = _mm256_set_epi64x(0, 0, 0, (long long)ctx->h[4]);

    for (;;) {
        const __m256i y0 = _mm256_loadu_si256((const __m256i *)(const void *)p);
        const __m256i y1 = _mm256_loadu_si256((const __m256i *)(const void *)(p + 32));
        const __m256i lo = _mm256_unpacklo_epi64(y0, y1);
        const __m256i hi = _mm256_unpackhi_epi64(y0, y1);

        h0 = _mm256_add_epi64(h0, _mm256_and_si256(lo, m26));
        h1 = _mm256_add_epi64(h1, _mm256_and_si256(_mm256_srli_epi64(lo, 26), m26));
        h2 = _mm256_add_epi64(
            h2, _mm256_and_si256(
                    _mm256_or_si256(_mm256_srli_epi64(lo, 52), _mm256_slli_epi64(hi, 12)), m26));
        h3 = _mm256_add_epi64(h3, _mm256_and_si256(_mm256_srli_epi64(hi, 14), m26));
        h4 = _mm256_add_epi64(h4, _mm256_or_si256(_mm256_srli_epi64(hi, 40), hibit));
        p += 4 * CCPOLY1305_BLOCK_SIZE;
        if (--groups == 0) {
            break;
        }

        d0 = _mm256_add_epi64(
            _mm256_add_epi64(
                _mm256_add_epi64(_mm256_mul_epu32(h0, r4[0]), _mm256_mul_epu32(h1, s4[4])),
                _mm256_add_epi64(_mm256_mul_epu32(h2, s4[3]), _mm256_mul_epu32(h3, s4[2]))),
            _mm256_mul_epu32(h4, s4[1]));
        d1 = _mm256_add_epi64(
            _mm256_add_epi64(
                _mm256_add_epi64(_mm256_mul_epu32(h0, r4[1]), _mm256_mul_epu32(h1, r4[0])),
                _mm256_add_epi64(_mm256_mul_epu32(h2, s4[4]), _mm256_mul_epu32(h3, s4[3]))),
            _mm256_mul_epu32(h4, s4[2]));
        d2 = _mm256_add_epi64(
            _mm256_add_epi64(
                _mm256_add_epi64(_mm256_mul_epu32(h0, r4[2]), _mm256_mul_epu32(h1, r4[1])),
                _mm256_add_epi64(_mm256_mul_epu32(h2, r4[0]), _mm256_mul_epu32(h3, s4[4]))),
            _mm256_mul_epu32(h4, s4[3]));
        d3 = _mm256_add_epi64(
            _mm256_add_epi64(
                _mm256_add_epi64(_mm256_mul_epu32(h0, r4[3]), _mm256_mul_epu32(h1, r4[2])),
                _mm256_add_epi64(_mm256_mul_epu32(h2, r4[1]), _mm256_mul_epu32(h3, r4[0]))),
            _mm256_mul_epu32(h4, s4[4]));
        d4 = _mm256_add_epi64(
            _mm256_add_epi64(
                _mm256_add_epi64(_mm256_mul_epu32(h0, r4[4]), _mm256_mul_epu32(h1, r4[3])),
                _mm256_add_epi64(_mm256_mul_epu32(h2, r4[2]), _mm256_mul_epu32(h3, r4[1]))),
            _mm256_mul_epu32(h4, r4[0]));

        carry = _mm256_srli_epi64(d0, 26);
        d0 = _mm256_and_si256(d0, m26);
        d1 = _mm256_add_epi64(d1, carry);
        carry = _mm256_srli_epi64(d3, 26);
        d3 = _mm256_and_si256(d3, m26);
        d4 = _mm256_add_epi64(d4, carry);
        carry = _mm256_srli_epi64(d1, 26);
        d1 = _mm256_and_si256(d1, m26);
        d2 = _mm256_add_epi64(d2, carry);
        carry = _mm256_srli_epi64(d4, 26);
        d4 = _mm256_and_si256(d4, m26);
        d0 = _mm256_add_epi64(d0, _mm256_add_epi64(carry, _mm256_slli_epi64(carry, 2)));
        carry = _mm256_srli_epi64(d2, 26);
        h2 = _mm256_and_si256(d2, m26);
        d3 = _mm256_add_epi64(d3, carry);
        carry = _mm256_srli_epi64(d0, 26);
        h0 = _mm256_and_si256(d0, m26);
        h1 = _mm256_add_epi64(d1, carry);
        carry = _mm256_srli_epi64(d3, 26);
        h3 = _mm256_and_si256(d3, m26);
        h4 = _mm256_add_epi64(d4, carry);
    }

    d0 = _mm256_add_epi64(
        _mm256_add_epi64(_mm256_add_epi64(_mm256_mul_epu32(h0, r[0]), _mm256_mul_epu32(h1, s[4])),
                         _mm256_add_epi64(_mm256_mul_epu32(h2, s[3]), _mm256_mul_epu32(h3, s[2]))),
        _mm256_mul_epu32(h4, s[1]));
    d1 = _mm256_add_epi64(
        _mm256_add_epi64(_mm256_add_epi64(_mm256_mul_epu32(h0, r[1]), _mm256_mul_epu32(h1, r[0])),
                         _mm256_add_epi64(_mm256_mul_epu32(h2, s[4]), _mm256_mul_epu32(h3, s[3]))),
        _mm256_mul_epu32(h4, s[2]));
    d2 = _mm256_add_epi64(
        _mm256_add_epi64(_mm256_add_epi64(_mm256_mul_epu32(h0, r[2]), _mm256_mul_epu32(h1, r[1])),
                         _mm256_add_epi64(_mm256_mul_epu32(h2, r[0]), _mm256_mul_epu32(h3, s[4]))),
        _mm256_mul_epu32(h4, s[3]));
    d3 = _mm256_add_epi64(
        _mm256_add_epi64(_mm256_add_epi64(_mm256_mul_epu32(h0, r[3]), _mm256_mul_epu32(h1, r[2])),
                         _mm256_add_epi64(_mm256_mul_epu32(h2, r[1]), _mm256_mul_epu32(h3, r[0]))),
        _mm256_mul_epu32(h4, s[4]));
    d4 = _mm256_add_epi64(
        _mm256_add_epi64(_mm256_add_epi64(_mm256_mul_epu32(h0, r[4]), _mm256_mul_epu32(h1, r[3])),
                         _mm256_add_epi64(_mm256_mul_epu32(h2, r[2]), _mm256_mul_epu32(h3, r[1]))),
        _mm256_mul_epu32(h4, r[0]));
    e0 = poly1305_hsum(d0);
    e1 = poly1305_hsum(d1);
    e2 = poly1305_hsum(d2);
    e3 = poly1305_hsum(d3);
    e4 = poly1305_hsum(d4);
    c = e0 >> 26;
    e1 += c;
    c = e1 >> 26;
    e2 += c;
    c = e2 >> 26;
    e3 += c;
    c = e3 >> 26;
    e4 += c;
    c = e4 >> 26;
    t = (e0 & POLY1305_M26) + c * 5u;
    ctx->h[0] = (uint32_t)t & POLY1305_M26;
    ctx->h[1] = ((uint32_t)e1 & POLY1305_M26) + (uint32_t)(t >> 26);
    ctx->h[2] = (uint32_t)e2 & POLY1305_M26;
    ctx->h[3] = (uint32_t)e3 & POLY1305_M26;
    ctx->h[4] = (uint32_t)e4 & POLY1305_M26;
    cc_clear(sizeof pw, pw);
    cc_clear(sizeof r, r);
    cc_clear(sizeof s, s);
    cc_clear(sizeof r4, r4);
    cc_clear(sizeof s4, s4);
}

#define POLY1305_AVX512 __attribute__((target("avx512f")))

POLY1305_AVX512 static void poly1305_blocks_avx512(struct ccpoly1305_ctx *ctx,
                                                   const unsigned char *p, size_t groups)
{
    const __m512i m26 = _mm512_set1_epi64((long long)POLY1305_M26);
    const __m512i hibit = _mm512_set1_epi64((long long)(1u << 24));
    const __m512i even = _mm512_set_epi64(14, 12, 10, 8, 6, 4, 2, 0);
    const __m512i odd = _mm512_set_epi64(15, 13, 11, 9, 7, 5, 3, 1);
    uint32_t pw[8][5];
    __m512i r[5], s[5], r8[5], s8[5];
    __m512i h0, h1, h2, h3, h4, d0, d1, d2, d3, d4, carry;
    uint64_t e0, e1, e2, e3, e4, c, t;
    unsigned k;

    memcpy(pw[0], ctx->r, sizeof pw[0]);
    poly1305_mul(pw[1], pw[0], pw[0]);
    poly1305_mul(pw[2], pw[1], pw[0]);
    poly1305_mul(pw[3], pw[1], pw[1]);
    poly1305_mul(pw[4], pw[3], pw[0]);
    poly1305_mul(pw[5], pw[2], pw[2]);
    poly1305_mul(pw[6], pw[5], pw[0]);
    poly1305_mul(pw[7], pw[3], pw[3]);
    for (k = 0; k < 5; k++) {
        r[k] = _mm512_set_epi64((long long)pw[0][k], (long long)pw[1][k], (long long)pw[2][k],
                                (long long)pw[3][k], (long long)pw[4][k], (long long)pw[5][k],
                                (long long)pw[6][k], (long long)pw[7][k]);
        s[k] = _mm512_add_epi64(r[k], _mm512_slli_epi64(r[k], 2));
        r8[k] = _mm512_set1_epi64((long long)pw[7][k]);
        s8[k] = _mm512_add_epi64(r8[k], _mm512_slli_epi64(r8[k], 2));
    }
    h0 = _mm512_maskz_set1_epi64((__mmask8)1, (long long)ctx->h[0]);
    h1 = _mm512_maskz_set1_epi64((__mmask8)1, (long long)ctx->h[1]);
    h2 = _mm512_maskz_set1_epi64((__mmask8)1, (long long)ctx->h[2]);
    h3 = _mm512_maskz_set1_epi64((__mmask8)1, (long long)ctx->h[3]);
    h4 = _mm512_maskz_set1_epi64((__mmask8)1, (long long)ctx->h[4]);

    for (;;) {
        const __m512i y0 = _mm512_loadu_si512((const void *)p);
        const __m512i y1 = _mm512_loadu_si512((const void *)(p + 64));
        const __m512i lo = _mm512_permutex2var_epi64(y0, even, y1);
        const __m512i hi = _mm512_permutex2var_epi64(y0, odd, y1);

        h0 = _mm512_add_epi64(h0, _mm512_and_si512(lo, m26));
        h1 = _mm512_add_epi64(h1, _mm512_and_si512(_mm512_srli_epi64(lo, 26), m26));
        h2 = _mm512_add_epi64(
            h2, _mm512_and_si512(
                    _mm512_or_si512(_mm512_srli_epi64(lo, 52), _mm512_slli_epi64(hi, 12)), m26));
        h3 = _mm512_add_epi64(h3, _mm512_and_si512(_mm512_srli_epi64(hi, 14), m26));
        h4 = _mm512_add_epi64(h4, _mm512_or_si512(_mm512_srli_epi64(hi, 40), hibit));
        p += 8 * CCPOLY1305_BLOCK_SIZE;
        if (--groups == 0) {
            break;
        }

        d0 = _mm512_add_epi64(
            _mm512_add_epi64(
                _mm512_add_epi64(_mm512_mul_epu32(h0, r8[0]), _mm512_mul_epu32(h1, s8[4])),
                _mm512_add_epi64(_mm512_mul_epu32(h2, s8[3]), _mm512_mul_epu32(h3, s8[2]))),
            _mm512_mul_epu32(h4, s8[1]));
        d1 = _mm512_add_epi64(
            _mm512_add_epi64(
                _mm512_add_epi64(_mm512_mul_epu32(h0, r8[1]), _mm512_mul_epu32(h1, r8[0])),
                _mm512_add_epi64(_mm512_mul_epu32(h2, s8[4]), _mm512_mul_epu32(h3, s8[3]))),
            _mm512_mul_epu32(h4, s8[2]));
        d2 = _mm512_add_epi64(
            _mm512_add_epi64(
                _mm512_add_epi64(_mm512_mul_epu32(h0, r8[2]), _mm512_mul_epu32(h1, r8[1])),
                _mm512_add_epi64(_mm512_mul_epu32(h2, r8[0]), _mm512_mul_epu32(h3, s8[4]))),
            _mm512_mul_epu32(h4, s8[3]));
        d3 = _mm512_add_epi64(
            _mm512_add_epi64(
                _mm512_add_epi64(_mm512_mul_epu32(h0, r8[3]), _mm512_mul_epu32(h1, r8[2])),
                _mm512_add_epi64(_mm512_mul_epu32(h2, r8[1]), _mm512_mul_epu32(h3, r8[0]))),
            _mm512_mul_epu32(h4, s8[4]));
        d4 = _mm512_add_epi64(
            _mm512_add_epi64(
                _mm512_add_epi64(_mm512_mul_epu32(h0, r8[4]), _mm512_mul_epu32(h1, r8[3])),
                _mm512_add_epi64(_mm512_mul_epu32(h2, r8[2]), _mm512_mul_epu32(h3, r8[1]))),
            _mm512_mul_epu32(h4, r8[0]));

        carry = _mm512_srli_epi64(d0, 26);
        d0 = _mm512_and_si512(d0, m26);
        d1 = _mm512_add_epi64(d1, carry);
        carry = _mm512_srli_epi64(d3, 26);
        d3 = _mm512_and_si512(d3, m26);
        d4 = _mm512_add_epi64(d4, carry);
        carry = _mm512_srli_epi64(d1, 26);
        d1 = _mm512_and_si512(d1, m26);
        d2 = _mm512_add_epi64(d2, carry);
        carry = _mm512_srli_epi64(d4, 26);
        d4 = _mm512_and_si512(d4, m26);
        d0 = _mm512_add_epi64(d0, _mm512_add_epi64(carry, _mm512_slli_epi64(carry, 2)));
        carry = _mm512_srli_epi64(d2, 26);
        h2 = _mm512_and_si512(d2, m26);
        d3 = _mm512_add_epi64(d3, carry);
        carry = _mm512_srli_epi64(d0, 26);
        h0 = _mm512_and_si512(d0, m26);
        h1 = _mm512_add_epi64(d1, carry);
        carry = _mm512_srli_epi64(d3, 26);
        h3 = _mm512_and_si512(d3, m26);
        h4 = _mm512_add_epi64(d4, carry);
    }

    d0 = _mm512_add_epi64(
        _mm512_add_epi64(_mm512_add_epi64(_mm512_mul_epu32(h0, r[0]), _mm512_mul_epu32(h1, s[4])),
                         _mm512_add_epi64(_mm512_mul_epu32(h2, s[3]), _mm512_mul_epu32(h3, s[2]))),
        _mm512_mul_epu32(h4, s[1]));
    d1 = _mm512_add_epi64(
        _mm512_add_epi64(_mm512_add_epi64(_mm512_mul_epu32(h0, r[1]), _mm512_mul_epu32(h1, r[0])),
                         _mm512_add_epi64(_mm512_mul_epu32(h2, s[4]), _mm512_mul_epu32(h3, s[3]))),
        _mm512_mul_epu32(h4, s[2]));
    d2 = _mm512_add_epi64(
        _mm512_add_epi64(_mm512_add_epi64(_mm512_mul_epu32(h0, r[2]), _mm512_mul_epu32(h1, r[1])),
                         _mm512_add_epi64(_mm512_mul_epu32(h2, r[0]), _mm512_mul_epu32(h3, s[4]))),
        _mm512_mul_epu32(h4, s[3]));
    d3 = _mm512_add_epi64(
        _mm512_add_epi64(_mm512_add_epi64(_mm512_mul_epu32(h0, r[3]), _mm512_mul_epu32(h1, r[2])),
                         _mm512_add_epi64(_mm512_mul_epu32(h2, r[1]), _mm512_mul_epu32(h3, r[0]))),
        _mm512_mul_epu32(h4, s[4]));
    d4 = _mm512_add_epi64(
        _mm512_add_epi64(_mm512_add_epi64(_mm512_mul_epu32(h0, r[4]), _mm512_mul_epu32(h1, r[3])),
                         _mm512_add_epi64(_mm512_mul_epu32(h2, r[2]), _mm512_mul_epu32(h3, r[1]))),
        _mm512_mul_epu32(h4, r[0]));
    e0 = (uint64_t)_mm512_reduce_add_epi64(d0);
    e1 = (uint64_t)_mm512_reduce_add_epi64(d1);
    e2 = (uint64_t)_mm512_reduce_add_epi64(d2);
    e3 = (uint64_t)_mm512_reduce_add_epi64(d3);
    e4 = (uint64_t)_mm512_reduce_add_epi64(d4);
    c = e0 >> 26;
    e1 += c;
    c = e1 >> 26;
    e2 += c;
    c = e2 >> 26;
    e3 += c;
    c = e3 >> 26;
    e4 += c;
    c = e4 >> 26;
    t = (e0 & POLY1305_M26) + c * 5u;
    ctx->h[0] = (uint32_t)t & POLY1305_M26;
    ctx->h[1] = ((uint32_t)e1 & POLY1305_M26) + (uint32_t)(t >> 26);
    ctx->h[2] = (uint32_t)e2 & POLY1305_M26;
    ctx->h[3] = (uint32_t)e3 & POLY1305_M26;
    ctx->h[4] = (uint32_t)e4 & POLY1305_M26;
    cc_clear(sizeof pw, pw);
    cc_clear(sizeof r, r);
    cc_clear(sizeof s, s);
    cc_clear(sizeof r8, r8);
    cc_clear(sizeof s8, s8);
}

#if defined(__x86_64__)

#define POLY1305_IFMA __attribute__((target("avx512f,avx512ifma")))
#define POLY1305_M44 0xfffffffffffULL
#define POLY1305_M42 0x3ffffffffffULL

static void poly1305_to44(uint64_t out[3], const uint32_t in[5])
{
    uint64_t t = (uint64_t)in[0] + ((uint64_t)in[1] << 26);

    out[0] = t & POLY1305_M44;
    t = (t >> 44) + ((uint64_t)in[2] << 8) + ((uint64_t)in[3] << 34);
    out[1] = t & POLY1305_M44;
    out[2] = (t >> 44) + ((uint64_t)in[4] << 16);
}

static void poly1305_from44(uint32_t h[5], uint64_t l0, uint64_t l1, uint64_t l2, uint64_t u0,
                            uint64_t u1, uint64_t u2)
{
    uint64_t g0, g1, g2, a0, a1, x;

    g0 = l0 & POLY1305_M44;
    x = l1 + (u0 << 8) + (l0 >> 44);
    g1 = x & POLY1305_M44;
    x = l2 + (u1 << 8) + (x >> 44);
    g2 = x & POLY1305_M42;
    x = g0 + ((x >> 42) + (u2 << 10)) * 5u;
    g0 = x & POLY1305_M44;
    x = g1 + (x >> 44);
    g1 = x & POLY1305_M44;
    x = g2 + (x >> 44);
    g2 = x & POLY1305_M42;
    a0 = (g0 & POLY1305_M26) + (x >> 42) * 5u;
    a1 = ((g0 >> 26) | (g1 << 18)) & POLY1305_M26;
    h[0] = (uint32_t)a0 & POLY1305_M26;
    h[1] = (uint32_t)(a1 + (a0 >> 26));
    h[2] = (uint32_t)(g1 >> 8) & POLY1305_M26;
    h[3] = (uint32_t)((g1 >> 34) | (g2 << 10)) & POLY1305_M26;
    h[4] = (uint32_t)(g2 >> 16);
}

#define POLY1305_IFMA_MUL(H0, H1, H2, R, S)                                                        \
    do {                                                                                           \
        l0 = _mm512_madd52lo_epu64(zero, (H0), (R)[0]);                                            \
        u0 = _mm512_madd52hi_epu64(zero, (H0), (R)[0]);                                            \
        l1 = _mm512_madd52lo_epu64(zero, (H0), (R)[1]);                                            \
        u1 = _mm512_madd52hi_epu64(zero, (H0), (R)[1]);                                            \
        l2 = _mm512_madd52lo_epu64(zero, (H0), (R)[2]);                                            \
        u2 = _mm512_madd52hi_epu64(zero, (H0), (R)[2]);                                            \
        l0 = _mm512_madd52lo_epu64(l0, (H1), (S)[2]);                                              \
        u0 = _mm512_madd52hi_epu64(u0, (H1), (S)[2]);                                              \
        l1 = _mm512_madd52lo_epu64(l1, (H1), (R)[0]);                                              \
        u1 = _mm512_madd52hi_epu64(u1, (H1), (R)[0]);                                              \
        l2 = _mm512_madd52lo_epu64(l2, (H1), (R)[1]);                                              \
        u2 = _mm512_madd52hi_epu64(u2, (H1), (R)[1]);                                              \
        l0 = _mm512_madd52lo_epu64(l0, (H2), (S)[1]);                                              \
        u0 = _mm512_madd52hi_epu64(u0, (H2), (S)[1]);                                              \
        l1 = _mm512_madd52lo_epu64(l1, (H2), (S)[2]);                                              \
        u1 = _mm512_madd52hi_epu64(u1, (H2), (S)[2]);                                              \
        l2 = _mm512_madd52lo_epu64(l2, (H2), (R)[0]);                                              \
        u2 = _mm512_madd52hi_epu64(u2, (H2), (R)[0]);                                              \
    } while (0)

#define POLY1305_IFMA_CARRY(H0, H1, H2)                                                            \
    do {                                                                                           \
        l1 = _mm512_add_epi64(l1, _mm512_slli_epi64(u0, 8));                                       \
        l2 = _mm512_add_epi64(l2, _mm512_slli_epi64(u1, 8));                                       \
        c = _mm512_srli_epi64(l0, 44);                                                             \
        (H0) = _mm512_and_si512(l0, m44);                                                          \
        l1 = _mm512_add_epi64(l1, c);                                                              \
        c = _mm512_srli_epi64(l1, 44);                                                             \
        (H1) = _mm512_and_si512(l1, m44);                                                          \
        l2 = _mm512_add_epi64(l2, c);                                                              \
        c = _mm512_add_epi64(_mm512_srli_epi64(l2, 42), _mm512_slli_epi64(u2, 10));                \
        (H2) = _mm512_and_si512(l2, m42);                                                          \
        (H0) = _mm512_add_epi64((H0), _mm512_add_epi64(c, _mm512_slli_epi64(c, 2)));               \
        c = _mm512_srli_epi64((H0), 44);                                                           \
        (H0) = _mm512_and_si512((H0), m44);                                                        \
        (H1) = _mm512_add_epi64((H1), c);                                                          \
    } while (0)

#define POLY1305_IFMA_LOAD(H0, H1, H2, P)                                                          \
    do {                                                                                           \
        const __m512i y0 = _mm512_loadu_si512((const void *)(P));                                  \
        const __m512i y1 = _mm512_loadu_si512((const void *)((P) + 64));                           \
        const __m512i lo = _mm512_permutex2var_epi64(y0, even, y1);                                \
        const __m512i hi = _mm512_permutex2var_epi64(y0, odd, y1);                                 \
                                                                                                   \
        (H0) = _mm512_add_epi64((H0), _mm512_and_si512(lo, m44));                                  \
        (H1) = _mm512_add_epi64((H1), _mm512_and_si512(_mm512_or_si512(_mm512_srli_epi64(lo, 44),  \
                                                                       _mm512_slli_epi64(hi, 20)), \
                                                       m44));                                      \
        (H2) = _mm512_add_epi64((H2), _mm512_or_si512(_mm512_srli_epi64(hi, 24), hibit));          \
    } while (0)

POLY1305_IFMA static __m512i poly1305_times20(__m512i v)
{
    return _mm512_add_epi64(_mm512_slli_epi64(v, 4), _mm512_slli_epi64(v, 2));
}

POLY1305_IFMA static void poly1305_blocks_ifma(struct ccpoly1305_ctx *ctx, const unsigned char *p,
                                               size_t pairs)
{
    const __m512i m44 = _mm512_set1_epi64((long long)POLY1305_M44);
    const __m512i m42 = _mm512_set1_epi64((long long)POLY1305_M42);
    const __m512i hibit = _mm512_set1_epi64((long long)1 << 40);
    const __m512i even = _mm512_set_epi64(14, 12, 10, 8, 6, 4, 2, 0);
    const __m512i odd = _mm512_set_epi64(15, 13, 11, 9, 7, 5, 3, 1);
    const __m512i zero = _mm512_setzero_si512();
    uint32_t pw[8][5];
    uint64_t q[8][3], g[3];
    __m512i near[3], near20[3], far[3], far20[3], step[3], step20[3];
    __m512i a0, a1, a2, b0, b1, b2, l0, l1, l2, u0, u1, u2, t0, t1, t2, t3, t4, t5, c;
    unsigned k;

    memcpy(pw[0], ctx->r, sizeof pw[0]);
    poly1305_mul(pw[1], pw[0], pw[0]);
    poly1305_mul(pw[2], pw[1], pw[0]);
    poly1305_mul(pw[3], pw[1], pw[1]);
    poly1305_mul(pw[4], pw[3], pw[0]);
    poly1305_mul(pw[5], pw[2], pw[2]);
    poly1305_mul(pw[6], pw[5], pw[0]);
    poly1305_mul(pw[7], pw[3], pw[3]);
    for (k = 0; k < 8; k++) {
        poly1305_to44(q[k], pw[k]);
    }
    for (k = 0; k < 3; k++) {
        near[k] = _mm512_set_epi64((long long)q[0][k], (long long)q[1][k], (long long)q[2][k],
                                   (long long)q[3][k], (long long)q[4][k], (long long)q[5][k],
                                   (long long)q[6][k], (long long)q[7][k]);
        near20[k] = poly1305_times20(near[k]);
        step[k] = _mm512_set1_epi64((long long)q[7][k]);
        step20[k] = poly1305_times20(step[k]);
    }
    POLY1305_IFMA_MUL(near[0], near[1], near[2], step, step20);
    POLY1305_IFMA_CARRY(far[0], far[1], far[2]);
    for (k = 0; k < 3; k++) {
        far20[k] = poly1305_times20(far[k]);
        step[k] = _mm512_broadcastq_epi64(_mm512_castsi512_si128(far[k]));
        step20[k] = poly1305_times20(step[k]);
    }
    poly1305_to44(g, ctx->h);
    a0 = _mm512_maskz_set1_epi64((__mmask8)1, (long long)g[0]);
    a1 = _mm512_maskz_set1_epi64((__mmask8)1, (long long)g[1]);
    a2 = _mm512_maskz_set1_epi64((__mmask8)1, (long long)g[2]);
    b0 = zero;
    b1 = zero;
    b2 = zero;

    for (;;) {
        POLY1305_IFMA_LOAD(a0, a1, a2, p);
        POLY1305_IFMA_LOAD(b0, b1, b2, p + 8 * CCPOLY1305_BLOCK_SIZE);
        p += 16 * CCPOLY1305_BLOCK_SIZE;
        if (--pairs == 0) {
            break;
        }
        POLY1305_IFMA_MUL(a0, a1, a2, step, step20);
        POLY1305_IFMA_CARRY(a0, a1, a2);
        POLY1305_IFMA_MUL(b0, b1, b2, step, step20);
        POLY1305_IFMA_CARRY(b0, b1, b2);
    }

    POLY1305_IFMA_MUL(a0, a1, a2, far, far20);
    t0 = l0;
    t1 = l1;
    t2 = l2;
    t3 = u0;
    t4 = u1;
    t5 = u2;
    POLY1305_IFMA_MUL(b0, b1, b2, near, near20);
    poly1305_from44(ctx->h, (uint64_t)_mm512_reduce_add_epi64(_mm512_add_epi64(l0, t0)),
                    (uint64_t)_mm512_reduce_add_epi64(_mm512_add_epi64(l1, t1)),
                    (uint64_t)_mm512_reduce_add_epi64(_mm512_add_epi64(l2, t2)),
                    (uint64_t)_mm512_reduce_add_epi64(_mm512_add_epi64(u0, t3)),
                    (uint64_t)_mm512_reduce_add_epi64(_mm512_add_epi64(u1, t4)),
                    (uint64_t)_mm512_reduce_add_epi64(_mm512_add_epi64(u2, t5)));
    cc_clear(sizeof pw, pw);
    cc_clear(sizeof q, q);
    cc_clear(sizeof g, g);
    cc_clear(sizeof near, near);
    cc_clear(sizeof near20, near20);
    cc_clear(sizeof far, far);
    cc_clear(sizeof far20, far20);
    cc_clear(sizeof step, step);
    cc_clear(sizeof step20, step20);
}

#endif

static void poly1305_update_avx2(struct ccpoly1305_ctx *ctx, size_t nbytes, const void *data)
{
    const unsigned char *p = (const unsigned char *)data;
    size_t groups;

    if (ctx->used != 0) {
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
        block(ctx, ctx->buf, 1u << 24);
        ctx->used = 0;
    }

    groups = nbytes / (8 * CCPOLY1305_BLOCK_SIZE);
#if defined(__x86_64__)
    if (groups >= 4 && cc_cpu_has(CC_CPU_AVX512F) && cc_cpu_has(CC_CPU_AVX512IFMA)) {
        poly1305_blocks_ifma(ctx, p, groups / 2);
        p += (groups / 2) * 16 * CCPOLY1305_BLOCK_SIZE;
        nbytes -= (groups / 2) * 16 * CCPOLY1305_BLOCK_SIZE;
        groups = nbytes / (8 * CCPOLY1305_BLOCK_SIZE);
    }
#endif
    if (groups != 0 && cc_cpu_has(CC_CPU_AVX512F)) {
        poly1305_blocks_avx512(ctx, p, groups);
        p += groups * 8 * CCPOLY1305_BLOCK_SIZE;
        nbytes -= groups * 8 * CCPOLY1305_BLOCK_SIZE;
    }
    groups = nbytes / (4 * CCPOLY1305_BLOCK_SIZE);
    if (groups != 0) {
        poly1305_blocks_avx2(ctx, p, groups);
        p += groups * 4 * CCPOLY1305_BLOCK_SIZE;
        nbytes -= groups * 4 * CCPOLY1305_BLOCK_SIZE;
    }
    while (nbytes >= CCPOLY1305_BLOCK_SIZE) {
        block(ctx, p, 1u << 24);
        p += CCPOLY1305_BLOCK_SIZE;
        nbytes -= CCPOLY1305_BLOCK_SIZE;
    }
    if (nbytes != 0) {
        memcpy(ctx->buf, p, nbytes);
        ctx->used = nbytes;
    }
}

#endif /* CCPOLY1305_X86_SIMD */

#if defined(__x86_64__) || defined(__i386__)
static void poly1305_update_avx2(struct ccpoly1305_ctx *ctx, size_t nbytes, const void *data);
#endif

void ccpoly1305_update(struct ccpoly1305_ctx *ctx, size_t nbytes, const void *data)
{
#if defined(__aarch64__)
    if (cc_cpu_has(CC_CPU_ARM_NEON)) {
        ccpoly1305_update_neon(ctx, nbytes, data);
        return;
    }
#endif
#if defined(__x86_64__) || defined(__i386__)
    if (poly1305_have_avx2()) {
        poly1305_update_avx2(ctx, nbytes, data);
        return;
    }
#endif
    const unsigned char *p = (const unsigned char *)data;

    while (nbytes > 0) {
        size_t take = CCPOLY1305_BLOCK_SIZE - ctx->used;

        if (take > nbytes) {
            take = nbytes;
        }
        memcpy(ctx->buf + ctx->used, p, take);
        ctx->used += take;
        p += take;
        nbytes -= take;
        if (ctx->used == CCPOLY1305_BLOCK_SIZE) {
            block(ctx, ctx->buf, 1u << 24);
            ctx->used = 0;
        }
    }
}

void ccpoly1305_finalize(struct ccpoly1305_ctx *ctx, void *tag)
{
    unsigned char *out = (unsigned char *)tag;
    uint32_t h0, h1, h2, h3, h4;
    uint32_t c;
    uint64_t f0, f1, f2, f3;

    if (ctx->used != 0) {
        ctx->buf[ctx->used] = 0x01;
        memset(ctx->buf + ctx->used + 1, 0, CCPOLY1305_BLOCK_SIZE - ctx->used - 1);
        block(ctx, ctx->buf, 0);
        ctx->used = 0;
    }

    /* Full carry. */
    h0 = ctx->h[0];
    h1 = ctx->h[1];
    h2 = ctx->h[2];
    h3 = ctx->h[3];
    h4 = ctx->h[4];
    c = h1 >> 26;
    h1 &= 0x3ffffffu;
    h2 += c;
    c = h2 >> 26;
    h2 &= 0x3ffffffu;
    h3 += c;
    c = h3 >> 26;
    h3 &= 0x3ffffffu;
    h4 += c;
    c = h4 >> 26;
    h4 &= 0x3ffffffu;
    h0 += c * 5;
    c = h0 >> 26;
    h0 &= 0x3ffffffu;
    h1 += c;

    /* Compute h + -p and keep it if it did not borrow (h >= 2^130-5). */
    {
        uint32_t g0 = h0 + 5;
        uint32_t g4;
        uint32_t mask;

        c = g0 >> 26;
        g0 &= 0x3ffffffu;
        {
            uint32_t g1 = h1 + c;
            uint32_t g2;
            uint32_t g3;

            c = g1 >> 26;
            g1 &= 0x3ffffffu;
            g2 = h2 + c;
            c = g2 >> 26;
            g2 &= 0x3ffffffu;
            g3 = h3 + c;
            c = g3 >> 26;
            g3 &= 0x3ffffffu;
            g4 = h4 + c - (1u << 26);

            mask = (g4 >> 31) - 1; /* all ones when g4 did not go negative */
            h0 = (h0 & ~mask) | (g0 & mask);
            h1 = (h1 & ~mask) | (g1 & mask);
            h2 = (h2 & ~mask) | (g2 & mask);
            h3 = (h3 & ~mask) | (g3 & mask);
            h4 = (h4 & ~mask) | (g4 & mask);
        }
    }

    /* Mask each 32-bit word before the carry: the bits above 32 belong to the
     * next word already through the shift, and counting them twice is what a
     * first version of this did. */
    f0 = (((uint64_t)h0 | ((uint64_t)h1 << 26)) & 0xffffffffULL) + ctx->pad[0];
    f1 = (((uint64_t)(h1 >> 6) | ((uint64_t)h2 << 20)) & 0xffffffffULL) + ctx->pad[1] + (f0 >> 32);
    f2 = (((uint64_t)(h2 >> 12) | ((uint64_t)h3 << 14)) & 0xffffffffULL) + ctx->pad[2] + (f1 >> 32);
    f3 = (((uint64_t)(h3 >> 18) | ((uint64_t)h4 << 8)) & 0xffffffffULL) + ctx->pad[3] + (f2 >> 32);

    {
        uint32_t w0 = (uint32_t)f0;
        uint32_t w1 = (uint32_t)f1;
        uint32_t w2 = (uint32_t)f2;
        uint32_t w3 = (uint32_t)f3;

        out[0] = (unsigned char)w0;
        out[1] = (unsigned char)(w0 >> 8);
        out[2] = (unsigned char)(w0 >> 16);
        out[3] = (unsigned char)(w0 >> 24);
        out[4] = (unsigned char)w1;
        out[5] = (unsigned char)(w1 >> 8);
        out[6] = (unsigned char)(w1 >> 16);
        out[7] = (unsigned char)(w1 >> 24);
        out[8] = (unsigned char)w2;
        out[9] = (unsigned char)(w2 >> 8);
        out[10] = (unsigned char)(w2 >> 16);
        out[11] = (unsigned char)(w2 >> 24);
        out[12] = (unsigned char)w3;
        out[13] = (unsigned char)(w3 >> 8);
        out[14] = (unsigned char)(w3 >> 16);
        out[15] = (unsigned char)(w3 >> 24);
    }

    /* The one-time key and the accumulator are key material. */
    cc_clear(sizeof(*ctx), ctx);
}
