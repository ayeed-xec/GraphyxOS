/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * GHASH (SP 800-38D section 6.4). A 128-bit block is two big-endian 64-bit
 * words. Multiplication follows the spec's algorithm 1 bit for bit: X is read
 * most significant bit first, V starts as Y and is shifted right, and the
 * reduction polynomial's low term 0xe1 (R = 11100001 || 0^120) is applied
 * whenever the shifted-out bit was one. The branch is replaced with an
 * arithmetic mask so the running time does not depend on key material.
 */

#include "ghash.h"
#include "../cpu/cc_cpu.h"

#if defined(__x86_64__) || defined(__i386__)
#define CCGHASH_X86 1
#include <tmmintrin.h>
#include <wmmintrin.h>
#endif

#if defined(__aarch64__)
#include "../cpu/cc_cpu.h"
void ccghash_pmull_blocks(const uint64_t h[2], uint64_t y[2], size_t nblocks,
                          const unsigned char *data);
#endif

#if defined(__riscv) && (__riscv_xlen == 64) && defined(__riscv_zvbc)
#include "../cpu/cc_cpu.h"
void ccghash_zvbc_blocks(const uint64_t h[2], uint64_t y[2], size_t nblocks,
                         const unsigned char *data);
#endif

static uint64_t load_be64(const unsigned char *p)
{
    return (uint64_t)p[0] << 56 | (uint64_t)p[1] << 48 | (uint64_t)p[2] << 40 |
           (uint64_t)p[3] << 32 | (uint64_t)p[4] << 24 | (uint64_t)p[5] << 16 |
           (uint64_t)p[6] << 8 | (uint64_t)p[7];
}

static void store_be64(unsigned char *p, uint64_t v)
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

static void gf_mul(uint64_t z[2], const uint64_t x[2], const uint64_t y[2])
{
    uint64_t zh = 0;
    uint64_t zl = 0;
    uint64_t vh = y[0];
    uint64_t vl = y[1];

    for (unsigned int i = 0; i < 128; i++) {
        uint64_t xi = (i < 64) ? (x[0] >> (63 - i)) : (x[1] >> (127 - i));
        uint64_t m = (uint64_t)0 - (xi & 1u);
        uint64_t carry;

        zh ^= vh & m;
        zl ^= vl & m;

        carry = (uint64_t)0 - (vl & 1u);
        vl = (vl >> 1) | (vh << 63);
        vh = (vh >> 1) ^ (0xe100000000000000ULL & carry);
    }

    z[0] = zh;
    z[1] = zl;
}

#ifdef CCGHASH_X86

#define CCGHASH_PCLMUL __attribute__((target("pclmul,ssse3,sse2")))

/*
 * The PCLMULQDQ path. Reversing the bits of a block makes bit i of the
 * integer the coefficient of x^i, and then GHASH is ordinary polynomial
 * multiplication modulo x^128 + x^7 + x^2 + x + 1: the spec's MSB-first bit
 * order and its 0xe1 shift constant are only that same multiplication written
 * with the bit order reversed. So the multiply is three carry-less products
 * (Karatsuba) and two more for the reduction, and the spec's bit-at-a-time
 * loop is used only where the CPU has no PCLMULQDQ.
 */

CCGHASH_PCLMUL static __m128i bitrev_bytes(__m128i v)
{
    const __m128i tbl = _mm_setr_epi8(0x0, 0x8, 0x4, 0xc, 0x2, 0xa, 0x6, 0xe, 0x1, 0x9, 0x5, 0xd,
                                      0x3, 0xb, 0x7, 0xf);
    const __m128i low = _mm_set1_epi8(0x0f);
    __m128i lo = _mm_shuffle_epi8(tbl, _mm_and_si128(v, low));
    __m128i hi = _mm_shuffle_epi8(tbl, _mm_and_si128(_mm_srli_epi16(v, 4), low));

    return _mm_or_si128(_mm_and_si128(_mm_slli_epi16(lo, 4), _mm_set1_epi8((char)0xf0)), hi);
}

CCGHASH_PCLMUL static __m128i gfmul_pclmul(__m128i a, __m128i b)
{
    const __m128i r = _mm_set_epi64x(0, 0x87);
    __m128i t0 = _mm_clmulepi64_si128(a, b, 0x00);
    __m128i t1 = _mm_clmulepi64_si128(a, b, 0x11);
    __m128i t2 = _mm_clmulepi64_si128(_mm_xor_si128(a, _mm_srli_si128(a, 8)),
                                      _mm_xor_si128(b, _mm_srli_si128(b, 8)), 0x00);
    __m128i mid = _mm_xor_si128(_mm_xor_si128(t2, t0), t1);
    __m128i lo = _mm_xor_si128(t0, _mm_slli_si128(mid, 8));
    __m128i hi = _mm_xor_si128(t1, _mm_srli_si128(mid, 8));
    __m128i u0 = _mm_clmulepi64_si128(hi, r, 0x00);
    __m128i u1 = _mm_clmulepi64_si128(_mm_srli_si128(hi, 8), r, 0x00);
    __m128i c = _mm_xor_si128(u0, _mm_slli_si128(u1, 8));
    __m128i red = _mm_clmulepi64_si128(_mm_srli_si128(u1, 8), r, 0x00);

    return _mm_xor_si128(_mm_xor_si128(lo, c), red);
}

static int ccghash_have_pclmul(void)
{
    return (cc_cpu_has(CC_CPU_CLMUL) && cc_cpu_has(CC_CPU_SSSE3)) ? 1 : 0;
}

/* Convert between the spec's two big-endian words and the polynomial domain. */
CCGHASH_PCLMUL static __m128i to_poly(const uint64_t w[2])
{
    unsigned char be[CCGHASH_BLOCK_SIZE];
    __m128i v;

    store_be64(be, w[0]);
    store_be64(be + 8, w[1]);
    v = _mm_loadu_si128((const __m128i *)(const void *)be);
    return bitrev_bytes(v);
}

CCGHASH_PCLMUL static void from_poly(const __m128i v, uint64_t w[2])
{
    unsigned char be[CCGHASH_BLOCK_SIZE];

    _mm_storeu_si128((__m128i *)(void *)be, bitrev_bytes(v));
    w[0] = load_be64(be);
    w[1] = load_be64(be + 8);
}

/* Eight accumulators, one per block position in a group of eight. The
 * serial fold below multiplies into one chain, so every block waits out the
 * multiply-and-reduce latency of the one before it; with eight independent
 * chains the same multiplies overlap and the dependency is one multiply per
 * eight blocks. The powers H^2..H^8 are computed once per call and the eight
 * chains are folded back together at the end with H^8..H^1.
 *
 * For blocks b1..b8 and accumulator y0 the serial result is
 *   y0*H^8 ^ b1*H^8 ^ b2*H^7 ^ ... ^ b8*H,
 * which is what the final fold reproduces. */
#define CCGHASH_FOLD 8

CCGHASH_PCLMUL static void ghash_blocks_pclmul(const uint64_t h[2], uint64_t y[2], size_t nblocks,
                                               const unsigned char *data)
{
    __m128i hv = to_poly(h);
    __m128i yv = to_poly(y);
    size_t i = 0;

    if (nblocks >= CCGHASH_FOLD) {
        __m128i hp[CCGHASH_FOLD + 1];
        __m128i acc[CCGHASH_FOLD];
        __m128i h8m = _mm_set_epi64x(0, 1);
        __m128i res;
        __m128i base;
        size_t groups = nblocks / CCGHASH_FOLD;
        size_t e = groups;

        hp[1] = hv;
        for (unsigned k = 2; k <= CCGHASH_FOLD; k++) {
            hp[k] = gfmul_pclmul(hp[k - 1], hv);
        }
        /* H^(8*groups), square and multiply: the running value folded in at the
         * end carries that weight, and it depends on how many groups there are. */
        base = hp[CCGHASH_FOLD];
        while (e != 0) {
            if ((e & 1) != 0) {
                h8m = gfmul_pclmul(h8m, base);
            }
            base = gfmul_pclmul(base, base);
            e >>= 1;
        }
        for (unsigned j = 0; j < CCGHASH_FOLD; j++) {
            acc[j] = _mm_setzero_si128();
        }
        for (; i + CCGHASH_FOLD <= nblocks; i += CCGHASH_FOLD) {
            for (unsigned j = 0; j < CCGHASH_FOLD; j++) {
                __m128i b = bitrev_bytes(_mm_loadu_si128(
                    (const __m128i *)(const void *)(data + (i + j) * CCGHASH_BLOCK_SIZE)));

                /* Multiply first, then add: after m groups accumulator j holds
                 * the sum of b_{8g+j} * H^(8(m-1-g)), which is what the fold
                 * below expects. */
                acc[j] = _mm_xor_si128(gfmul_pclmul(acc[j], hp[CCGHASH_FOLD]), b);
            }
        }
        res = _mm_setzero_si128();
        for (unsigned j = 0; j < CCGHASH_FOLD; j++) {
            res = _mm_xor_si128(res, gfmul_pclmul(acc[j], hp[CCGHASH_FOLD - j]));
        }
        yv = _mm_xor_si128(res, gfmul_pclmul(yv, h8m));
    }
    for (; i < nblocks; i++) {
        __m128i b = _mm_loadu_si128((const __m128i *)(const void *)(data + i * CCGHASH_BLOCK_SIZE));

        b = bitrev_bytes(b);
        yv = gfmul_pclmul(_mm_xor_si128(yv, b), hv);
    }
    from_poly(yv, y);
}

#endif /* CCGHASH_X86 */

void ccghash_init(uint64_t h[2], uint64_t y[2], const unsigned char hbytes[CCGHASH_BLOCK_SIZE])
{
    h[0] = load_be64(hbytes);
    h[1] = load_be64(hbytes + 8);
    ccghash_reset(y);
}

void ccghash_reset(uint64_t y[2])
{
    y[0] = 0;
    y[1] = 0;
}

void ccghash_block(const uint64_t h[2], uint64_t y[2],
                   const unsigned char block[CCGHASH_BLOCK_SIZE])
{
    ccghash_blocks(h, y, 1, block);
}

void ccghash_blocks_spec(const uint64_t h[2], uint64_t y[2], size_t nblocks,
                         const unsigned char *data)
{
    for (size_t i = 0; i < nblocks; i++) {
        uint64_t x[2];

        x[0] = y[0] ^ load_be64(data + i * CCGHASH_BLOCK_SIZE);
        x[1] = y[1] ^ load_be64(data + i * CCGHASH_BLOCK_SIZE + 8);
        gf_mul(y, x, h);
    }
}

void ccghash_blocks(const uint64_t h[2], uint64_t y[2], size_t nblocks, const unsigned char *data)
{
#ifdef CCGHASH_X86
    if (ccghash_have_pclmul()) {
        ghash_blocks_pclmul(h, y, nblocks, data);
        return;
    }
#endif
#if defined(__aarch64__)
    if (cc_cpu_has(CC_CPU_ARM_PMULL)) {
        ccghash_pmull_blocks(h, y, nblocks, data);
        return;
    }
#endif
#if defined(__riscv) && (__riscv_xlen == 64) && defined(__riscv_zvbc)
    if (cc_cpu_has(CC_CPU_ZVBC)) {
        ccghash_zvbc_blocks(h, y, nblocks, data);
        return;
    }
#endif
    ccghash_blocks_spec(h, y, nblocks, data);
}

void ccghash_pad_block(const uint64_t h[2], uint64_t y[2], size_t len, const unsigned char *data)
{
    unsigned char block[CCGHASH_BLOCK_SIZE] = {0};

    for (size_t i = 0; i < len; i++) {
        block[i] = data[i];
    }
    ccghash_block(h, y, block);
}

void ccghash_output(const uint64_t y[2], unsigned char out[CCGHASH_BLOCK_SIZE])
{
    store_be64(out, y[0]);
    store_be64(out + 8, y[1]);
}
