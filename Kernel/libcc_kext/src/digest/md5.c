/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * MD5 (RFC 1321). The kernel keeps it for legacy interfaces only; it is not
 * permitted anywhere a new digest could be chosen.
 */

#include <corecrypto/ccasn1.h>
#include <corecrypto/ccmd5.h>
#include <corecrypto/ccmem.h>

#include "pad.h"

static const uint32_t md5_k[64] = {
    0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au, 0xa8304613u,
    0xfd469501u, 0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu, 0x6b901122u, 0xfd987193u,
    0xa679438eu, 0x49b40821u, 0xf61e2562u, 0xc040b340u, 0x265e5a51u, 0xe9b6c7aau, 0xd62f105du,
    0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u, 0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu,
    0xa9e3e905u, 0xfcefa3f8u, 0x676f02d9u, 0x8d2a4c8au, 0xfffa3942u, 0x8771f681u, 0x6d9d6122u,
    0xfde5380cu, 0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u, 0x289b7ec6u, 0xeaa127fau,
    0xd4ef3085u, 0x04881d05u, 0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u, 0xf4292244u,
    0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u, 0xffeff47du, 0x85845dd1u,
    0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u, 0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu,
    0xeb86d391u,
};

static const unsigned md5_shift[64] = {
    7,  12, 17, 22, 7,  12, 17, 22, 7,  12, 17, 22, 7,  12, 17, 22, 5,  9,  14, 20, 5,  9,
    14, 20, 5,  9,  14, 20, 5,  9,  14, 20, 4,  11, 16, 23, 4,  11, 16, 23, 4,  11, 16, 23,
    4,  11, 16, 23, 6,  10, 15, 21, 6,  10, 15, 21, 6,  10, 15, 21, 6,  10, 15, 21,
};

static uint32_t rol32(uint32_t x, unsigned n)
{
    return (x << n) | (x >> (32 - n));
}

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* One step, named for the next step's four positions: the rotate-through of
 * the plain form (a = d; d = c; c = b; b += rol(f,s);) disappears. */
#define MD5_PIN(t) __asm__("" : "+r"(t))

#define MD5_F(t, b, c, d) (t) += (d) ^ ((b) & ((c) ^ (d)))
#define MD5_G(t, b, c, d)                                                                          \
    do {                                                                                           \
        (t) += (c) & ~(d);                                                                         \
        MD5_PIN(t);                                                                                \
        (t) += (b) & (d);                                                                          \
    } while (0)
#define MD5_H(t, b, c, d) (t) += (b) ^ ((c) ^ (d))
#define MD5_I(t, b, c, d) (t) += (c) ^ ((b) | ~(d))

#define MD5_STEP(fn, a, b, c, d, x, s, ac)                                                         \
    do {                                                                                           \
        uint32_t t = (a) + (x) + (ac);                                                             \
        MD5_PIN(t);                                                                                \
        fn(t, b, c, d);                                                                            \
        (a) = rol32(t, (s)) + (b);                                                                 \
    } while (0)

static void md5_compress(ccdigest_state_t state, size_t nblocks, const void *data)
{
    uint32_t h[4];
    const unsigned char *p = (const unsigned char *)data;

    memcpy(h, state, sizeof(h));
    for (size_t block = 0; block < nblocks; block++, p += 64) {
        uint32_t m[16];
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];

        for (int i = 0; i < 16; i++) {
            m[i] = le32(p + 4 * i);
        }
        MD5_STEP(MD5_F, a, b, c, d, m[0], md5_shift[0], md5_k[0]);
        MD5_STEP(MD5_F, d, a, b, c, m[1], md5_shift[1], md5_k[1]);
        MD5_STEP(MD5_F, c, d, a, b, m[2], md5_shift[2], md5_k[2]);
        MD5_STEP(MD5_F, b, c, d, a, m[3], md5_shift[3], md5_k[3]);
        MD5_STEP(MD5_F, a, b, c, d, m[4], md5_shift[4], md5_k[4]);
        MD5_STEP(MD5_F, d, a, b, c, m[5], md5_shift[5], md5_k[5]);
        MD5_STEP(MD5_F, c, d, a, b, m[6], md5_shift[6], md5_k[6]);
        MD5_STEP(MD5_F, b, c, d, a, m[7], md5_shift[7], md5_k[7]);
        MD5_STEP(MD5_F, a, b, c, d, m[8], md5_shift[8], md5_k[8]);
        MD5_STEP(MD5_F, d, a, b, c, m[9], md5_shift[9], md5_k[9]);
        MD5_STEP(MD5_F, c, d, a, b, m[10], md5_shift[10], md5_k[10]);
        MD5_STEP(MD5_F, b, c, d, a, m[11], md5_shift[11], md5_k[11]);
        MD5_STEP(MD5_F, a, b, c, d, m[12], md5_shift[12], md5_k[12]);
        MD5_STEP(MD5_F, d, a, b, c, m[13], md5_shift[13], md5_k[13]);
        MD5_STEP(MD5_F, c, d, a, b, m[14], md5_shift[14], md5_k[14]);
        MD5_STEP(MD5_F, b, c, d, a, m[15], md5_shift[15], md5_k[15]);
        MD5_STEP(MD5_G, a, b, c, d, m[1], md5_shift[16], md5_k[16]);
        MD5_STEP(MD5_G, d, a, b, c, m[6], md5_shift[17], md5_k[17]);
        MD5_STEP(MD5_G, c, d, a, b, m[11], md5_shift[18], md5_k[18]);
        MD5_STEP(MD5_G, b, c, d, a, m[0], md5_shift[19], md5_k[19]);
        MD5_STEP(MD5_G, a, b, c, d, m[5], md5_shift[20], md5_k[20]);
        MD5_STEP(MD5_G, d, a, b, c, m[10], md5_shift[21], md5_k[21]);
        MD5_STEP(MD5_G, c, d, a, b, m[15], md5_shift[22], md5_k[22]);
        MD5_STEP(MD5_G, b, c, d, a, m[4], md5_shift[23], md5_k[23]);
        MD5_STEP(MD5_G, a, b, c, d, m[9], md5_shift[24], md5_k[24]);
        MD5_STEP(MD5_G, d, a, b, c, m[14], md5_shift[25], md5_k[25]);
        MD5_STEP(MD5_G, c, d, a, b, m[3], md5_shift[26], md5_k[26]);
        MD5_STEP(MD5_G, b, c, d, a, m[8], md5_shift[27], md5_k[27]);
        MD5_STEP(MD5_G, a, b, c, d, m[13], md5_shift[28], md5_k[28]);
        MD5_STEP(MD5_G, d, a, b, c, m[2], md5_shift[29], md5_k[29]);
        MD5_STEP(MD5_G, c, d, a, b, m[7], md5_shift[30], md5_k[30]);
        MD5_STEP(MD5_G, b, c, d, a, m[12], md5_shift[31], md5_k[31]);
        MD5_STEP(MD5_H, a, b, c, d, m[5], md5_shift[32], md5_k[32]);
        MD5_STEP(MD5_H, d, a, b, c, m[8], md5_shift[33], md5_k[33]);
        MD5_STEP(MD5_H, c, d, a, b, m[11], md5_shift[34], md5_k[34]);
        MD5_STEP(MD5_H, b, c, d, a, m[14], md5_shift[35], md5_k[35]);
        MD5_STEP(MD5_H, a, b, c, d, m[1], md5_shift[36], md5_k[36]);
        MD5_STEP(MD5_H, d, a, b, c, m[4], md5_shift[37], md5_k[37]);
        MD5_STEP(MD5_H, c, d, a, b, m[7], md5_shift[38], md5_k[38]);
        MD5_STEP(MD5_H, b, c, d, a, m[10], md5_shift[39], md5_k[39]);
        MD5_STEP(MD5_H, a, b, c, d, m[13], md5_shift[40], md5_k[40]);
        MD5_STEP(MD5_H, d, a, b, c, m[0], md5_shift[41], md5_k[41]);
        MD5_STEP(MD5_H, c, d, a, b, m[3], md5_shift[42], md5_k[42]);
        MD5_STEP(MD5_H, b, c, d, a, m[6], md5_shift[43], md5_k[43]);
        MD5_STEP(MD5_H, a, b, c, d, m[9], md5_shift[44], md5_k[44]);
        MD5_STEP(MD5_H, d, a, b, c, m[12], md5_shift[45], md5_k[45]);
        MD5_STEP(MD5_H, c, d, a, b, m[15], md5_shift[46], md5_k[46]);
        MD5_STEP(MD5_H, b, c, d, a, m[2], md5_shift[47], md5_k[47]);
        MD5_STEP(MD5_I, a, b, c, d, m[0], md5_shift[48], md5_k[48]);
        MD5_STEP(MD5_I, d, a, b, c, m[7], md5_shift[49], md5_k[49]);
        MD5_STEP(MD5_I, c, d, a, b, m[14], md5_shift[50], md5_k[50]);
        MD5_STEP(MD5_I, b, c, d, a, m[5], md5_shift[51], md5_k[51]);
        MD5_STEP(MD5_I, a, b, c, d, m[12], md5_shift[52], md5_k[52]);
        MD5_STEP(MD5_I, d, a, b, c, m[3], md5_shift[53], md5_k[53]);
        MD5_STEP(MD5_I, c, d, a, b, m[10], md5_shift[54], md5_k[54]);
        MD5_STEP(MD5_I, b, c, d, a, m[1], md5_shift[55], md5_k[55]);
        MD5_STEP(MD5_I, a, b, c, d, m[8], md5_shift[56], md5_k[56]);
        MD5_STEP(MD5_I, d, a, b, c, m[15], md5_shift[57], md5_k[57]);
        MD5_STEP(MD5_I, c, d, a, b, m[6], md5_shift[58], md5_k[58]);
        MD5_STEP(MD5_I, b, c, d, a, m[13], md5_shift[59], md5_k[59]);
        MD5_STEP(MD5_I, a, b, c, d, m[4], md5_shift[60], md5_k[60]);
        MD5_STEP(MD5_I, d, a, b, c, m[11], md5_shift[61], md5_k[61]);
        MD5_STEP(MD5_I, c, d, a, b, m[2], md5_shift[62], md5_k[62]);
        MD5_STEP(MD5_I, b, c, d, a, m[9], md5_shift[63], md5_k[63]);
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
    }
    memcpy(state, h, sizeof(h));
}

/* RFC 1321 §3.3: the four words `state` starts from. */
static const uint32_t md5_iv[4] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};

static void md5_final(const struct ccdigest_info *di, ccdigest_ctx_t ctx, unsigned char *out)
{
    const uint32_t *h;

    cck_digest_pad(di, ctx, 8, 1);
    h = (const uint32_t *)ccdigest_state(di, ctx);
    for (int i = 0; i < 4; i++) {
        out[4 * i] = (unsigned char)h[i];
        out[4 * i + 1] = (unsigned char)(h[i] >> 8);
        out[4 * i + 2] = (unsigned char)(h[i] >> 16);
        out[4 * i + 3] = (unsigned char)(h[i] >> 24);
    }
}

const struct ccdigest_info *ccmd5_di(void)
{
    static const struct ccdigest_info di = {
        .output_size = 16,
        .state_size = 16,
        .block_size = 64,
        .oid_size = CCASN1_OID_MD5_LEN,
        .oid = (const unsigned char *)CCASN1_OID_MD5,
        .compress = md5_compress,
        .final = md5_final,
        .initial_state = md5_iv,
    };

    return &di;
}
