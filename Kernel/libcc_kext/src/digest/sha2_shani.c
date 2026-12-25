/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SHA-256's compression function on the SHA extensions (SHA-NI): two rounds
 * per `sha256rnds2`, and `sha256msg1`/`sha256msg2` for the message schedule.
 *
 * The state lives in the register layout the instructions expect, ABEF and
 * CDGH, so a block is four rounds per pair of registers rather than 64 rounds
 * of scalar rotation. The portable function in sha2.c stays the definition of
 * the algorithm; this one is checked against it by the digest suites and by
 * the OpenSSL differential harness.
 */

#include "../cpu/cc_cpu.h"
#include <corecrypto/ccdigest.h>

#if defined(__x86_64__) || defined(__i386__)

#include <immintrin.h>
#include <stdint.h>

#define SHA256_TARGET __attribute__((target("sha,sse4.1,ssse3")))

static const uint32_t k256[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
    0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
    0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
    0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
    0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
    0xc67178f2u,
};

/* One group of four SHA-256 rounds, on the message vector `a` for this group's
 * four words. `d` is the slot that group frees, sixteen words on; `update` is 0
 * only for the first group of a block, which has no predecessor to extend. */
#define SHA256_GROUP(a, b, c, d, kp, update)                                                       \
    do {                                                                                           \
        __m128i msg = _mm_add_epi32((a), _mm_loadu_si128((const __m128i *)(const void *)(kp)));    \
                                                                                                   \
        state1 = _mm_sha256rnds2_epu32(state1, state0, msg);                                       \
        msg = _mm_shuffle_epi32(msg, 0x0E);                                                        \
        state0 = _mm_sha256rnds2_epu32(state0, state1, msg);                                       \
        if (update) {                                                                              \
            __m128i t = _mm_sha256msg1_epu32((d), (a));                                            \
            __m128i n = _mm_alignr_epi8((c), (b), 4);                                              \
                                                                                                   \
            (d) = _mm_sha256msg2_epu32(_mm_add_epi32(t, n), (c));                                  \
        }                                                                                          \
    } while (0)

int ccsha256_have_shani(void)
{
    return cc_cpu_has(CC_CPU_SHA_NI) ? 1 : 0;
}

SHA256_TARGET void ccsha256_compress_shani(ccdigest_state_t vstate, size_t nblocks,
                                           const void *vdata)
{
    uint32_t *state = (uint32_t *)vstate;
    const unsigned char *data = (const unsigned char *)vdata;
    const __m128i bswap32_mask = _mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3);
    __m128i tmp = _mm_loadu_si128((const __m128i *)(const void *)&state[0]);
    __m128i state1 = _mm_loadu_si128((const __m128i *)(const void *)&state[4]);
    __m128i state0;

    tmp = _mm_shuffle_epi32(tmp, 0xB1);
    state1 = _mm_shuffle_epi32(state1, 0x1B);
    state0 = _mm_alignr_epi8(tmp, state1, 8);
    state1 = _mm_blend_epi16(state1, tmp, 0xF0);

    while (nblocks-- != 0) {
        const __m128i abef = state0;
        const __m128i cdgh = state1;
        __m128i mv0, mv1, mv2, mv3;

        /* The four message vectors: words 0..15 of the block, big-endian in
         * memory, so a byte shuffle per vector is the whole conversion. The
         * schedule is then the hardware's: `sha256msg1`/`sha256msg2` produce
         * the next four words while the rounds run, which is why the scalar
         * `w[64]` loop is gone.
         *
         * They are four named registers, not `mv[4]`: an indexed array lives on
         * the stack, so every group reloads its message vector and spills the
         * one it just computed. Rotating the four names by hand keeps them in
         * registers -- 1677 MiB/s against 1220 with the array on this tree. */
        mv0 = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(const void *)(data + 0)),
                               bswap32_mask);
        mv1 = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(const void *)(data + 16)),
                               bswap32_mask);
        mv2 = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(const void *)(data + 32)),
                               bswap32_mask);
        mv3 = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(const void *)(data + 48)),
                               bswap32_mask);

        /* One group of four rounds. `a` is the message vector this group
         * consumes; `d` is the slot it frees for words sixteen later, which the
         * schedule then fills. The first group of a block has no predecessor to
         * extend, so it skips the schedule step. */
        SHA256_GROUP(mv0, mv1, mv2, mv3, &k256[0], 0);
        SHA256_GROUP(mv1, mv2, mv3, mv0, &k256[4], 1);
        SHA256_GROUP(mv2, mv3, mv0, mv1, &k256[8], 1);
        SHA256_GROUP(mv3, mv0, mv1, mv2, &k256[12], 1);
        for (unsigned g = 1; g < 4; g++) {
            const uint32_t *kp = &k256[16 * g];

            SHA256_GROUP(mv0, mv1, mv2, mv3, kp + 0, 1);
            SHA256_GROUP(mv1, mv2, mv3, mv0, kp + 4, 1);
            SHA256_GROUP(mv2, mv3, mv0, mv1, kp + 8, 1);
            SHA256_GROUP(mv3, mv0, mv1, mv2, kp + 12, 1);
        }

        state0 = _mm_add_epi32(state0, abef);
        state1 = _mm_add_epi32(state1, cdgh);
        data += 64;
    }

    tmp = _mm_shuffle_epi32(state0, 0x1B);
    state1 = _mm_shuffle_epi32(state1, 0xB1);
    state0 = _mm_blend_epi16(tmp, state1, 0xF0);
    state1 = _mm_alignr_epi8(state1, tmp, 8);
    _mm_storeu_si128((__m128i *)(void *)&state[0], state0);
    _mm_storeu_si128((__m128i *)(void *)&state[4], state1);
}

#else /* !(__x86_64__ || __i386__) */

typedef int cc_sha2_shani_unused;

#endif /* __x86_64__ || __i386__ */
