/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SHA-1 on the SHA extensions (src/digest/sha1_shani.c) against an independent
 * implementation: FIPS 180-4 digests through the public interface, the
 * compression function compared block for block with a plain 80-round
 * reference, the streaming boundaries, and the two degenerate calls.
 *
 * The reference below is written from the standard, not from the unit under
 * test; it is the oracle, so the comparison is meaningful.
 */

#include <corecrypto/ccdigest.h>
#include <corecrypto/ccsha1.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int passed;
static int failed;

static void check(int ok, const char *what)
{
    if (ok) {
        passed++;
    }
    else {
        failed++;
        printf("FAIL %s\n", what);
    }
}

/* Declared with the state as a plain pointer: the unit takes ccdigest_state_t
 * and casts it to the five words, and the test holds those words directly. */
void ccsha1_compress_shani(void *state, size_t nblocks, const void *data);
int ccsha1_have_shani(void);

static uint32_t rol32(uint32_t x, unsigned n)
{
    return (x << n) | (x >> (32 - n));
}

/* FIPS 180-4 section 6.1.2, straight transcription. */
static void reference_compress(uint32_t h[5], const unsigned char *block)
{
    uint32_t w[80];
    uint32_t a, b, c, d, e;

    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[4 * i] << 24) | ((uint32_t)block[4 * i + 1] << 16) |
               ((uint32_t)block[4 * i + 2] << 8) | (uint32_t)block[4 * i + 3];
    }
    for (int i = 16; i < 80; i++) {
        w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }

    a = h[0];
    b = h[1];
    c = h[2];
    d = h[3];
    e = h[4];

    for (int i = 0; i < 80; i++) {
        uint32_t f, k, t;

        if (i < 20) {
            f = (b & c) | (~b & d);
            k = 0x5a827999u;
        }
        else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ed9eba1u;
        }
        else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8f1bbcdcu;
        }
        else {
            f = b ^ c ^ d;
            k = 0xca62c1d6u;
        }
        t = rol32(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rol32(b, 30);
        b = a;
        a = t;
    }

    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
}

static uint32_t rng_state = 0x12345678u;

static uint32_t rng_next(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

static void hex(const uint8_t *in, char *out, size_t n)
{
    static const char digits[] = "0123456789abcdef";

    for (size_t i = 0; i < n; i++) {
        out[2 * i] = digits[in[i] >> 4];
        out[2 * i + 1] = digits[in[i] & 0xf];
    }
    out[2 * n] = '\0';
}

static void digest_of(const struct ccdigest_info *di, const uint8_t *msg, size_t len, uint8_t *out)
{
    ccdigest_ctx_t ctx = malloc(ccdigest_di_size(di));
    ccdigest_init(di, ctx);
    ccdigest_update(di, ctx, len, msg);
    ccdigest_final(di, ctx, out);
    memset(ctx, 0, ccdigest_di_size(di));
    free(ctx);
}

int main(void)
{
    const struct ccdigest_info *di = ccsha1_di();
    uint8_t out[20];
    char got[41];

    /* FIPS 180-4 appendix B vectors through the public interface. */
    {
        static const uint8_t abc[] = {'a', 'b', 'c'};

        digest_of(di, abc, sizeof abc, out);
        hex(out, got, 20);
        check(strcmp(got, "a9993e364706816aba3e25717850c26c9cd0d89d") == 0, "SHA-1(abc)");
    }
    {
        static const uint8_t two[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";

        digest_of(di, two, sizeof two - 1, out);
        hex(out, got, 20);
        check(strcmp(got, "84983e441c3bd26ebaae4aa1f95129e5e54670f1") == 0, "SHA-1(abcdbcde...)");
    }
    {
        uint8_t *million = malloc(1000000);

        memset(million, 'a', 1000000);
        digest_of(di, million, 1000000, out);
        hex(out, got, 20);
        check(strcmp(got, "34aa973cd4c4daa4f61eeb2bdbad27316534016f") == 0, "SHA-1(1e6 a)");
        free(million);
    }

    /* Compression function against the reference, chained over 300 blocks. */
    {
        uint32_t hshani[5] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u};
        uint32_t href[5];
        uint8_t buf[64];
        int disagree = 0;
        int first = -1;

        memcpy(href, hshani, sizeof href);

        for (int block = 0; block < 300; block++) {
            for (int i = 0; i < 64; i++) {
                buf[i] = (uint8_t)(rng_next() >> 24);
            }
            ccsha1_compress_shani(hshani, 1, buf);
            reference_compress(href, buf);
            if (memcmp(hshani, href, sizeof href) != 0 && disagree == 0) {
                disagree = 1;
                first = block;
            }
        }
        if (disagree) {
            printf("first divergence at block %d\n", first);
        }
        check(!disagree, "shani compression matches the reference over 300 blocks");
    }

    /* Several blocks in one call must equal the same blocks one at a time. */
    {
        uint32_t chain[5] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u};
        uint32_t single[5];
        uint8_t buf[64 * 5];

        for (int i = 0; i < (int)sizeof buf; i++) {
            buf[i] = (uint8_t)(rng_next() >> 24);
        }
        memcpy(single, chain, sizeof single);
        ccsha1_compress_shani(chain, 5, buf);
        for (int i = 0; i < 5; i++) {
            ccsha1_compress_shani(single, 1, buf + 64 * i);
        }
        check(memcmp(chain, single, sizeof chain) == 0, "five blocks in one call");
    }

    /* nblocks == 0 must leave the state alone. */
    {
        uint32_t state[5] = {1, 2, 3, 4, 5};
        uint32_t copy[5];

        memcpy(copy, state, sizeof state);
        ccsha1_compress_shani(state, 0, NULL);
        check(memcmp(state, copy, sizeof state) == 0, "zero blocks leaves the state");
    }

    /* Streaming at every split point of a 130-byte message. */
    {
        uint8_t msg[130];
        uint8_t whole[20];
        int ok = 1;

        for (int i = 0; i < (int)sizeof msg; i++) {
            msg[i] = (uint8_t)(rng_next() >> 24);
        }
        digest_of(di, msg, sizeof msg, whole);
        for (size_t split = 0; split <= sizeof msg; split++) {
            ccdigest_ctx_t ctx = malloc(ccdigest_di_size(di));
            uint8_t part[20];

            ccdigest_init(di, ctx);
            ccdigest_update(di, ctx, split, msg);
            ccdigest_update(di, ctx, sizeof msg - split, msg + split);
            ccdigest_final(di, ctx, part);
            if (memcmp(part, whole, 20) != 0) {
                ok = 0;
            }
            memset(ctx, 0, ccdigest_di_size(di));
            free(ctx);
        }
        check(ok, "every streaming split gives the whole-message digest");
    }

    /* Report which path was measured, so a silent fallback is visible. */
    printf("SHA-NI %s on this host\n", ccsha1_have_shani() ? "present" : "absent");

    printf("libcc_kext_sha1_shani: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
