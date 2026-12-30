/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * MD4 (RFC 1320). Three rounds of 16 steps over a 128-bit state; the padding
 * is MD5's and the length is 64-bit little-endian (RFC 1320 §3.2).
 */

#include <corecrypto/ccasn1.h>
#include <corecrypto/ccmd4.h>
#include <corecrypto/ccmem.h>

#include "pad.h"

static uint32_t rol32(uint32_t x, unsigned n)
{
    return (x << n) | (x >> (32 - n));
}

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

#define MD4_F(x, y, z) (((x) & (y)) | (~(x) & (z)))
#define MD4_G(x, y, z) (((x) & (y)) | ((x) & (z)) | ((y) & (z)))
#define MD4_H(x, y, z) ((x) ^ (y) ^ (z))
#define MD4_R1(a, b, c, d, k, s) (a = rol32(a + MD4_F(b, c, d) + x[k], s))
#define MD4_R2(a, b, c, d, k, s) (a = rol32(a + MD4_G(b, c, d) + x[k] + 0x5a827999u, s))
#define MD4_R3(a, b, c, d, k, s) (a = rol32(a + MD4_H(b, c, d) + x[k] + 0x6ed9eba1u, s))

static void md4_compress(ccdigest_state_t state, size_t nblocks, const void *data)
{
    const unsigned char *p = data;
    uint32_t h[4];

    memcpy(h, state, sizeof(h));

    while (nblocks-- > 0) {
        uint32_t x[16];
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];

        for (int i = 0; i < 16; i++) {
            x[i] = le32(p + 4 * i);
        }

        MD4_R1(a, b, c, d, 0, 3);
        MD4_R1(d, a, b, c, 1, 7);
        MD4_R1(c, d, a, b, 2, 11);
        MD4_R1(b, c, d, a, 3, 19);
        MD4_R1(a, b, c, d, 4, 3);
        MD4_R1(d, a, b, c, 5, 7);
        MD4_R1(c, d, a, b, 6, 11);
        MD4_R1(b, c, d, a, 7, 19);
        MD4_R1(a, b, c, d, 8, 3);
        MD4_R1(d, a, b, c, 9, 7);
        MD4_R1(c, d, a, b, 10, 11);
        MD4_R1(b, c, d, a, 11, 19);
        MD4_R1(a, b, c, d, 12, 3);
        MD4_R1(d, a, b, c, 13, 7);
        MD4_R1(c, d, a, b, 14, 11);
        MD4_R1(b, c, d, a, 15, 19);

        MD4_R2(a, b, c, d, 0, 3);
        MD4_R2(d, a, b, c, 4, 5);
        MD4_R2(c, d, a, b, 8, 9);
        MD4_R2(b, c, d, a, 12, 13);
        MD4_R2(a, b, c, d, 1, 3);
        MD4_R2(d, a, b, c, 5, 5);
        MD4_R2(c, d, a, b, 9, 9);
        MD4_R2(b, c, d, a, 13, 13);
        MD4_R2(a, b, c, d, 2, 3);
        MD4_R2(d, a, b, c, 6, 5);
        MD4_R2(c, d, a, b, 10, 9);
        MD4_R2(b, c, d, a, 14, 13);
        MD4_R2(a, b, c, d, 3, 3);
        MD4_R2(d, a, b, c, 7, 5);
        MD4_R2(c, d, a, b, 11, 9);
        MD4_R2(b, c, d, a, 15, 13);

        MD4_R3(a, b, c, d, 0, 3);
        MD4_R3(d, a, b, c, 8, 9);
        MD4_R3(c, d, a, b, 4, 11);
        MD4_R3(b, c, d, a, 12, 15);
        MD4_R3(a, b, c, d, 2, 3);
        MD4_R3(d, a, b, c, 10, 9);
        MD4_R3(c, d, a, b, 6, 11);
        MD4_R3(b, c, d, a, 14, 15);
        MD4_R3(a, b, c, d, 1, 3);
        MD4_R3(d, a, b, c, 9, 9);
        MD4_R3(c, d, a, b, 5, 11);
        MD4_R3(b, c, d, a, 13, 15);
        MD4_R3(a, b, c, d, 3, 3);
        MD4_R3(d, a, b, c, 11, 9);
        MD4_R3(c, d, a, b, 7, 11);
        MD4_R3(b, c, d, a, 15, 15);

        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        p += 64;
    }

    memcpy(state, h, sizeof(h));
}

static const uint32_t md4_iv[4] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};

static void md4_final(const struct ccdigest_info *di, ccdigest_ctx_t ctx, unsigned char *out)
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

const struct ccdigest_info ccmd4_di = {
    .output_size = 16,
    .state_size = 16,
    .block_size = 64,
    .oid_size = CCASN1_OID_MD4_LEN,
    .oid = (const unsigned char *)CCASN1_OID_MD4,
    .compress = md4_compress,
    .final = md4_final,
    .initial_state = md4_iv,
};
