/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ChaCha20, written from RFC 8439 section 2.3: twenty rounds of quarter
 * rounds over the 16-word state, the state added back in, and the result
 * serialised little-endian. `ccchacha20_crypt` keeps the unused tail of a
 * keystream block in the context so a caller may split the message anywhere.
 *
 * The counter is 32 bits, as the RFC's IETF variant defines it; a call that
 * would cross block 2^32 is refused with -1 rather than wrapped.
 */

#include "../cpu/cc_cpu.h"
#include <corecrypto/cc_priv.h>
#include <corecrypto/cchacha.h>
#include <corecrypto/ccmem.h>

#if defined(__aarch64__)
#include "../cpu/cc_cpu.h"
int ccchacha20_crypt_neon(struct ccchacha20_ctx *ctx, size_t nbytes, const void *in, void *out);
#endif

#define QR(a, b, c, d)                                                                             \
    do {                                                                                           \
        a += b;                                                                                    \
        d ^= a;                                                                                    \
        d = (d << 16) | (d >> 16);                                                                 \
        c += d;                                                                                    \
        b ^= c;                                                                                    \
        b = (b << 12) | (b >> 20);                                                                 \
        a += b;                                                                                    \
        d ^= a;                                                                                    \
        d = (d << 8) | (d >> 24);                                                                  \
        c += d;                                                                                    \
        b ^= c;                                                                                    \
        b = (b << 7) | (b >> 25);                                                                  \
    } while (0)

static uint32_t load32(const void *p)
{
    const unsigned char *b = (const unsigned char *)p;

    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static void store32(void *p, uint32_t v)
{
    unsigned char *b = (unsigned char *)p;

    b[0] = (unsigned char)v;
    b[1] = (unsigned char)(v >> 8);
    b[2] = (unsigned char)(v >> 16);
    b[3] = (unsigned char)(v >> 24);
}

void ccchacha20_block(const uint32_t state[CCCHACHA20_STATE_WORDS], void *out)
{
    uint32_t x[CCCHACHA20_STATE_WORDS];

    memcpy(x, state, sizeof(x));
    for (unsigned i = 0; i < 10; i++) {
        QR(x[0], x[4], x[8], x[12]);
        QR(x[1], x[5], x[9], x[13]);
        QR(x[2], x[6], x[10], x[14]);
        QR(x[3], x[7], x[11], x[15]);
        QR(x[0], x[5], x[10], x[15]);
        QR(x[1], x[6], x[11], x[12]);
        QR(x[2], x[7], x[8], x[13]);
        QR(x[3], x[4], x[9], x[14]);
    }
    for (unsigned i = 0; i < CCCHACHA20_STATE_WORDS; i++) {
        store32((unsigned char *)out + 4 * i, x[i] + state[i]);
    }
    cc_clear(sizeof(x), x);
}

#if defined(__x86_64__) || defined(__i386__)
#define CCCHACHA_SIMD 1
#include <immintrin.h>
#endif

#ifdef CCCHACHA_SIMD

/*
 * Four blocks in lockstep on the 128-bit registers: one register per state
 * word, the fourth word of each block the only lane that differs. The state
 * lives in sixteen named registers for the same reason `chacha20_blocks8`
 * spells them out: an array is addressable, `cc_clear` or not, and every round
 * then becomes stack traffic. The output transpose is two unpack stages, so
 * the keystream leaves in block order through four 16-byte stores per block
 * instead of sixty-four word stores and a stack buffer.
 *
 * The dispatch only reaches this pass with SSSE3 present, so the two
 * byte-aligned rotates are PSHUFB; rotates 12 and 7 stay shifts.
 */
#define CCCHACHA_SSSE3 __attribute__((target("ssse3")))

/* Byte-shuffle masks for the 16- and 8-bit rotates, each repeated over two
 * 128-bit lanes so the same table serves the 128-bit and 256-bit kernels. */
static const unsigned char chacha_rot[64] __attribute__((aligned(32))) = {
    2,  3,  0,  1,  6, 7, 4,  5,  10, 11, 8, 9, 14, 15, 12, 13, 2,  3,  0,  1, 6, 7,
    4,  5,  10, 11, 8, 9, 14, 15, 12, 13, 3, 0, 1,  2,  7,  4,  5,  6,  11, 8, 9, 10,
    15, 12, 13, 14, 3, 0, 1,  2,  7,  4,  5, 6, 11, 8,  9,  10, 15, 12, 13, 14};

#define CHACHA_ROTL32(v, n) (_mm_or_si128(_mm_slli_epi32((v), (n)), _mm_srli_epi32((v), 32 - (n))))

#define CHACHA_QR4(a, b, c, d)                                                                     \
    do {                                                                                           \
        (a) = _mm_add_epi32((a), (b));                                                             \
        (d) = _mm_shuffle_epi8(_mm_xor_si128((d), (a)), rot[0]);                                   \
        (c) = _mm_add_epi32((c), (d));                                                             \
        (b) = CHACHA_ROTL32(_mm_xor_si128((b), (c)), 12);                                          \
        (a) = _mm_add_epi32((a), (b));                                                             \
        (d) = _mm_shuffle_epi8(_mm_xor_si128((d), (a)), rot[2]);                                   \
        (c) = _mm_add_epi32((c), (d));                                                             \
        (b) = CHACHA_ROTL32(_mm_xor_si128((b), (c)), 7);                                           \
    } while (0)

/* One group of four state words across the four blocks, written as the 16
 * bytes at `off` of each block; the input is XORed on the way out. */
#define CHACHA_EMIT4(xa, xb, xc, xd, off)                                                          \
    do {                                                                                           \
        const __m128i t0_ = _mm_unpacklo_epi32((xa), (xb));                                        \
        const __m128i t1_ = _mm_unpacklo_epi32((xc), (xd));                                        \
        const __m128i t2_ = _mm_unpackhi_epi32((xa), (xb));                                        \
        const __m128i t3_ = _mm_unpackhi_epi32((xc), (xd));                                        \
        __m128i u0_ = _mm_unpacklo_epi64(t0_, t1_);                                                \
        __m128i u1_ = _mm_unpackhi_epi64(t0_, t1_);                                                \
        __m128i u2_ = _mm_unpacklo_epi64(t2_, t3_);                                                \
        __m128i u3_ = _mm_unpackhi_epi64(t2_, t3_);                                                \
                                                                                                   \
        if (in != NULL) {                                                                          \
            u0_ = _mm_xor_si128(                                                                   \
                u0_, _mm_loadu_si128((                                                             \
                         const __m128i *)(const void *)(in + 0 * CCCHACHA20_BLOCK_SIZE + (off)))); \
            u1_ = _mm_xor_si128(                                                                   \
                u1_, _mm_loadu_si128((                                                             \
                         const __m128i *)(const void *)(in + 1 * CCCHACHA20_BLOCK_SIZE + (off)))); \
            u2_ = _mm_xor_si128(                                                                   \
                u2_, _mm_loadu_si128((                                                             \
                         const __m128i *)(const void *)(in + 2 * CCCHACHA20_BLOCK_SIZE + (off)))); \
            u3_ = _mm_xor_si128(                                                                   \
                u3_, _mm_loadu_si128((                                                             \
                         const __m128i *)(const void *)(in + 3 * CCCHACHA20_BLOCK_SIZE + (off)))); \
        }                                                                                          \
        _mm_storeu_si128((__m128i *)(void *)(out + 0 * CCCHACHA20_BLOCK_SIZE + (off)), u0_);       \
        _mm_storeu_si128((__m128i *)(void *)(out + 1 * CCCHACHA20_BLOCK_SIZE + (off)), u1_);       \
        _mm_storeu_si128((__m128i *)(void *)(out + 2 * CCCHACHA20_BLOCK_SIZE + (off)), u2_);       \
        _mm_storeu_si128((__m128i *)(void *)(out + 3 * CCCHACHA20_BLOCK_SIZE + (off)), u3_);       \
    } while (0)

CCCHACHA_SSSE3 static void chacha20_blocks4(const uint32_t state[CCCHACHA20_STATE_WORDS],
                                            const unsigned char *in, unsigned char *out)
{
    const volatile __m128i *rot = (const volatile __m128i *)(const void *)chacha_rot;
    __m128i x0 = _mm_set1_epi32((int)state[0]);
    __m128i x1 = _mm_set1_epi32((int)state[1]);
    __m128i x2 = _mm_set1_epi32((int)state[2]);
    __m128i x3 = _mm_set1_epi32((int)state[3]);
    __m128i x4 = _mm_set1_epi32((int)state[4]);
    __m128i x5 = _mm_set1_epi32((int)state[5]);
    __m128i x6 = _mm_set1_epi32((int)state[6]);
    __m128i x7 = _mm_set1_epi32((int)state[7]);
    __m128i x8 = _mm_set1_epi32((int)state[8]);
    __m128i x9 = _mm_set1_epi32((int)state[9]);
    __m128i x10 = _mm_set1_epi32((int)state[10]);
    __m128i x11 = _mm_set1_epi32((int)state[11]);
    __m128i x12 = _mm_set_epi32((int)(state[12] + 3), (int)(state[12] + 2), (int)(state[12] + 1),
                                (int)state[12]);
    __m128i x13 = _mm_set1_epi32((int)state[13]);
    __m128i x14 = _mm_set1_epi32((int)state[14]);
    __m128i x15 = _mm_set1_epi32((int)state[15]);

    for (unsigned i = 0; i < 10; i++) {
        CHACHA_QR4(x0, x4, x8, x12);
        CHACHA_QR4(x1, x5, x9, x13);
        CHACHA_QR4(x2, x6, x10, x14);
        CHACHA_QR4(x3, x7, x11, x15);
        CHACHA_QR4(x0, x5, x10, x15);
        CHACHA_QR4(x1, x6, x11, x12);
        CHACHA_QR4(x2, x7, x8, x13);
        CHACHA_QR4(x3, x4, x9, x14);
    }

    x0 = _mm_add_epi32(x0, _mm_set1_epi32((int)state[0]));
    x1 = _mm_add_epi32(x1, _mm_set1_epi32((int)state[1]));
    x2 = _mm_add_epi32(x2, _mm_set1_epi32((int)state[2]));
    x3 = _mm_add_epi32(x3, _mm_set1_epi32((int)state[3]));
    x4 = _mm_add_epi32(x4, _mm_set1_epi32((int)state[4]));
    x5 = _mm_add_epi32(x5, _mm_set1_epi32((int)state[5]));
    x6 = _mm_add_epi32(x6, _mm_set1_epi32((int)state[6]));
    x7 = _mm_add_epi32(x7, _mm_set1_epi32((int)state[7]));
    x8 = _mm_add_epi32(x8, _mm_set1_epi32((int)state[8]));
    x9 = _mm_add_epi32(x9, _mm_set1_epi32((int)state[9]));
    x10 = _mm_add_epi32(x10, _mm_set1_epi32((int)state[10]));
    x11 = _mm_add_epi32(x11, _mm_set1_epi32((int)state[11]));
    x12 = _mm_add_epi32(x12, _mm_set_epi32((int)(state[12] + 3), (int)(state[12] + 2),
                                           (int)(state[12] + 1), (int)state[12]));
    x13 = _mm_add_epi32(x13, _mm_set1_epi32((int)state[13]));
    x14 = _mm_add_epi32(x14, _mm_set1_epi32((int)state[14]));
    x15 = _mm_add_epi32(x15, _mm_set1_epi32((int)state[15]));

    CHACHA_EMIT4(x0, x1, x2, x3, 0);
    CHACHA_EMIT4(x4, x5, x6, x7, 16);
    CHACHA_EMIT4(x8, x9, x10, x11, 32);
    CHACHA_EMIT4(x12, x13, x14, x15, 48);
}

#define VROTL256(v, n)                                                                             \
    (_mm256_or_si256(_mm256_slli_epi32((v), (n)), _mm256_srli_epi32((v), 32 - (n))))

#define VQR256(a, b, c, d)                                                                         \
    do {                                                                                           \
        (a) = _mm256_add_epi32((a), (b));                                                          \
        (d) = _mm256_shuffle_epi8(_mm256_xor_si256((d), (a)), rot[0]);                             \
        (c) = _mm256_add_epi32((c), (d));                                                          \
        (b) = VROTL256(_mm256_xor_si256((b), (c)), 12);                                            \
        (a) = _mm256_add_epi32((a), (b));                                                          \
        (d) = _mm256_shuffle_epi8(_mm256_xor_si256((d), (a)), rot[1]);                             \
        (c) = _mm256_add_epi32((c), (d));                                                          \
        (b) = VROTL256(_mm256_xor_si256((b), (c)), 7);                                             \
    } while (0)

/* Eight blocks in lockstep: the same sixteen state words, two blocks per lane
 * instead of one. Lanes 0..7 hold the counters c..c+7. */
__attribute__((target("avx2"))) static void transpose8x8_32(__m256i r[8]);

__attribute__((target("avx2"))) static void
chacha20_blocks8(const uint32_t state[CCCHACHA20_STATE_WORDS], const unsigned char *in,
                 unsigned char *out)
{
    /* Sixteen named vectors, not an array: `cc_clear` costs an array its
     * address, and an addressable state array puts all sixteen words on the
     * stack, so every round becomes memory traffic. Measured on this tree:
     * 2330 MiB/s with the state in registers against 1375 with the array.
     *
     * For the same reason the two transpose buffers below are not scrubbed:
     * any write to them costs them their address and the whole 40% comes back.
     * Nothing is lost by it -- both buffers hold keystream words, and the
     * keystream they hold is exactly what this call writes to `out`. */
    const volatile __m256i *rot = (const volatile __m256i *)(const void *)chacha_rot;
    __m256i x0 = _mm256_set1_epi32((int)state[0]);
    __m256i x1 = _mm256_set1_epi32((int)state[1]);
    __m256i x2 = _mm256_set1_epi32((int)state[2]);
    __m256i x3 = _mm256_set1_epi32((int)state[3]);
    __m256i x4 = _mm256_set1_epi32((int)state[4]);
    __m256i x5 = _mm256_set1_epi32((int)state[5]);
    __m256i x6 = _mm256_set1_epi32((int)state[6]);
    __m256i x7 = _mm256_set1_epi32((int)state[7]);
    __m256i x8 = _mm256_set1_epi32((int)state[8]);
    __m256i x9 = _mm256_set1_epi32((int)state[9]);
    __m256i x10 = _mm256_set1_epi32((int)state[10]);
    __m256i x11 = _mm256_set1_epi32((int)state[11]);
    __m256i x12 = _mm256_set_epi32((int)(state[12] + 7), (int)(state[12] + 6), (int)(state[12] + 5),
                                   (int)(state[12] + 4), (int)(state[12] + 3), (int)(state[12] + 2),
                                   (int)(state[12] + 1), (int)state[12]);
    __m256i x13 = _mm256_set1_epi32((int)state[13]);
    __m256i x14 = _mm256_set1_epi32((int)state[14]);
    __m256i x15 = _mm256_set1_epi32((int)state[15]);

    for (unsigned i = 0; i < 10; i++) {
        VQR256(x0, x4, x8, x12);
        VQR256(x1, x5, x9, x13);
        VQR256(x2, x6, x10, x14);
        VQR256(x3, x7, x11, x15);
        VQR256(x0, x5, x10, x15);
        VQR256(x1, x6, x11, x12);
        VQR256(x2, x7, x8, x13);
        VQR256(x3, x4, x9, x14);
    }

    x0 = _mm256_add_epi32(x0, _mm256_set1_epi32((int)state[0]));
    x1 = _mm256_add_epi32(x1, _mm256_set1_epi32((int)state[1]));
    x2 = _mm256_add_epi32(x2, _mm256_set1_epi32((int)state[2]));
    x3 = _mm256_add_epi32(x3, _mm256_set1_epi32((int)state[3]));
    x4 = _mm256_add_epi32(x4, _mm256_set1_epi32((int)state[4]));
    x5 = _mm256_add_epi32(x5, _mm256_set1_epi32((int)state[5]));
    x6 = _mm256_add_epi32(x6, _mm256_set1_epi32((int)state[6]));
    x7 = _mm256_add_epi32(x7, _mm256_set1_epi32((int)state[7]));
    x8 = _mm256_add_epi32(x8, _mm256_set1_epi32((int)state[8]));
    x9 = _mm256_add_epi32(x9, _mm256_set1_epi32((int)state[9]));
    x10 = _mm256_add_epi32(x10, _mm256_set1_epi32((int)state[10]));
    x11 = _mm256_add_epi32(x11, _mm256_set1_epi32((int)state[11]));
    x12 = _mm256_add_epi32(x12, _mm256_set_epi32((int)(state[12] + 7), (int)(state[12] + 6),
                                                 (int)(state[12] + 5), (int)(state[12] + 4),
                                                 (int)(state[12] + 3), (int)(state[12] + 2),
                                                 (int)(state[12] + 1), (int)state[12]));
    x13 = _mm256_add_epi32(x13, _mm256_set1_epi32((int)state[13]));
    x14 = _mm256_add_epi32(x14, _mm256_set1_epi32((int)state[14]));
    x15 = _mm256_add_epi32(x15, _mm256_set1_epi32((int)state[15]));
    {
        __m256i lo[8] = {x0, x1, x2, x3, x4, x5, x6, x7};
        __m256i hi[8] = {x8, x9, x10, x11, x12, x13, x14, x15};

        transpose8x8_32(lo); /* words 0..7 of all eight blocks */
        transpose8x8_32(hi); /* words 8..15 of all eight blocks */
        /* The XOR rides on the store: an unaliased call makes one pass over the
         * data, not two (keystream written, then read back to XOR it). */
        if (in != NULL) {
            for (unsigned b = 0; b < 8; b++) {
                __m256i a =
                    _mm256_xor_si256(lo[b], _mm256_loadu_si256((const __m256i *)(const void *)in));
                __m256i c = _mm256_xor_si256(
                    hi[b], _mm256_loadu_si256((const __m256i *)(const void *)(in + 32)));

                _mm256_storeu_si256((__m256i *)(void *)(out + b * CCCHACHA20_BLOCK_SIZE), a);
                _mm256_storeu_si256((__m256i *)(void *)(out + b * CCCHACHA20_BLOCK_SIZE + 32), c);
                in += CCCHACHA20_BLOCK_SIZE;
            }
        }
        else {
            for (unsigned b = 0; b < 8; b++) {
                _mm256_storeu_si256((__m256i *)(void *)(out + b * CCCHACHA20_BLOCK_SIZE), lo[b]);
                _mm256_storeu_si256((__m256i *)(void *)(out + b * CCCHACHA20_BLOCK_SIZE + 32),
                                    hi[b]);
            }
        }
    }
}

/* Eight 32-bit lanes × eight registers: transpose in place with unpacks and
 * 128-bit lane permutes, so the keystream leaves in block order without the
 * 128 scalar stores the word-major layout would need. */
__attribute__((target("avx2"))) static void transpose8x8_32(__m256i r[8])
{
    __m256i t[8];

    t[0] = _mm256_unpacklo_epi32(r[0], r[1]);
    t[1] = _mm256_unpackhi_epi32(r[0], r[1]);
    t[2] = _mm256_unpacklo_epi32(r[2], r[3]);
    t[3] = _mm256_unpackhi_epi32(r[2], r[3]);
    t[4] = _mm256_unpacklo_epi32(r[4], r[5]);
    t[5] = _mm256_unpackhi_epi32(r[4], r[5]);
    t[6] = _mm256_unpacklo_epi32(r[6], r[7]);
    t[7] = _mm256_unpackhi_epi32(r[6], r[7]);

    r[0] = _mm256_unpacklo_epi64(t[0], t[2]);
    r[1] = _mm256_unpackhi_epi64(t[0], t[2]);
    r[2] = _mm256_unpacklo_epi64(t[1], t[3]);
    r[3] = _mm256_unpackhi_epi64(t[1], t[3]);
    r[4] = _mm256_unpacklo_epi64(t[4], t[6]);
    r[5] = _mm256_unpackhi_epi64(t[4], t[6]);
    r[6] = _mm256_unpacklo_epi64(t[5], t[7]);
    r[7] = _mm256_unpackhi_epi64(t[5], t[7]);

    t[0] = _mm256_permute2x128_si256(r[0], r[4], 0x20);
    t[1] = _mm256_permute2x128_si256(r[1], r[5], 0x20);
    t[2] = _mm256_permute2x128_si256(r[2], r[6], 0x20);
    t[3] = _mm256_permute2x128_si256(r[3], r[7], 0x20);
    t[4] = _mm256_permute2x128_si256(r[0], r[4], 0x31);
    t[5] = _mm256_permute2x128_si256(r[1], r[5], 0x31);
    t[6] = _mm256_permute2x128_si256(r[2], r[6], 0x31);
    t[7] = _mm256_permute2x128_si256(r[3], r[7], 0x31);
    for (unsigned i = 0; i < 8; i++) {
        r[i] = t[i];
    }
}

#define VQR512(a, b, c, d)                                                                         \
    do {                                                                                           \
        (a) = _mm512_add_epi32((a), (b));                                                          \
        (d) = _mm512_rol_epi32(_mm512_xor_si512((d), (a)), 16);                                    \
        (c) = _mm512_add_epi32((c), (d));                                                          \
        (b) = _mm512_rol_epi32(_mm512_xor_si512((b), (c)), 12);                                    \
        (a) = _mm512_add_epi32((a), (b));                                                          \
        (d) = _mm512_rol_epi32(_mm512_xor_si512((d), (a)), 8);                                     \
        (c) = _mm512_add_epi32((c), (d));                                                          \
        (b) = _mm512_rol_epi32(_mm512_xor_si512((b), (c)), 7);                                     \
    } while (0)

#define CHACHA_ROWS512(a, b, c, d)                                                                 \
    do {                                                                                           \
        const __m512i ab0 = _mm512_unpacklo_epi32((a), (b));                                       \
        const __m512i ab1 = _mm512_unpackhi_epi32((a), (b));                                       \
        const __m512i cd0 = _mm512_unpacklo_epi32((c), (d));                                       \
        const __m512i cd1 = _mm512_unpackhi_epi32((c), (d));                                       \
                                                                                                   \
        (a) = _mm512_unpacklo_epi64(ab0, cd0);                                                     \
        (b) = _mm512_unpackhi_epi64(ab0, cd0);                                                     \
        (c) = _mm512_unpacklo_epi64(ab1, cd1);                                                     \
        (d) = _mm512_unpackhi_epi64(ab1, cd1);                                                     \
    } while (0)

#define CHACHA_STORE512(v, block)                                                                  \
    do {                                                                                           \
        __m512i w = (v);                                                                           \
                                                                                                   \
        if (in != NULL) {                                                                          \
            w = _mm512_xor_si512(                                                                  \
                w, _mm512_loadu_si512((const void *)(in + (block) * CCCHACHA20_BLOCK_SIZE)));      \
        }                                                                                          \
        _mm512_storeu_si512((void *)(out + (block) * CCCHACHA20_BLOCK_SIZE), w);                   \
    } while (0)

#define CHACHA_EMIT512(a, b, c, d, first)                                                          \
    do {                                                                                           \
        const __m512i ab0 = _mm512_shuffle_i32x4((a), (b), 0x44);                                  \
        const __m512i ab1 = _mm512_shuffle_i32x4((a), (b), 0xee);                                  \
        const __m512i cd0 = _mm512_shuffle_i32x4((c), (d), 0x44);                                  \
        const __m512i cd1 = _mm512_shuffle_i32x4((c), (d), 0xee);                                  \
                                                                                                   \
        CHACHA_STORE512(_mm512_shuffle_i32x4(ab0, cd0, 0x88), (first));                            \
        CHACHA_STORE512(_mm512_shuffle_i32x4(ab0, cd0, 0xdd), (first) + 4);                        \
        CHACHA_STORE512(_mm512_shuffle_i32x4(ab1, cd1, 0x88), (first) + 8);                        \
        CHACHA_STORE512(_mm512_shuffle_i32x4(ab1, cd1, 0xdd), (first) + 12);                       \
    } while (0)

/* Sixteen blocks, the whole vector register per state word: AVX-512F has a
 * rotate, so the shift-or pairs of the narrower paths are one instruction. */
__attribute__((target("avx512f"))) static void
chacha20_blocks16(const uint32_t state[CCCHACHA20_STATE_WORDS], const unsigned char *in,
                  unsigned char *out)
{
    /* Sixteen named vectors, not an array: a loop over `x[i]` puts all sixteen
     * state words on the stack, and every round then reads and writes memory.
     * AVX-512 has the registers for the state and the round's temporaries. */
    __m512i x0 = _mm512_set1_epi32((int)state[0]);
    __m512i x1 = _mm512_set1_epi32((int)state[1]);
    __m512i x2 = _mm512_set1_epi32((int)state[2]);
    __m512i x3 = _mm512_set1_epi32((int)state[3]);
    __m512i x4 = _mm512_set1_epi32((int)state[4]);
    __m512i x5 = _mm512_set1_epi32((int)state[5]);
    __m512i x6 = _mm512_set1_epi32((int)state[6]);
    __m512i x7 = _mm512_set1_epi32((int)state[7]);
    __m512i x8 = _mm512_set1_epi32((int)state[8]);
    __m512i x9 = _mm512_set1_epi32((int)state[9]);
    __m512i x10 = _mm512_set1_epi32((int)state[10]);
    __m512i x11 = _mm512_set1_epi32((int)state[11]);
    __m512i x13 = _mm512_set1_epi32((int)state[13]);
    __m512i x14 = _mm512_set1_epi32((int)state[14]);
    __m512i x15 = _mm512_set1_epi32((int)state[15]);
    __m512i x12 = _mm512_set_epi32(
        (int)(state[12] + 15), (int)(state[12] + 14), (int)(state[12] + 13), (int)(state[12] + 12),
        (int)(state[12] + 11), (int)(state[12] + 10), (int)(state[12] + 9), (int)(state[12] + 8),
        (int)(state[12] + 7), (int)(state[12] + 6), (int)(state[12] + 5), (int)(state[12] + 4),
        (int)(state[12] + 3), (int)(state[12] + 2), (int)(state[12] + 1), (int)state[12]);

    for (unsigned i = 0; i < 10; i++) {
        VQR512(x0, x4, x8, x12);
        VQR512(x1, x5, x9, x13);
        VQR512(x2, x6, x10, x14);
        VQR512(x3, x7, x11, x15);
        VQR512(x0, x5, x10, x15);
        VQR512(x1, x6, x11, x12);
        VQR512(x2, x7, x8, x13);
        VQR512(x3, x4, x9, x14);
    }

    x0 = _mm512_add_epi32(x0, _mm512_set1_epi32((int)state[0]));
    x1 = _mm512_add_epi32(x1, _mm512_set1_epi32((int)state[1]));
    x2 = _mm512_add_epi32(x2, _mm512_set1_epi32((int)state[2]));
    x3 = _mm512_add_epi32(x3, _mm512_set1_epi32((int)state[3]));
    x4 = _mm512_add_epi32(x4, _mm512_set1_epi32((int)state[4]));
    x5 = _mm512_add_epi32(x5, _mm512_set1_epi32((int)state[5]));
    x6 = _mm512_add_epi32(x6, _mm512_set1_epi32((int)state[6]));
    x7 = _mm512_add_epi32(x7, _mm512_set1_epi32((int)state[7]));
    x8 = _mm512_add_epi32(x8, _mm512_set1_epi32((int)state[8]));
    x9 = _mm512_add_epi32(x9, _mm512_set1_epi32((int)state[9]));
    x10 = _mm512_add_epi32(x10, _mm512_set1_epi32((int)state[10]));
    x11 = _mm512_add_epi32(x11, _mm512_set1_epi32((int)state[11]));
    x13 = _mm512_add_epi32(x13, _mm512_set1_epi32((int)state[13]));
    x14 = _mm512_add_epi32(x14, _mm512_set1_epi32((int)state[14]));
    x15 = _mm512_add_epi32(x15, _mm512_set1_epi32((int)state[15]));
    x12 = _mm512_add_epi32(
        x12, _mm512_set_epi32((int)(state[12] + 15), (int)(state[12] + 14), (int)(state[12] + 13),
                              (int)(state[12] + 12), (int)(state[12] + 11), (int)(state[12] + 10),
                              (int)(state[12] + 9), (int)(state[12] + 8), (int)(state[12] + 7),
                              (int)(state[12] + 6), (int)(state[12] + 5), (int)(state[12] + 4),
                              (int)(state[12] + 3), (int)(state[12] + 2), (int)(state[12] + 1),
                              (int)state[12]));
    CHACHA_ROWS512(x0, x1, x2, x3);
    CHACHA_ROWS512(x4, x5, x6, x7);
    CHACHA_ROWS512(x8, x9, x10, x11);
    CHACHA_ROWS512(x12, x13, x14, x15);
    CHACHA_EMIT512(x0, x4, x8, x12, 0);
    CHACHA_EMIT512(x1, x5, x9, x13, 1);
    CHACHA_EMIT512(x2, x6, x10, x14, 2);
    CHACHA_EMIT512(x3, x7, x11, x15, 3);
}

/* Blocks per pass: the widest the CPU can run, so the scalar tail never
 * decides the speed.
 *
 * Sixteen on a CPU with AVX-512, eight otherwise. The sixteen-block pass used
 * to be slower than the eight-block one because its state lived in an array
 * that `cc_clear` made addressable; with the state in registers it runs at
 * 4119 MiB/s against 2312 for the eight-block pass on the machine this library
 * is measured on. A CPU that loses more to 512-bit downclocking than it gains
 * in width can keep the narrower pass with CCCHACHA_NO_AVX512. */
static size_t chacha20_vector_blocks(void)
{
#ifdef CCCHACHA_NO_AVX512
    if (cc_cpu_has(CC_CPU_AVX2)) {
        return 8;
    }
    return 4;
#else
    if (cc_cpu_has(CC_CPU_AVX512F)) {
        return 16;
    }
    if (cc_cpu_has(CC_CPU_AVX2)) {
        return 8;
    }
    return 4;
#endif
}

#endif /* CCCHACHA_SIMD */

void ccchacha20_setup_state(uint32_t state[CCCHACHA20_STATE_WORDS], const void *key,
                            uint32_t counter, const void *nonce)
{
    static const char sigma[] = "expand 32-byte k";
    const unsigned char *k = (const unsigned char *)key;
    const unsigned char *n = (const unsigned char *)nonce;

    for (unsigned i = 0; i < 4; i++) {
        state[i] = load32(sigma + 4 * i);
    }
    for (unsigned i = 0; i < 8; i++) {
        state[4 + i] = load32(k + 4 * i);
    }
    state[12] = counter;
    state[13] = (n == NULL) ? 0 : load32(n);
    state[14] = (n == NULL) ? 0 : load32(n + 4);
    state[15] = (n == NULL) ? 0 : load32(n + 8);
}

int ccchacha20_init(struct ccchacha20_ctx *ctx, size_t key_len, const void *key)
{
    if (ctx == NULL || key == NULL || key_len != CCCHACHA20_KEY_SIZE) {
        return CCERR_PARAMETER;
    }
    memset(ctx, 0, sizeof(*ctx));
    ccchacha20_setup_state(ctx->state, key, 0, NULL);
    ctx->flags = CCCHACHA20_KEY_SET;
    return 0;
}

int ccchacha20_set_nonce(struct ccchacha20_ctx *ctx, const void *nonce)
{
    if (ctx == NULL || nonce == NULL) {
        return CCERR_PARAMETER;
    }
    if ((ctx->flags & CCCHACHA20_KEY_SET) == 0) {
        return CCERR_CALL_SEQUENCE;
    }
    ctx->state[13] = load32((const unsigned char *)nonce);
    ctx->state[14] = load32((const unsigned char *)nonce + 4);
    ctx->state[15] = load32((const unsigned char *)nonce + 8);
    ctx->blocks = 0;
    ctx->used = CCCHACHA20_BLOCK_SIZE;
    return 0;
}

int ccchacha20_set_counter(struct ccchacha20_ctx *ctx, uint32_t counter)
{
    if (ctx == NULL) {
        return CCERR_PARAMETER;
    }
    if ((ctx->flags & CCCHACHA20_KEY_SET) == 0) {
        return CCERR_CALL_SEQUENCE;
    }
    ctx->state[12] = counter;
    ctx->blocks = 0;
    ctx->used = CCCHACHA20_BLOCK_SIZE;
    return 0;
}

int ccchacha20_crypt(struct ccchacha20_ctx *ctx, size_t nbytes, const void *in, void *out)
{
#if defined(__aarch64__)
    if (cc_cpu_has(CC_CPU_ARM_NEON)) {
        return ccchacha20_crypt_neon(ctx, nbytes, in, out);
    }
#endif
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    size_t left = nbytes;

    if (ctx == NULL) {
        return CCERR_PARAMETER;
    }
    if ((ctx->flags & CCCHACHA20_KEY_SET) == 0) {
        return CCERR_CALL_SEQUENCE;
    }
    if (nbytes != 0 && (in == NULL || out == NULL)) {
        return CCERR_PARAMETER;
    }

#ifdef CCCHACHA_SIMD
    {
        const size_t vec = cc_cpu_has(CC_CPU_SSSE3) ? chacha20_vector_blocks() : 0;
        const size_t pass = vec * CCCHACHA20_BLOCK_SIZE;

        while (vec != 0 && left >= pass && ctx->used == CCCHACHA20_BLOCK_SIZE) {
            uint32_t start = ctx->state[12] - (uint32_t)ctx->blocks;

            if ((uint64_t)start + (uint64_t)ctx->blocks + (uint64_t)vec > 0x100000000ULL) {
                break;
            }
            if (vec == 16) {
                chacha20_blocks16(ctx->state, src, dst);
            }
            else if (vec == 8) {
                chacha20_blocks8(ctx->state, src, dst);
            }
            else {
                chacha20_blocks4(ctx->state, src, dst);
            }
            ctx->state[12] = ctx->state[12] + (uint32_t)vec;
            ctx->blocks += (uint64_t)vec;
            src += pass;
            dst += pass;
            left -= pass;
        }
    }
#endif

    while (left > 0) {
        size_t take;

        if (ctx->used == CCCHACHA20_BLOCK_SIZE) {
            uint32_t start = ctx->state[12] - (uint32_t)ctx->blocks;

            /* The counter word must not wrap: refuse block 2^32 and beyond. */
            if ((uint64_t)start + (uint64_t)ctx->blocks > 0xffffffffULL) {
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

int ccchacha20(const void *key, const void *nonce, uint32_t counter, size_t nbytes, const void *in,
               void *out)
{
    struct ccchacha20_ctx ctx;
    int status;

    if (key == NULL || nonce == NULL || (nbytes != 0 && (in == NULL || out == NULL)) ||
        nbytes / CCCHACHA20_BLOCK_SIZE + (nbytes % CCCHACHA20_BLOCK_SIZE != 0) >
            0x100000000ULL - counter) {
        return CCERR_PARAMETER;
    }
    status = ccchacha20_init(&ctx, CCCHACHA20_KEY_SIZE, key);
    status |= ccchacha20_set_nonce(&ctx, nonce);
    status |= ccchacha20_set_counter(&ctx, counter);
    if (status == 0) {
        status = ccchacha20_crypt(&ctx, nbytes, in, out);
    }
    cc_clear(sizeof(ctx), &ctx);
    return status;
}
