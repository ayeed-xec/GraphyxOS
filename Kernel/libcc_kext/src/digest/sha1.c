/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* SHA-1 (FIPS 180-4): the compression function `ccsha1_di` runs. */

#include <corecrypto/ccasn1.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha1.h>
#include <stdint.h>

#include "pad.h"

#if defined(__aarch64__) || defined(__x86_64__) || defined(__i386__)
#include "../cpu/cc_cpu.h"
#endif
#if defined(__aarch64__)
void ccsha1_compress_ce(ccdigest_state_t state, size_t nblocks, const void *data);
#elif defined(__x86_64__) || defined(__i386__)
void ccsha1_compress_shani(ccdigest_state_t state, size_t nblocks, const void *data);
int ccsha1_have_shani(void);
#endif

static uint32_t rol(uint32_t x, unsigned n)
{
    return (x << n) | (x >> (32 - n));
}

/* One round, named for the next round's five positions: the moves of the
 * plain form (e = d; d = c; c = rol(b,30); b = a; a = t) disappear. Each
 * macro names its own function so the rotated calls stay right. */
#define SHA1_Q(a, b, c, d, e, i, k)                                                                \
    do {                                                                                           \
        uint32_t t_ = rol(a, 5) + ((d) ^ ((b) & ((c) ^ (d)))) + (e) + (k) + w[i];                  \
        (e) = t_;                                                                                  \
        (b) = rol(b, 30);                                                                          \
    } while (0)

#define SHA1_P(a, b, c, d, e, i, k)                                                                \
    do {                                                                                           \
        uint32_t t_ = rol(a, 5) + ((b) ^ (c) ^ (d)) + (e) + (k) + w[i];                            \
        (e) = t_;                                                                                  \
        (b) = rol(b, 30);                                                                          \
    } while (0)

#define SHA1_M(a, b, c, d, e, i, k)                                                                \
    do {                                                                                           \
        uint32_t t_ = rol(a, 5) + (((b) & (c)) | ((d) & ((b) | (c)))) + (e) + (k) + w[i];          \
        (e) = t_;                                                                                  \
        (b) = rol(b, 30);                                                                          \
    } while (0)

#define SHA1_5(fn, a, b, c, d, e, i, k)                                                            \
    do {                                                                                           \
        fn(a, b, c, d, e, (i) + 0, k);                                                             \
        fn(e, a, b, c, d, (i) + 1, k);                                                             \
        fn(d, e, a, b, c, (i) + 2, k);                                                             \
        fn(c, d, e, a, b, (i) + 3, k);                                                             \
        fn(b, c, d, e, a, (i) + 4, k);                                                             \
    } while (0)

static void sha1_compress(ccdigest_state_t state, size_t nblocks, const void *data)
{
#if defined(__aarch64__)
    if (cc_cpu_has(CC_CPU_ARM_SHA1)) {
        ccsha1_compress_ce(state, nblocks, data);
        return;
    }
#elif defined(__x86_64__) || defined(__i386__)
    if (ccsha1_have_shani()) {
        ccsha1_compress_shani(state, nblocks, data);
        return;
    }
#endif
    uint32_t h[5];
    const unsigned char *p = (const unsigned char *)data;

    memcpy(h, state, sizeof(h));
    for (size_t block = 0; block < nblocks; block++, p += 64) {
        uint32_t w[80];
        uint32_t a, b, c, d, e;

        for (int i = 0; i < 16; i++) {
            w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 |
                   (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
        }
        for (int i = 16; i < 80; i++) {
            w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }

        a = h[0];
        b = h[1];
        c = h[2];
        d = h[3];
        e = h[4];
        for (int i = 0; i < 20; i += 5) {
            SHA1_5(SHA1_Q, a, b, c, d, e, i, 0x5a827999u);
        }
        for (int i = 20; i < 40; i += 5) {
            SHA1_5(SHA1_P, a, b, c, d, e, i, 0x6ed9eba1u);
        }
        for (int i = 40; i < 60; i += 5) {
            SHA1_5(SHA1_M, a, b, c, d, e, i, 0x8f1bbcdcu);
        }
        for (int i = 60; i < 80; i += 5) {
            SHA1_5(SHA1_P, a, b, c, d, e, i, 0xca62c1d6u);
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
    }
    memcpy(state, h, sizeof(h));
}

/* FIPS 180-4 §5.3.1: the five words `state` starts from. */
static const uint32_t sha1_iv[5] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u,
                                    0xc3d2e1f0u};

static void sha1_final(const struct ccdigest_info *di, ccdigest_ctx_t ctx, unsigned char *out)
{
    const uint32_t *h;

    cck_digest_pad(di, ctx, 8, 0);
    h = (const uint32_t *)ccdigest_state(di, ctx);
    for (int i = 0; i < 5; i++) {
        out[4 * i] = (unsigned char)(h[i] >> 24);
        out[4 * i + 1] = (unsigned char)(h[i] >> 16);
        out[4 * i + 2] = (unsigned char)(h[i] >> 8);
        out[4 * i + 3] = (unsigned char)h[i];
    }
}

const struct ccdigest_info ccsha1_ltc_di = {
    .output_size = CCSHA1_OUTPUT_SIZE,
    .state_size = CCSHA1_STATE_SIZE,
    .block_size = CCSHA1_BLOCK_SIZE,
    .oid_size = CCASN1_OID_SHA1_LEN,
    .oid = (const unsigned char *)CCASN1_OID_SHA1,
    .compress = sha1_compress,
    .final = sha1_final,
    .initial_state = sha1_iv,
};

const struct ccdigest_info *cckeckext_sha1_di(void)
{
    return &ccsha1_ltc_di;
}

#if !defined(KERNEL) && !defined(__KERNEL__)
const struct ccdigest_info *ccsha1_di(void)
{
    return cckeckext_sha1_di();
}
#endif
