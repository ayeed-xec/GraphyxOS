/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SHA-1's compression function on the SHA extensions (SHA-NI): four rounds per
 * `sha1rnds4`, `sha1msg1`/`sha1msg2` for the message schedule, and `sha1nexte`
 * to carry the E word from one group of four rounds to the next.
 *
 * The state lives in the layout the instructions expect, A in bits 127:96 down
 * to D in bits 31:0, and a group's message operand is {E+W0, W1, W2, W3} from
 * the high lane down, which a big-endian load with byte and word order both
 * reversed gives in one `pshufb`. The portable function in sha1.c stays the
 * definition of the algorithm; this one is only entered when the probe reports
 * the extension, and the digest suites compare it against the portable path.
 *
 * The unit sits next to `sha2_shani.c` rather than under `src/arch/`: the
 * digest suites link every file in `src/digest/` and nothing else, so a unit
 * in another directory would leave `ccsha1_compress_shani` undefined there.
 */

#include "../cpu/cc_cpu.h"
#include <corecrypto/ccdigest.h>

#if defined(__x86_64__) || defined(__i386__)

#include <immintrin.h>
#include <stdint.h>

#define SHA1_TARGET __attribute__((target("sha,sse4.1,ssse3")))

int ccsha1_have_shani(void)
{
    return cc_cpu_has(CC_CPU_SHA_NI) ? 1 : 0;
}

/*
 * A block word is big-endian; reversing all sixteen bytes both byte-swaps each
 * word and puts W0 in lane 3, so the register reads {W0, W1, W2, W3} from high
 * lane to low lane as sha1rnds4 wants its message operand.
 */
#define SHA1_LOAD(block, off, mask)                                                                \
    _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(const void *)((block) + (off))), (mask))

/*
 * One group of four rounds. `saved` is the state before the previous group:
 * sha1nexte takes A from there and adds rol(A, 30), which is the E word that
 * enters this group, to W0 in the high lane. The state is then saved for the
 * next group before sha1rnds4 consumes it.
 */
#define SHA1_ROUNDS(msg, kconst)                                                                   \
    do {                                                                                           \
        __m128i shani_wk = _mm_sha1nexte_epu32(saved, (msg));                                      \
        saved = abcd;                                                                              \
        abcd = _mm_sha1rnds4_epu32(abcd, shani_wk, (kconst));                                      \
    } while (0)

/*
 * W[n+16..n+19] = rol(W[n+13] ^ W[n+8] ^ W[n+2] ^ W[n], 1) in four vectors:
 * sha1msg1 builds the W[n]^W[n+2] half, the xor adds W[n+8], and sha1msg2 adds
 * W[n+13] and rotates. The register updated is the one the next group reads.
 */
#define SHA1_NEXT0() m0 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(m0, m1), m2), m3)
#define SHA1_NEXT1() m1 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(m1, m2), m3), m0)
#define SHA1_NEXT2() m2 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(m2, m3), m0), m1)
#define SHA1_NEXT3() m3 = _mm_sha1msg2_epu32(_mm_xor_si128(_mm_sha1msg1_epu32(m3, m0), m1), m2)

SHA1_TARGET void ccsha1_compress_shani(ccdigest_state_t vstate, size_t nblocks, const void *vdata)
{
    uint32_t *state = (uint32_t *)vstate;
    const unsigned char *data = (const unsigned char *)vdata;
    const __m128i mask = _mm_set_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    __m128i abcd;
    __m128i evec;

    if (nblocks == 0) {
        return;
    }

    abcd = _mm_loadu_si128((const __m128i *)(const void *)&state[0]);
    abcd = _mm_shuffle_epi32(abcd, 0x1B); /* [A,B,C,D] -> [D,C,B,A], A high */
    evec = _mm_set_epi32((int)state[4], 0, 0, 0);

    while (nblocks-- != 0) {
        const __m128i init = abcd;
        __m128i saved;
        __m128i m0, m1, m2, m3;
        __m128i wk;

        m0 = SHA1_LOAD(data, 0, mask);
        m1 = SHA1_LOAD(data, 16, mask);
        m2 = SHA1_LOAD(data, 32, mask);
        m3 = SHA1_LOAD(data, 48, mask);

        /* Rounds 0-3: the entering E is the state's own, not a rotated A. */
        saved = abcd;
        wk = _mm_add_epi32(m0, evec);
        abcd = _mm_sha1rnds4_epu32(abcd, wk, 0);

        /* Rounds 4-15, then one schedule step per group. */
        SHA1_ROUNDS(m1, 0);
        SHA1_ROUNDS(m2, 0);
        SHA1_ROUNDS(m3, 0);

        /* Rounds 16-19: K = 0x5a827999, f = choice. */
        SHA1_NEXT0();
        SHA1_ROUNDS(m0, 0);

        /* Rounds 20-39: K = 0x6ed9eba1, f = parity. */
        SHA1_NEXT1();
        SHA1_ROUNDS(m1, 1);
        SHA1_NEXT2();
        SHA1_ROUNDS(m2, 1);
        SHA1_NEXT3();
        SHA1_ROUNDS(m3, 1);
        SHA1_NEXT0();
        SHA1_ROUNDS(m0, 1);
        SHA1_NEXT1();
        SHA1_ROUNDS(m1, 1);

        /* Rounds 40-59: K = 0x8f1bbcdc, f = majority. */
        SHA1_NEXT2();
        SHA1_ROUNDS(m2, 2);
        SHA1_NEXT3();
        SHA1_ROUNDS(m3, 2);
        SHA1_NEXT0();
        SHA1_ROUNDS(m0, 2);
        SHA1_NEXT1();
        SHA1_ROUNDS(m1, 2);
        SHA1_NEXT2();
        SHA1_ROUNDS(m2, 2);

        /* Rounds 60-79: K = 0xca62c1d6, f = parity. */
        SHA1_NEXT3();
        SHA1_ROUNDS(m3, 3);
        SHA1_NEXT0();
        SHA1_ROUNDS(m0, 3);
        SHA1_NEXT1();
        SHA1_ROUNDS(m1, 3);
        SHA1_NEXT2();
        SHA1_ROUNDS(m2, 3);
        SHA1_NEXT3();
        SHA1_ROUNDS(m3, 3);

        abcd = _mm_add_epi32(abcd, init);
        /*
         * E after 80 rounds is rol(A at the start of round 76, 30), and
         * `saved` still holds that pre-group state; sha1nexte adds it to the
         * entering E in evec's high lane.
         */
        evec = _mm_sha1nexte_epu32(saved, evec);
        data += 64;
    }

    _mm_storeu_si128((__m128i *)(void *)&state[0], _mm_shuffle_epi32(abcd, 0x1B));
    state[4] = (uint32_t)_mm_extract_epi32(evec, 3);
}

#else /* !(__x86_64__ || __i386__) */

int ccsha1_have_shani(void)
{
    return 0;
}

#endif /* __x86_64__ || __i386__ */
