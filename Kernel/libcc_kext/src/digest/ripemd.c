/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RIPEMD-160, as the 1996 specification defines it: two parallel lines of 80
 * steps over five 32-bit words, little-endian, with the two lines' results
 * combined rather than concatenated. The step selections below are the
 * specification's r[], r'[], s[] and s'[] tables in its order.
 */

#include <corecrypto/ccasn1.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccripemd.h>

#include "pad.h"

static const unsigned char rl[80] = {
    0,  1, 2,  3, 4,  5,  6, 7,  8, 9,  10, 11, 12, 13, 14, 15, 7,  4,  13, 1,
    10, 6, 15, 3, 12, 0,  9, 5,  2, 14, 11, 8,  3,  10, 14, 4,  9,  15, 8,  1,
    2,  7, 0,  6, 13, 11, 5, 12, 1, 9,  11, 10, 0,  8,  12, 4,  13, 3,  7,  15,
    14, 5, 6,  2, 4,  0,  5, 9,  7, 12, 2,  10, 14, 1,  3,  8,  11, 6,  15, 13,
};

static const unsigned char rr[80] = {
    5,  14, 7,  0,  9,  2,  11, 4,  13, 6, 15, 8, 1,  10, 3,  12, 6, 11, 3, 7,
    0,  13, 5,  10, 14, 15, 8,  12, 4,  9, 1,  2, 15, 5,  1,  3,  7, 14, 6, 9,
    11, 8,  12, 2,  10, 0,  4,  13, 8,  6, 4,  1, 3,  11, 15, 0,  5, 12, 2, 13,
    9,  7,  10, 14, 12, 15, 10, 4,  1,  5, 8,  7, 6,  2,  13, 14, 0, 3,  9, 11,
};

static const unsigned char sl[80] = {
    11, 14, 15, 12, 5, 8,  7,  9,  11, 13, 14, 15, 6,  7,  9,  8,  7,  6,  8,  13,
    11, 9,  7,  15, 7, 12, 15, 9,  11, 7,  13, 12, 11, 13, 6,  7,  14, 9,  13, 15,
    14, 8,  13, 6,  5, 12, 7,  5,  11, 12, 14, 15, 14, 15, 9,  8,  9,  14, 5,  6,
    8,  6,  5,  12, 9, 15, 5,  11, 6,  8,  13, 12, 5,  12, 13, 14, 11, 8,  5,  6,
};

static const unsigned char sr[80] = {
    8,  9,  9,  11, 13, 15, 15, 5, 7,  7,  8,  11, 14, 14, 12, 6,  9,  13, 15, 7,
    12, 8,  9,  11, 7,  7,  12, 7, 6,  15, 13, 11, 9,  7,  15, 11, 8,  6,  6,  14,
    12, 13, 5,  14, 13, 13, 7,  5, 15, 5,  8,  11, 14, 14, 6,  14, 6,  9,  12, 9,
    12, 5,  15, 8,  8,  5,  12, 9, 12, 5,  14, 6,  8,  13, 6,  5,  15, 13, 11, 11,
};

/* The left line's constants, then the right line's (previously sec 3.3). */
static const uint32_t kl[5] = {0x00000000u, 0x5a827999u, 0x6ed9eba1u, 0x8f1bbcdcu, 0xa953fd4eu};
static const uint32_t kr[5] = {0x50a28be6u, 0x5c4dd124u, 0x6d703ef3u, 0x7a6d76e9u, 0x00000000u};

static uint32_t rol32(uint32_t x, unsigned n)
{
    return (x << n) | (x >> (32 - n));
}

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* f1 = x^y^z, f2 = (x&y)|(~x&z), f3 = (x|~y)^z, f4 = (x&z)|(y&~z), f5 = x^(y|~z) */
static uint32_t step_f(unsigned j, uint32_t x, uint32_t y, uint32_t z)
{
    switch (j) {
    case 0:
        return x ^ y ^ z;
    case 1:
        return (x & y) | (~x & z);
    case 2:
        return (x | ~y) ^ z;
    case 3:
        return (x & z) | (y & ~z);
    default:
        return x ^ (y | ~z);
    }
}

static void ripemd160_compress(ccdigest_state_t state, size_t nblocks, const void *data)
{
    uint32_t h[5];
    const unsigned char *p = (const unsigned char *)data;

    memcpy(h, state, sizeof(h));
    for (size_t block = 0; block < nblocks; block++, p += 64) {
        uint32_t x[16];
        uint32_t al = h[0], bl = h[1], cl = h[2], dl = h[3], el = h[4];
        uint32_t ar = h[0], br = h[1], cr = h[2], dr = h[3], er = h[4];

        for (int i = 0; i < 16; i++) {
            x[i] = le32(p + 4 * i);
        }
        for (unsigned j = 0; j < 80; j++) {
            uint32_t t;

            t = rol32(al + step_f(j / 16, bl, cl, dl) + x[rl[j]] + kl[j / 16], sl[j]) + el;
            al = el;
            el = dl;
            dl = rol32(cl, 10);
            cl = bl;
            bl = t;

            /* The right line runs the f functions in the opposite order. */
            t = rol32(ar + step_f(4 - j / 16, br, cr, dr) + x[rr[j]] + kr[j / 16], sr[j]) + er;
            ar = er;
            er = dr;
            dr = rol32(cr, 10);
            cr = br;
            br = t;
        }

        {
            uint32_t t = h[1] + cl + dr;

            h[1] = h[2] + dl + er;
            h[2] = h[3] + el + ar;
            h[3] = h[4] + al + br;
            h[4] = h[0] + bl + cr;
            h[0] = t;
        }
    }
    memcpy(state, h, sizeof(h));
}

static const uint32_t ripemd160_iv[5] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u,
                                         0xc3d2e1f0u};

static void ripemd160_final(const struct ccdigest_info *di, ccdigest_ctx_t ctx, unsigned char *out)
{
    const uint32_t *h;

    cck_digest_pad(di, ctx, 8, 1);
    h = (const uint32_t *)ccdigest_state(di, ctx);
    for (int i = 0; i < 5; i++) {
        out[4 * i] = (unsigned char)h[i];
        out[4 * i + 1] = (unsigned char)(h[i] >> 8);
        out[4 * i + 2] = (unsigned char)(h[i] >> 16);
        out[4 * i + 3] = (unsigned char)(h[i] >> 24);
    }
}

const struct ccdigest_info ccrmd160_di = {
    .output_size = 20,
    .state_size = 20,
    .block_size = 64,
    .oid_size = CCASN1_OID_RIPEMD160_LEN,
    .oid = (const unsigned char *)CCASN1_OID_RIPEMD160,
    .compress = ripemd160_compress,
    .final = ripemd160_final,
    .initial_state = ripemd160_iv,
};
