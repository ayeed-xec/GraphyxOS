/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* SHA-256, SHA-384 and SHA-512 (FIPS 180-4). */

#include <corecrypto/ccasn1.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha2.h>
#include <stdint.h>

#include "pad.h"

#define ROR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
#define ROR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))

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

static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint64_t be64(const unsigned char *p)
{
    return (uint64_t)be32(p) << 32 | be32(p + 4);
}

#if defined(__x86_64__) || defined(__i386__)
int ccsha256_have_shani(void);
void ccsha256_compress_shani(ccdigest_state_t state, size_t nblocks, const void *data);
#endif

#if defined(__aarch64__)
#include "../cpu/cc_cpu.h"
void ccsha256_compress_ce(ccdigest_state_t state, size_t nblocks, const void *data);
void ccsha512_compress_ce(ccdigest_state_t state, size_t nblocks, const void *data);
#endif

#if defined(__riscv) && (__riscv_xlen == 64) && defined(__riscv_zknh)
#include "../cpu/cc_cpu.h"
void ccsha256_compress_zknh(ccdigest_state_t state, size_t nblocks, const void *data);
#endif

/*
 * The round is written so that eight rounds in a row rename their working
 * variables instead of moving them: the old eight-move tail (hh = g; g = f;
 * ...) serialised the register file and cost about a quarter of the scalar
 * throughput against an unrolled reference.
 */
#define CC_CH(x, y, z) ((z) ^ ((x) & ((y) ^ (z))))
#define CC_MAJ(x, y, z) (((x) & (y)) | ((z) & ((x) | (y))))
#define SHA256_S0(x) (ROR32((x), 7) ^ ROR32((x), 18) ^ ((x) >> 3))
#define SHA256_S1(x) (ROR32((x), 17) ^ ROR32((x), 19) ^ ((x) >> 10))
#define SHA256_E0(x) (ROR32((x), 2) ^ ROR32((x), 13) ^ ROR32((x), 22))
#define SHA256_E1(x) (ROR32((x), 6) ^ ROR32((x), 11) ^ ROR32((x), 25))

#define SHA256_RND(a, b, c, d, e, f, g, h, i)                                                      \
    do {                                                                                           \
        uint32_t t1_ = (h) + SHA256_E1(e) + CC_CH(e, f, g) + k256[i] + w[i];                       \
        uint32_t t2_ = SHA256_E0(a) + CC_MAJ(a, b, c);                                             \
        (d) += t1_;                                                                                \
        (h) = t1_ + t2_;                                                                           \
    } while (0)

void ccsha256_compress_portable(ccdigest_state_t state, size_t nblocks, const void *data)
{
    uint32_t h[8];
    const unsigned char *p = (const unsigned char *)data;

    memcpy(h, state, sizeof(h));
    for (size_t block = 0; block < nblocks; block++, p += 64) {
        uint32_t w[64], a, b, c, d, e, f, g, hh;

        for (int i = 0; i < 16; i++) {
            w[i] = be32(p + 4 * i);
        }
        for (int i = 16; i < 64; i++) {
            w[i] = w[i - 16] + SHA256_S0(w[i - 15]) + w[i - 7] + SHA256_S1(w[i - 2]);
        }
        a = h[0];
        b = h[1];
        c = h[2];
        d = h[3];
        e = h[4];
        f = h[5];
        g = h[6];
        hh = h[7];
        for (int i = 0; i < 64; i += 8) {
            SHA256_RND(a, b, c, d, e, f, g, hh, i + 0);
            SHA256_RND(hh, a, b, c, d, e, f, g, i + 1);
            SHA256_RND(g, hh, a, b, c, d, e, f, i + 2);
            SHA256_RND(f, g, hh, a, b, c, d, e, i + 3);
            SHA256_RND(e, f, g, hh, a, b, c, d, i + 4);
            SHA256_RND(d, e, f, g, hh, a, b, c, i + 5);
            SHA256_RND(c, d, e, f, g, hh, a, b, i + 6);
            SHA256_RND(b, c, d, e, f, g, hh, a, i + 7);
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += hh;
    }
    memcpy(state, h, sizeof(h));
}

static void sha256_compress(ccdigest_state_t state, size_t nblocks, const void *data)
{
#if defined(__x86_64__) || defined(__i386__)
    if (ccsha256_have_shani()) {
        ccsha256_compress_shani(state, nblocks, data);
        return;
    }
#endif
#if defined(__aarch64__)
    if (cc_cpu_has(CC_CPU_ARM_SHA2)) {
        ccsha256_compress_ce(state, nblocks, data);
        return;
    }
#endif
#if defined(__riscv) && (__riscv_xlen == 64) && defined(__riscv_zknh)
    if (cc_cpu_has(CC_CPU_ZKNH)) {
        ccsha256_compress_zknh(state, nblocks, data);
        return;
    }
#endif
    ccsha256_compress_portable(state, nblocks, data);
}

#define SHA512_S0(x) (ROR64((x), 1) ^ ROR64((x), 8) ^ ((x) >> 7))
#define SHA512_S1(x) (ROR64((x), 19) ^ ROR64((x), 61) ^ ((x) >> 6))
#define SHA512_E0(x) (ROR64((x), 28) ^ ROR64((x), 34) ^ ROR64((x), 39))
#define SHA512_E1(x) (ROR64((x), 14) ^ ROR64((x), 18) ^ ROR64((x), 41))

#define SHA512_RND(a, b, c, d, e, f, g, h, i)                                                      \
    do {                                                                                           \
        uint64_t t1_ = (h) + SHA512_E1(e) + CC_CH(e, f, g) + k512[i] + w[i];                       \
        uint64_t t2_ = SHA512_E0(a) + CC_MAJ(a, b, c);                                             \
        (d) += t1_;                                                                                \
        (h) = t1_ + t2_;                                                                           \
    } while (0)

void ccsha512_compress_portable(ccdigest_state_t state, size_t nblocks, const void *data)
{
    uint64_t h[8];
    const unsigned char *p = (const unsigned char *)data;

    memcpy(h, state, sizeof(h));
    for (size_t block = 0; block < nblocks; block++, p += 128) {
        uint64_t w[80], a, b, c, d, e, f, g, hh;

        for (int i = 0; i < 16; i++) {
            w[i] = be64(p + 8 * i);
        }
        for (int i = 16; i < 80; i++) {
            w[i] = w[i - 16] + SHA512_S0(w[i - 15]) + w[i - 7] + SHA512_S1(w[i - 2]);
        }
        a = h[0];
        b = h[1];
        c = h[2];
        d = h[3];
        e = h[4];
        f = h[5];
        g = h[6];
        hh = h[7];
        for (int i = 0; i < 80; i += 8) {
            SHA512_RND(a, b, c, d, e, f, g, hh, i + 0);
            SHA512_RND(hh, a, b, c, d, e, f, g, i + 1);
            SHA512_RND(g, hh, a, b, c, d, e, f, i + 2);
            SHA512_RND(f, g, hh, a, b, c, d, e, i + 3);
            SHA512_RND(e, f, g, hh, a, b, c, d, i + 4);
            SHA512_RND(d, e, f, g, hh, a, b, c, i + 5);
            SHA512_RND(c, d, e, f, g, hh, a, b, i + 6);
            SHA512_RND(b, c, d, e, f, g, hh, a, i + 7);
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += hh;
    }
    memcpy(state, h, sizeof(h));
}

#if defined(__x86_64__)

#include "../cpu/cc_cpu.h"
#include <immintrin.h>

#define SHA512_AVX2 __attribute__((target("avx2,bmi2")))

#define SHA512_WK(a, b, c, d, e, f, g, h, slot)                                                    \
    do {                                                                                           \
        const uint64_t ab_ = (a) ^ (b);                                                            \
        const uint64_t t1_ = (h) + wk[slot] + CC_CH(e, f, g) + SHA512_E1(e);                       \
                                                                                                   \
        (d) += t1_;                                                                                \
        (h) = t1_ + ((b) ^ (ab_ & bc)) + SHA512_E0(a);                                             \
        bc = ab_;                                                                                  \
    } while (0)

/* ROR64(x, 8) is a rotate by one byte, so PSHUFB replaces the two shifts and
 * the OR; ROR64(x, 1) and SHR 7 stay shifts because AVX2 has no 64-bit rotate. */
SHA512_AVX2 static inline __m256i sha512_s0x(__m256i x)
{
    const __m256i rot8 = _mm256_setr_epi8(1, 2, 3, 4, 5, 6, 7, 0, 9, 10, 11, 12, 13, 14, 15, 8, 1,
                                          2, 3, 4, 5, 6, 7, 0, 9, 10, 11, 12, 13, 14, 15, 8);
    const __m256i r =
        _mm256_xor_si256(_mm256_xor_si256(_mm256_srli_epi64(x, 1), _mm256_slli_epi64(x, 63)),
                         _mm256_shuffle_epi8(x, rot8));

    return _mm256_xor_si256(r, _mm256_srli_epi64(x, 7));
}

SHA512_AVX2 static inline __m256i sha512_s1x(__m256i x)
{
    const __m256i r =
        _mm256_xor_si256(_mm256_xor_si256(_mm256_srli_epi64(x, 19), _mm256_slli_epi64(x, 45)),
                         _mm256_xor_si256(_mm256_srli_epi64(x, 61), _mm256_slli_epi64(x, 3)));

    return _mm256_xor_si256(r, _mm256_srli_epi64(x, 6));
}

SHA512_AVX2 static inline __m256i sha512_next(__m256i x0, __m256i x1, __m256i x4, __m256i x5,
                                              __m256i x7)
{
    const __m256i w15 = _mm256_alignr_epi8(x1, x0, 8);
    const __m256i w7 = _mm256_alignr_epi8(x5, x4, 8);

    return _mm256_add_epi64(_mm256_add_epi64(x0, w7),
                            _mm256_add_epi64(sha512_s0x(w15), sha512_s1x(x7)));
}

/* The eight rounds of block 0 for schedule word pair i: its words sit at
 * slots 4j, 4j+1 (low 128-bit lane of the pair's ymm words). */
#define SHA512_WK_BLOCK0(i)                                                                        \
    SHA512_WK(a, b, c, d, e, f, g, hh, 2 * (i) + 0);                                               \
    SHA512_WK(hh, a, b, c, d, e, f, g, 2 * (i) + 1);                                               \
    SHA512_WK(g, hh, a, b, c, d, e, f, 2 * (i) + 4);                                               \
    SHA512_WK(f, g, hh, a, b, c, d, e, 2 * (i) + 5);                                               \
    SHA512_WK(e, f, g, hh, a, b, c, d, 2 * (i) + 8);                                               \
    SHA512_WK(d, e, f, g, hh, a, b, c, 2 * (i) + 9);                                               \
    SHA512_WK(c, d, e, f, g, hh, a, b, 2 * (i) + 12);                                              \
    SHA512_WK(b, c, d, e, f, g, hh, a, 2 * (i) + 13)

SHA512_AVX2 static inline void sha512_wk(uint64_t *wk, __m256i x, int word)
{
    const __m256i k =
        _mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i *)(const void *)(k512 + word)));

    _mm256_storeu_si256((__m256i *)(void *)(wk + 2 * word), _mm256_add_epi64(x, k));
}

SHA512_AVX2 static void sha512_compress_avx2(ccdigest_state_t state, size_t nblocks,
                                             const void *data)
{
    const __m256i swap = _mm256_setr_epi8(7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8, 7,
                                          6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8);
    uint64_t h[8], wk[160];
    const unsigned char *p = (const unsigned char *)data;

    memcpy(h, state, sizeof(h));
    while (nblocks != 0) {
        const size_t pair = nblocks >= 2 ? 2 : 1;
        const unsigned char *q = p + (pair - 1) * 128;
        uint64_t a, b, c, d, e, f, g, hh, bc;
        __m256i x[8];

        for (int i = 0; i < 8; i++) {
            x[i] = _mm256_shuffle_epi8(
                _mm256_inserti128_si256(
                    _mm256_castsi128_si256(
                        _mm_loadu_si128((const __m128i *)(const void *)(p + 16 * i))),
                    _mm_loadu_si128((const __m128i *)(const void *)(q + 16 * i)), 1),
                swap);
            sha512_wk(wk, x[i], 2 * i);
        }
        a = h[0];
        b = h[1];
        c = h[2];
        d = h[3];
        e = h[4];
        f = h[5];
        g = h[6];
        hh = h[7];
        bc = b ^ c;
        for (int i = 0; i < 64; i += 8) {
            x[0] = sha512_next(x[0], x[1], x[4], x[5], x[7]);
            sha512_wk(wk, x[0], i + 16);
            x[1] = sha512_next(x[1], x[2], x[5], x[6], x[0]);
            sha512_wk(wk, x[1], i + 18);
            x[2] = sha512_next(x[2], x[3], x[6], x[7], x[1]);
            sha512_wk(wk, x[2], i + 20);
            x[3] = sha512_next(x[3], x[4], x[7], x[0], x[2]);
            sha512_wk(wk, x[3], i + 22);
            {
                const __m256i t0 = x[0], t1 = x[1], t2 = x[2], t3 = x[3];

                x[0] = x[4];
                x[1] = x[5];
                x[2] = x[6];
                x[3] = x[7];
                x[4] = t0;
                x[5] = t1;
                x[6] = t2;
                x[7] = t3;
            }
            SHA512_WK_BLOCK0(i);
        }
        for (int i = 64; i < 80; i += 8) {
            SHA512_WK_BLOCK0(i);
        }
        a = (h[0] += a);
        b = (h[1] += b);
        c = (h[2] += c);
        d = (h[3] += d);
        e = (h[4] += e);
        f = (h[5] += f);
        g = (h[6] += g);
        hh = (h[7] += hh);
        if (pair == 2) {
            bc = b ^ c;
            for (int i = 0; i < 80; i += 8) {
                SHA512_WK(a, b, c, d, e, f, g, hh, 2 * i + 2);
                SHA512_WK(hh, a, b, c, d, e, f, g, 2 * i + 3);
                SHA512_WK(g, hh, a, b, c, d, e, f, 2 * i + 6);
                SHA512_WK(f, g, hh, a, b, c, d, e, 2 * i + 7);
                SHA512_WK(e, f, g, hh, a, b, c, d, 2 * i + 10);
                SHA512_WK(d, e, f, g, hh, a, b, c, 2 * i + 11);
                SHA512_WK(c, d, e, f, g, hh, a, b, 2 * i + 14);
                SHA512_WK(b, c, d, e, f, g, hh, a, 2 * i + 15);
            }
            h[0] += a;
            h[1] += b;
            h[2] += c;
            h[3] += d;
            h[4] += e;
            h[5] += f;
            h[6] += g;
            h[7] += hh;
        }
        p += pair * 128;
        nblocks -= pair;
    }
    memcpy(state, h, sizeof(h));
    cc_clear(sizeof(wk), wk);
}

#endif

static void sha512_compress(ccdigest_state_t state, size_t nblocks, const void *data)
{
#if defined(__x86_64__)
    if (cc_cpu_has(CC_CPU_AVX2) && cc_cpu_has(CC_CPU_BMI2)) {
        sha512_compress_avx2(state, nblocks, data);
        return;
    }
#endif
#if defined(__aarch64__)
    if (cc_cpu_has(CC_CPU_ARM_SHA512)) {
        ccsha512_compress_ce(state, nblocks, data);
        return;
    }
#endif
    ccsha512_compress_portable(state, nblocks, data);
}

static const uint32_t sha256_iv[8] = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
};

static const uint64_t sha512_iv[8] = {
    0x6a09e667f3bcc908ull, 0xbb67ae8584caa73bull, 0x3c6ef372fe94f82bull, 0xa54ff53a5f1d36f1ull,
    0x510e527fade682d1ull, 0x9b05688c2b3e6c1full, 0x1f83d9abfb41bd6bull, 0x5be0cd19137e2179ull,
};

static const uint64_t sha384_iv[8] = {
    0xcbbb9d5dc1059ed8ull, 0x629a292a367cd507ull, 0x9159015a3070dd17ull, 0x152fecd8f70e5939ull,
    0x67332667ffc00b31ull, 0x8eb44a8768581511ull, 0xdb0c2e0d64f98fa7ull, 0x47b5481dbefa4fa4ull,
};

static void be32_out(const uint32_t *h, unsigned char *out, size_t words)
{
    for (size_t i = 0; i < words; i++) {
        out[4 * i] = (unsigned char)(h[i] >> 24);
        out[4 * i + 1] = (unsigned char)(h[i] >> 16);
        out[4 * i + 2] = (unsigned char)(h[i] >> 8);
        out[4 * i + 3] = (unsigned char)h[i];
    }
}

static void be64_out(const uint64_t *h, unsigned char *out, size_t words)
{
    for (size_t i = 0; i < words; i++) {
        for (size_t j = 0; j < 8; j++) {
            out[8 * i + j] = (unsigned char)(h[i] >> (56 - 8 * j));
        }
    }
}

/* FIPS 180-4 §5.1: the length field is 64 bits for SHA-256 and 128 for the
 * 512-bit family; all of them keep it big-endian. */
static void sha256_final(const struct ccdigest_info *di, ccdigest_ctx_t ctx, unsigned char *out)
{
    cck_digest_pad(di, ctx, 8, 0);
    be32_out((const uint32_t *)ccdigest_state(di, ctx), out, 8);
}

static void sha512_final(const struct ccdigest_info *di, ccdigest_ctx_t ctx, unsigned char *out)
{
    cck_digest_pad(di, ctx, 16, 0);
    be64_out((const uint64_t *)ccdigest_state(di, ctx), out, 8);
}

static void sha384_final(const struct ccdigest_info *di, ccdigest_ctx_t ctx, unsigned char *out)
{
    cck_digest_pad(di, ctx, 16, 0);
    be64_out((const uint64_t *)ccdigest_state(di, ctx), out, 6);
}

static void sha224_final(const struct ccdigest_info *di, ccdigest_ctx_t ctx, unsigned char *out)
{
    cck_digest_pad(di, ctx, 8, 0);
    be32_out((const uint32_t *)ccdigest_state(di, ctx), out, 7);
}

/* SHA-512/224 and SHA-512/256 truncate mid-word, so the full state is
 * serialised and only the leading bytes are kept. */
static void sha512_trunc_final(const struct ccdigest_info *di, ccdigest_ctx_t ctx,
                               unsigned char *out)
{
    unsigned char full[CCSHA512_OUTPUT_SIZE];

    cck_digest_pad(di, ctx, 16, 0);
    be64_out((const uint64_t *)ccdigest_state(di, ctx), full, 8);
    memcpy(out, full, di->output_size);
    cc_clear(sizeof(full), full);
}

const struct ccdigest_info ccsha256_ltc_di = {
    .output_size = CCSHA256_OUTPUT_SIZE,
    .state_size = CCSHA256_STATE_SIZE,
    .block_size = CCSHA256_BLOCK_SIZE,
    .oid_size = CCASN1_OID_SHA256_LEN,
    .oid = (const unsigned char *)CCASN1_OID_SHA256,
    .compress = sha256_compress,
    .final = sha256_final,
    .initial_state = sha256_iv,
};

const struct ccdigest_info *ccsha256_di(void)
{
    return &ccsha256_ltc_di;
}

const struct ccdigest_info ccsha512_ltc_di = {
    .output_size = CCSHA512_OUTPUT_SIZE,
    .state_size = CCSHA512_STATE_SIZE,
    .block_size = CCSHA512_BLOCK_SIZE,
    .oid_size = CCASN1_OID_SHA512_LEN,
    .oid = (const unsigned char *)CCASN1_OID_SHA512,
    .compress = sha512_compress,
    .final = sha512_final,
    .initial_state = sha512_iv,
};

const struct ccdigest_info *ccsha512_di(void)
{
    return &ccsha512_ltc_di;
}

static const struct ccdigest_info ccsha384_ltc_di = {
    .output_size = CCSHA384_OUTPUT_SIZE,
    .state_size = CCSHA384_STATE_SIZE,
    .block_size = CCSHA384_BLOCK_SIZE,
    .oid_size = CCASN1_OID_SHA384_LEN,
    .oid = (const unsigned char *)CCASN1_OID_SHA384,
    .compress = sha512_compress,
    .final = sha384_final,
    .initial_state = sha384_iv,
};

static const uint32_t sha224_iv[8] = {
    0xc1059ed8u, 0x367cd507u, 0x3070dd17u, 0xf70e5939u,
    0xffc00b31u, 0x68581511u, 0x64f98fa7u, 0xbefa4fa4u,
};

static const uint64_t sha512_224_iv[8] = {
    0x8c3d37c819544da2ull, 0x73e1996689dcd4d6ull, 0x1dfab7ae32ff9c82ull, 0x679dd514582f9fcfull,
    0x0f6d2b697bd44da8ull, 0x77e36f7304c48942ull, 0x3f9d85a86a1d36c8ull, 0x1112e6ad91d692a1ull,
};

static const uint64_t sha512_256_iv[8] = {
    0x22312194fc2bf72cull, 0x9f555fa3c84c64c2ull, 0x2393b86b6f53b151ull, 0x963877195940eabdull,
    0x96283ee2a88effe3ull, 0xbe5e1e2553863992ull, 0x2b0199fc2c85b8aaull, 0x0eb72ddc81c52ca2ull,
};

static const struct ccdigest_info ccsha224_ltc_di = {
    .output_size = CCSHA224_OUTPUT_SIZE,
    .state_size = CCSHA224_STATE_SIZE,
    .block_size = CCSHA224_BLOCK_SIZE,
    .oid_size = CCASN1_OID_SHA224_LEN,
    .oid = (const unsigned char *)CCASN1_OID_SHA224,
    .compress = sha256_compress,
    .final = sha224_final,
    .initial_state = sha224_iv,
};

const struct ccdigest_info *ccsha224_di(void)
{
    return &ccsha224_ltc_di;
}

static const struct ccdigest_info ccsha512_224_ltc_di = {
    .output_size = CCSHA512_224_OUTPUT_SIZE,
    .state_size = CCSHA512_224_STATE_SIZE,
    .block_size = CCSHA512_224_BLOCK_SIZE,
    .oid_size = CCASN1_OID_SHA512_224_LEN,
    .oid = (const unsigned char *)CCASN1_OID_SHA512_224,
    .compress = sha512_compress,
    .final = sha512_trunc_final,
    .initial_state = sha512_224_iv,
};

const struct ccdigest_info *ccsha512_224_di(void)
{
    return &ccsha512_224_ltc_di;
}

static const struct ccdigest_info ccsha512_256_ltc_di = {
    .output_size = CCSHA512_256_OUTPUT_SIZE,
    .state_size = CCSHA512_256_STATE_SIZE,
    .block_size = CCSHA512_256_BLOCK_SIZE,
    .oid_size = CCASN1_OID_SHA512_256_LEN,
    .oid = (const unsigned char *)CCASN1_OID_SHA512_256,
    .compress = sha512_compress,
    .final = sha512_trunc_final,
    .initial_state = sha512_256_iv,
};

const struct ccdigest_info *ccsha512_256_di(void)
{
    return &ccsha512_256_ltc_di;
}

const struct ccdigest_info *ccsha384_di(void)
{
    return &ccsha384_ltc_di;
}
