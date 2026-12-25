/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SHA-512's compression function on the ARMv8.2 SHA512 extensions: two rounds
 * per `sha512h`/`sha512h2` pair, with the state in the register layout those
 * instructions expect ({A,B}, {C,D}, {E,F}, {G,H}), and the message schedule on
 * `sha512su0`/`sha512su1` over the same eight two-word vectors.
 *
 * Each step consumes one K+W pair, computes the next two schedule words, and
 * runs two rounds, so the 40 steps cover all 80 rounds. Compiles to nothing
 * where the target has no SHA512 extensions; the seam decides when
 * `ccsha512_compress_ce()` may be selected.
 */

#include <corecrypto/ccdigest.h>

#if defined(__aarch64__)

#include <arm_neon.h>
#include <stdint.h>

#define SHA512_CE_TARGET __attribute__((target("arch=armv8.2-a+sha3")))

static const uint64_t k512[80] = {
    0x428a2f98d728ae22ull, 0x7137449123ef65cdull, 0xb5c0fbcfec4d3b2full, 0xe9b5dba58189dbbcull,
    0x3956c25bf348b538ull, 0x59f111f1b605d019ull, 0x923f82a4af194f9bull, 0xab1c5ed5da6d8118ull,
    0xd807aa98a3030242ull, 0x12835b0145706fbeull, 0x243185be4ee4b28cull, 0x550c7dc3d5ffb4e2ull,
    0x72be5d74f27b896full, 0x80deb1fe3b1696b1ull, 0x9bdc06a725c71235ull, 0xc19bf174cf692694ull,
    0xe49b69c19ef14ad2ull, 0xefbe4786384f25e3ull, 0x0fc19dc68b8cd5b5ull, 0x240ca1cc77ac9c65ull,
    0x2de92c6f592b0275ull, 0x4a7484aa6ea6e483ull, 0x5cb0a9dcbd41fbd4ull, 0x76f988da831153b5ull,
    0x983e5152ee66dfabull, 0xa831c66d2db43210ull, 0xb00327c898fb213full, 0xbf597fc7beef0ee4ull,
    0xc6e00bf33da88fc2ull, 0xd5a79147930aa725ull, 0x06ca6351e003826full, 0x142929670a0e6e70ull,
    0x27b70a8546d22ffcull, 0x2e1b21385c26c926ull, 0x4d2c6dfc5ac42aedull, 0x53380d139d95b3dfull,
    0x650a73548baf63deull, 0x766a0abb3c77b2a8ull, 0x81c2c92e47edaee6ull, 0x92722c851482353bull,
    0xa2bfe8a14cf10364ull, 0xa81a664bbc423001ull, 0xc24b8b70d0f89791ull, 0xc76c51a30654be30ull,
    0xd192e819d6ef5218ull, 0xd69906245565a910ull, 0xf40e35855771202aull, 0x106aa07032bbd1b8ull,
    0x19a4c116b8d2d0c8ull, 0x1e376c085141ab53ull, 0x2748774cdf8eeb99ull, 0x34b0bcb5e19b48a8ull,
    0x391c0cb3c5c95a63ull, 0x4ed8aa4ae3418acbull, 0x5b9cca4f7763e373ull, 0x682e6ff3d6b2b8a3ull,
    0x748f82ee5defb2fcull, 0x78a5636f43172f60ull, 0x84c87814a1f0ab72ull, 0x8cc702081a6439ecull,
    0x90befffa23631e28ull, 0xa4506cebde82bde9ull, 0xbef9a3f7b2c67915ull, 0xc67178f2e372532bull,
    0xca273eceea26619cull, 0xd186b8c721c0c207ull, 0xeada7dd6cde0eb1eull, 0xf57d4f7fee6ed178ull,
    0x06f067aa72176fbaull, 0x0a637dc5a2c898a6ull, 0x113f9804bef90daeull, 0x1b710b35131c471bull,
    0x28db77f523047d84ull, 0x32caab7b40c72493ull, 0x3c9ebe0a15c9bebcull, 0x431d67c49c100d4cull,
    0x4cc5d4becb3e42b6ull, 0x597f299cfc657e2aull, 0x5fcb6fab3ad6faecull, 0x6c44198c4a475817ull,
};

#define SHA512_STEP(AB, CD, EF, GH, M0, M1, M2, M3, M4, M5, M6, M7, i)                             \
    do {                                                                                           \
        const uint64x2_t kv = vaddq_u64(vld1q_u64(&k512[2 * (i)]), (M0));                          \
        const uint64x2_t wk = vextq_u64(kv, kv, 1);                                                \
        const uint64x2_t fg = vextq_u64((EF), (GH), 1);                                            \
        const uint64x2_t de = vextq_u64((CD), (EF), 1);                                            \
        uint64x2_t next;                                                                           \
        uint64x2_t old;                                                                            \
                                                                                                   \
        (M0) = vsha512su1q_u64(vsha512su0q_u64((M0), (M1)), (M7), vextq_u64((M4), (M5), 1));       \
        (GH) = vsha512hq_u64(vaddq_u64((GH), wk), fg, de);                                         \
        next = vaddq_u64((CD), (GH));                                                              \
        (GH) = vsha512h2q_u64((GH), (CD), (AB));                                                   \
        old = (AB);                                                                                \
        (AB) = (GH);                                                                               \
        (GH) = (EF);                                                                               \
        (EF) = next;                                                                               \
        (CD) = old;                                                                                \
    } while (0)

SHA512_CE_TARGET void ccsha512_compress_ce(ccdigest_state_t vstate, size_t nblocks,
                                           const void *vdata)
{
    uint64_t *state = (uint64_t *)vstate;
    const unsigned char *data = (const unsigned char *)vdata;
    uint64x2_t ab = vld1q_u64(&state[0]);
    uint64x2_t cd = vld1q_u64(&state[2]);
    uint64x2_t ef = vld1q_u64(&state[4]);
    uint64x2_t gh = vld1q_u64(&state[6]);

    while (nblocks-- != 0) {
        const uint64x2_t ab0 = ab, cd0 = cd, ef0 = ef, gh0 = gh;
        uint64x2_t m0 = vreinterpretq_u64_u8(vrev64q_u8(vld1q_u8(data + 0)));
        uint64x2_t m1 = vreinterpretq_u64_u8(vrev64q_u8(vld1q_u8(data + 16)));
        uint64x2_t m2 = vreinterpretq_u64_u8(vrev64q_u8(vld1q_u8(data + 32)));
        uint64x2_t m3 = vreinterpretq_u64_u8(vrev64q_u8(vld1q_u8(data + 48)));
        uint64x2_t m4 = vreinterpretq_u64_u8(vrev64q_u8(vld1q_u8(data + 64)));
        uint64x2_t m5 = vreinterpretq_u64_u8(vrev64q_u8(vld1q_u8(data + 80)));
        uint64x2_t m6 = vreinterpretq_u64_u8(vrev64q_u8(vld1q_u8(data + 96)));
        uint64x2_t m7 = vreinterpretq_u64_u8(vrev64q_u8(vld1q_u8(data + 112)));

        SHA512_STEP(ab, cd, ef, gh, m0, m1, m2, m3, m4, m5, m6, m7, 0);
        SHA512_STEP(ab, cd, ef, gh, m1, m2, m3, m4, m5, m6, m7, m0, 1);
        SHA512_STEP(ab, cd, ef, gh, m2, m3, m4, m5, m6, m7, m0, m1, 2);
        SHA512_STEP(ab, cd, ef, gh, m3, m4, m5, m6, m7, m0, m1, m2, 3);
        SHA512_STEP(ab, cd, ef, gh, m4, m5, m6, m7, m0, m1, m2, m3, 4);
        SHA512_STEP(ab, cd, ef, gh, m5, m6, m7, m0, m1, m2, m3, m4, 5);
        SHA512_STEP(ab, cd, ef, gh, m6, m7, m0, m1, m2, m3, m4, m5, 6);
        SHA512_STEP(ab, cd, ef, gh, m7, m0, m1, m2, m3, m4, m5, m6, 7);
        SHA512_STEP(ab, cd, ef, gh, m0, m1, m2, m3, m4, m5, m6, m7, 8);
        SHA512_STEP(ab, cd, ef, gh, m1, m2, m3, m4, m5, m6, m7, m0, 9);
        SHA512_STEP(ab, cd, ef, gh, m2, m3, m4, m5, m6, m7, m0, m1, 10);
        SHA512_STEP(ab, cd, ef, gh, m3, m4, m5, m6, m7, m0, m1, m2, 11);
        SHA512_STEP(ab, cd, ef, gh, m4, m5, m6, m7, m0, m1, m2, m3, 12);
        SHA512_STEP(ab, cd, ef, gh, m5, m6, m7, m0, m1, m2, m3, m4, 13);
        SHA512_STEP(ab, cd, ef, gh, m6, m7, m0, m1, m2, m3, m4, m5, 14);
        SHA512_STEP(ab, cd, ef, gh, m7, m0, m1, m2, m3, m4, m5, m6, 15);
        SHA512_STEP(ab, cd, ef, gh, m0, m1, m2, m3, m4, m5, m6, m7, 16);
        SHA512_STEP(ab, cd, ef, gh, m1, m2, m3, m4, m5, m6, m7, m0, 17);
        SHA512_STEP(ab, cd, ef, gh, m2, m3, m4, m5, m6, m7, m0, m1, 18);
        SHA512_STEP(ab, cd, ef, gh, m3, m4, m5, m6, m7, m0, m1, m2, 19);
        SHA512_STEP(ab, cd, ef, gh, m4, m5, m6, m7, m0, m1, m2, m3, 20);
        SHA512_STEP(ab, cd, ef, gh, m5, m6, m7, m0, m1, m2, m3, m4, 21);
        SHA512_STEP(ab, cd, ef, gh, m6, m7, m0, m1, m2, m3, m4, m5, 22);
        SHA512_STEP(ab, cd, ef, gh, m7, m0, m1, m2, m3, m4, m5, m6, 23);
        SHA512_STEP(ab, cd, ef, gh, m0, m1, m2, m3, m4, m5, m6, m7, 24);
        SHA512_STEP(ab, cd, ef, gh, m1, m2, m3, m4, m5, m6, m7, m0, 25);
        SHA512_STEP(ab, cd, ef, gh, m2, m3, m4, m5, m6, m7, m0, m1, 26);
        SHA512_STEP(ab, cd, ef, gh, m3, m4, m5, m6, m7, m0, m1, m2, 27);
        SHA512_STEP(ab, cd, ef, gh, m4, m5, m6, m7, m0, m1, m2, m3, 28);
        SHA512_STEP(ab, cd, ef, gh, m5, m6, m7, m0, m1, m2, m3, m4, 29);
        SHA512_STEP(ab, cd, ef, gh, m6, m7, m0, m1, m2, m3, m4, m5, 30);
        SHA512_STEP(ab, cd, ef, gh, m7, m0, m1, m2, m3, m4, m5, m6, 31);
        SHA512_STEP(ab, cd, ef, gh, m0, m1, m2, m3, m4, m5, m6, m7, 32);
        SHA512_STEP(ab, cd, ef, gh, m1, m2, m3, m4, m5, m6, m7, m0, 33);
        SHA512_STEP(ab, cd, ef, gh, m2, m3, m4, m5, m6, m7, m0, m1, 34);
        SHA512_STEP(ab, cd, ef, gh, m3, m4, m5, m6, m7, m0, m1, m2, 35);
        SHA512_STEP(ab, cd, ef, gh, m4, m5, m6, m7, m0, m1, m2, m3, 36);
        SHA512_STEP(ab, cd, ef, gh, m5, m6, m7, m0, m1, m2, m3, m4, 37);
        SHA512_STEP(ab, cd, ef, gh, m6, m7, m0, m1, m2, m3, m4, m5, 38);
        SHA512_STEP(ab, cd, ef, gh, m7, m0, m1, m2, m3, m4, m5, m6, 39);

        ab = vaddq_u64(ab, ab0);
        cd = vaddq_u64(cd, cd0);
        ef = vaddq_u64(ef, ef0);
        gh = vaddq_u64(gh, gh0);
        data += 128;
    }

    vst1q_u64(&state[0], ab);
    vst1q_u64(&state[2], cd);
    vst1q_u64(&state[4], ef);
    vst1q_u64(&state[6], gh);
}

#else /* !__aarch64__ */

typedef int cc_sha512_ce_unused;

#endif /* __aarch64__ */
