/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The AES-NI fused GCM batch.
 *
 * `aes_vaes.c` folds a whole run of blocks through VAES and VPCLMULQDQ on the
 * CPUs that have the 256-bit forms. A CPU can have AES-NI and PCLMULQDQ
 * without them (the older Intel parts and the x86 CI runners), and those
 * otherwise fall back to the mode's own CTR pass plus GHASH pass, two walks
 * over the buffer whose combined cost is about three times the fused fold's.
 *
 * One pass, eight blocks at a time. The eight counter blocks are encrypted
 * with AESENC in parallel, XORed with the data, and the ciphertext blocks are
 * folded into the GHASH accumulator with the powers H^8..H^1. The eight
 * carry-less products are summed unreduced in three accumulators (lo, mid, hi)
 * and reduced once, so the serial GHASH chain is one reduction per eight
 * blocks instead of one per block; that is what keeps GHASH off the critical
 * path of the AES stream. NIST SP 800-38D section 7.1 is the mode; the fold
 * is the reflected-domain Karatsuba of the portable GHASH, grouped as in
 * `aes_vaes.c` so both kernels reduce the same way.
 *
 * Same contract as `ccaes_vaes256_gcm_blocks`: `h` and `y` are the big-endian
 * GHASH words; `counter` is the last-used counter block on entry, the kernel
 * consumes the counters c+1..c+nblocks, writes the keystream block of the last
 * one, advances the counter, and returns -1 (the mode then runs its own loop)
 * for fewer than eight blocks or a run that would leave the low 32 bits.
 *
 * Everything is AESENC, PCLMULQDQ and PSHUFB on fixed lanes: no branch and no
 * index depends on data or key. The round keys and the H powers are wiped on
 * exit; the block states live only in vector registers, which the ABI makes
 * the caller's to consider clobbered.
 */

#include <corecrypto/ccaes.h>

#if defined(__x86_64__) || defined(__i386__)

#include <corecrypto/ccmem.h>
#include <tmmintrin.h>
#include <wmmintrin.h>

#include "../../modes/aes_priv.h"

#define CC_GCM_NI __attribute__((target("aes,pclmul,ssse3")))

#define CC_GCM_NI_ROUND_KEYS 15

CC_GCM_NI static __m128i swap128(__m128i v)
{
    const __m128i idx = _mm_setr_epi8(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);

    return _mm_shuffle_epi8(v, idx);
}

/* The GHASH value as the mode keeps it (two big-endian words) read as the
 * low/high halves of a 128-bit polynomial, the same mapping `aes_vaes.c`
 * uses. */
CC_GCM_NI static __m128i words_to_poly(const uint64_t w[2])
{
    return _mm_set_epi64x((long long)w[0], (long long)w[1]);
}

CC_GCM_NI static void poly_to_words(__m128i v, uint64_t w[2])
{
    uint64_t t[2];

    _mm_storeu_si128((__m128i *)(void *)t, v);
    w[0] = t[1];
    w[1] = t[0];
}

/* Multiplication by x in GF(2^128) modulo x^128 + x^7 + x^2 + x + 1, with the
 * constant folded into the high half. */
CC_GCM_NI static __m128i twist(__m128i h)
{
    const __m128i poly = _mm_set_epi64x((long long)0xc200000000000000ULL, 1);
    const __m128i carry = _mm_srai_epi32(_mm_shuffle_epi32(h, 0xff), 31);
    const __m128i up = _mm_or_si128(_mm_slli_epi64(h, 1), _mm_slli_si128(_mm_srli_epi64(h, 63), 8));

    return _mm_xor_si128(up, _mm_and_si128(carry, poly));
}

/* Reduce a 256-bit product (lo, hi) modulo x^128 + x^7 + x^2 + x + 1 in the
 * reflected domain (SP 800-38D section 6.3; Gueron and Kounavis, "Intel
 * Carry-Less Multiplication Instruction and its Usage for Computing the
 * GCM Mode"). */
CC_GCM_NI static __m128i reduce128(__m128i lo, __m128i hi)
{
    const __m128i c = _mm_set_epi64x(0, (long long)0xc200000000000000ULL);
    __m128i x = _mm_clmulepi64_si128(lo, c, 0x00);
    __m128i v = _mm_xor_si128(_mm_shuffle_epi32(x, 0x4e), lo);
    __m128i f = _mm_clmulepi64_si128(v, c, 0x01);

    return _mm_xor_si128(_mm_xor_si128(hi, v), f);
}

/* One GF(2^128) product, used for the H powers and the short tail. */
CC_GCM_NI static __m128i mul128(__m128i a, __m128i b)
{
    __m128i t0 = _mm_clmulepi64_si128(a, b, 0x00);
    __m128i t1 = _mm_clmulepi64_si128(a, b, 0x11);
    __m128i ax = _mm_xor_si128(a, _mm_srli_si128(a, 8));
    __m128i bx = _mm_xor_si128(b, _mm_srli_si128(b, 8));
    __m128i t2 = _mm_clmulepi64_si128(ax, bx, 0x00);
    __m128i mid = _mm_xor_si128(_mm_xor_si128(t2, t0), t1);

    return reduce128(_mm_xor_si128(t0, _mm_slli_si128(mid, 8)),
                     _mm_xor_si128(t1, _mm_srli_si128(mid, 8)));
}

/* The portable schedule keeps each round-key word big-endian (b0 in the top
 * byte); AESENC wants the sixteen bytes in place order, so each word is
 * swapped on the way in, exactly as `aes_ni.c` and `aes_vaes.c` do it. */
CC_GCM_NI static __m128i load_key(const struct ccaes_key *key, unsigned round)
{
    const __m128i flip = _mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3);

    return _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(const void *)(key->rk + 4 * round)),
                            flip);
}

CC_GCM_NI static __m128i encrypt_one(__m128i x, const __m128i *rk, unsigned rounds)
{
    x = _mm_xor_si128(x, rk[0]);
    for (unsigned r = 1; r < rounds; r++) {
        x = _mm_aesenc_si128(x, rk[r]);
    }
    return _mm_aesenclast_si128(x, rk[rounds]);
}

static uint32_t counter_low(const unsigned char *counter)
{
    return ((uint32_t)counter[12] << 24) | ((uint32_t)counter[13] << 16) |
           ((uint32_t)counter[14] << 8) | (uint32_t)counter[15];
}

static void set_counter(unsigned char *counter, uint32_t c)
{
    counter[12] = (unsigned char)(c >> 24);
    counter[13] = (unsigned char)(c >> 16);
    counter[14] = (unsigned char)(c >> 8);
    counter[15] = (unsigned char)c;
}

/* One data block through the keystream and into the fold input: on decrypt
 * the ciphertext is the input (`gsrc` is `src`), on encrypt the output just
 * stored (`gsrc` is `dst`). The input is read before the store, so `in ==
 * out` is safe, and `gsrc` is chosen once per call so no block branches. */
#define CC_GCM_NI_STREAM(k)                                                                     \
    do {                                                                                        \
        const __m128i d = _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * (i + (k)))); \
        const __m128i x = _mm_xor_si128(d, ks[k]);                                              \
                                                                                                \
        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * (i + (k))), x);                         \
        b = swap128(_mm_loadu_si128((const __m128i *)(const void *)(gsrc + 16 * (i + (k)))));   \
    } while (0)

/* One block's three carry-less products into the unreduced sums. */
#define CC_GCM_NI_ABSORB(k)                                                                     \
    do {                                                                                        \
        CC_GCM_NI_STREAM(k);                                                                    \
        lo = _mm_xor_si128(lo, _mm_clmulepi64_si128(b, hp[k], 0x00));                           \
        hi = _mm_xor_si128(hi, _mm_clmulepi64_si128(b, hp[k], 0x11));                           \
        mid = _mm_xor_si128(mid,                                                                \
                            _mm_clmulepi64_si128(                                               \
                                _mm_xor_si128(b, _mm_srli_si128(b, 8)), hk[k], 0x00));          \
    } while (0)

CC_GCM_NI int ccaes_ni_gcm_blocks(const struct ccaes_key *key, const uint64_t h[2], uint64_t y[2],
                                   unsigned char *counter, size_t nblocks, const void *in,
                                   void *out, int decrypt, unsigned char *keystream)
{
    const __m128i swap = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    const __m128i one = _mm_setr_epi32(0, 0, 0, 1);
    const unsigned char *src = in;
    unsigned char *dst = out;
    const unsigned char *gsrc = decrypt ? src : (const unsigned char *)out;
    const unsigned rounds = key->rounds;
    const uint32_t c = counter_low(counter);
    __m128i rk[CC_GCM_NI_ROUND_KEYS];
    __m128i hn[8], hp[8], hk[8];
    __m128i hx, yv, first, ctr, last = _mm_setzero_si128();
    size_t i = 0;

    if (nblocks < 8 || (uint64_t)c + (uint64_t)nblocks > 0xffffffffULL) {
        return -1;
    }
    for (unsigned r = 0; r <= rounds; r++) {
        rk[r] = load_key(key, r);
    }
    hx = twist(words_to_poly(h));
    yv = words_to_poly(y);
    hn[0] = hx;
    for (unsigned k = 1; k < 8; k++) {
        hn[k] = mul128(hn[k - 1], hx);
    }
    for (unsigned k = 0; k < 8; k++) {
        hp[k] = hn[7 - k];
        hk[k] = _mm_xor_si128(hp[k], _mm_srli_si128(hp[k], 8));
    }
    memcpy(&first, counter, sizeof first);
    ctr = _mm_shuffle_epi8(first, swap);

    for (; i + 8 <= nblocks; i += 8) {
        __m128i ks[8];
        __m128i lo, hi, mid, b;

        ctr = _mm_add_epi32(ctr, one);
        ks[0] = _mm_xor_si128(_mm_shuffle_epi8(ctr, swap), rk[0]);
        ctr = _mm_add_epi32(ctr, one);
        ks[1] = _mm_xor_si128(_mm_shuffle_epi8(ctr, swap), rk[0]);
        ctr = _mm_add_epi32(ctr, one);
        ks[2] = _mm_xor_si128(_mm_shuffle_epi8(ctr, swap), rk[0]);
        ctr = _mm_add_epi32(ctr, one);
        ks[3] = _mm_xor_si128(_mm_shuffle_epi8(ctr, swap), rk[0]);
        ctr = _mm_add_epi32(ctr, one);
        ks[4] = _mm_xor_si128(_mm_shuffle_epi8(ctr, swap), rk[0]);
        ctr = _mm_add_epi32(ctr, one);
        ks[5] = _mm_xor_si128(_mm_shuffle_epi8(ctr, swap), rk[0]);
        ctr = _mm_add_epi32(ctr, one);
        ks[6] = _mm_xor_si128(_mm_shuffle_epi8(ctr, swap), rk[0]);
        ctr = _mm_add_epi32(ctr, one);
        ks[7] = _mm_xor_si128(_mm_shuffle_epi8(ctr, swap), rk[0]);

        for (unsigned r = 1; r < rounds; r++) {
            const __m128i k = rk[r];

            ks[0] = _mm_aesenc_si128(ks[0], k);
            ks[1] = _mm_aesenc_si128(ks[1], k);
            ks[2] = _mm_aesenc_si128(ks[2], k);
            ks[3] = _mm_aesenc_si128(ks[3], k);
            ks[4] = _mm_aesenc_si128(ks[4], k);
            ks[5] = _mm_aesenc_si128(ks[5], k);
            ks[6] = _mm_aesenc_si128(ks[6], k);
            ks[7] = _mm_aesenc_si128(ks[7], k);
        }
        {
            const __m128i k = rk[rounds];

            ks[0] = _mm_aesenclast_si128(ks[0], k);
            ks[1] = _mm_aesenclast_si128(ks[1], k);
            ks[2] = _mm_aesenclast_si128(ks[2], k);
            ks[3] = _mm_aesenclast_si128(ks[3], k);
            ks[4] = _mm_aesenclast_si128(ks[4], k);
            ks[5] = _mm_aesenclast_si128(ks[5], k);
            ks[6] = _mm_aesenclast_si128(ks[6], k);
            ks[7] = _mm_aesenclast_si128(ks[7], k);
        }
        /* Each block is folded in as soon as its keystream is consumed, so
         * the eight block values never have to be live together. The
         * accumulator belongs in the H^8 lane, which is the first block of
         * the group. */
        last = ks[7];
        CC_GCM_NI_STREAM(0);
        b = _mm_xor_si128(b, yv);
        lo = _mm_clmulepi64_si128(b, hp[0], 0x00);
        hi = _mm_clmulepi64_si128(b, hp[0], 0x11);
        mid = _mm_clmulepi64_si128(_mm_xor_si128(b, _mm_srli_si128(b, 8)), hk[0], 0x00);
        CC_GCM_NI_ABSORB(1);
        CC_GCM_NI_ABSORB(2);
        CC_GCM_NI_ABSORB(3);
        CC_GCM_NI_ABSORB(4);
        CC_GCM_NI_ABSORB(5);
        CC_GCM_NI_ABSORB(6);
        CC_GCM_NI_ABSORB(7);
        mid = _mm_xor_si128(mid, _mm_xor_si128(lo, hi));
        lo = _mm_xor_si128(lo, _mm_slli_si128(mid, 8));
        hi = _mm_xor_si128(hi, _mm_srli_si128(mid, 8));
        yv = reduce128(lo, hi);
    }
    for (; i < nblocks; i++) {
        unsigned char block[16];
        __m128i data, ct;

        memcpy(block, counter, sizeof block);
        set_counter(block, c + 1 + (uint32_t)i);
        memcpy(&last, block, sizeof last);
        last = encrypt_one(last, rk, rounds);
        data = _mm_loadu_si128((const __m128i *)(const void *)(src + 16 * i));
        ct = _mm_xor_si128(data, last);
        _mm_storeu_si128((__m128i *)(void *)(dst + 16 * i), ct);
        yv = mul128(_mm_xor_si128(yv, swap128(decrypt ? data : ct)), hx);
    }
    memcpy(keystream, &last, sizeof last);
    poly_to_words(yv, y);
    set_counter(counter, c + (uint32_t)nblocks);
    cc_clear(sizeof(rk), rk);
    cc_clear(sizeof(hn), hn);
    cc_clear(sizeof(hp), hp);
    cc_clear(sizeof(hk), hk);
    return 0;
}

#undef CC_GCM_NI_STREAM
#undef CC_GCM_NI_ABSORB

#endif /* __x86_64__ || __i386__ */
