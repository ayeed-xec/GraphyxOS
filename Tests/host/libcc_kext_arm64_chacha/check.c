/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The arm64 NEON ChaCha20 and Poly1305 units against the portable oracles in
 * Kernel/libcc_kext/src/modes. The RFC 8439 known answers (§2.3.2 block,
 * §2.4.2 stream, §2.5.2 tag) prove the vectors themselves; everything else
 * compares the accelerated path with the portable one: the context after each
 * call (so a keystream tail or an accumulator limb cannot drift), the counter
 * limit, split calls, in-place ChaCha20, and 200 randomised key/nonce/counter/
 * length combinations over the block-size edges.
 */

#include <corecrypto/cc_priv.h>
#include <corecrypto/cchacha.h>
#include <corecrypto/ccpoly1305.h>

#include <stdio.h>
#include <string.h>
#include <time.h>

#define MAXBYTES 4096

/* Implemented in Kernel/libcc_kext/src/arch/arm64, not in a public header. */
extern void ccchacha20_blocks4_neon(const uint32_t state[CCCHACHA20_STATE_WORDS], void *out);
extern int ccchacha20_crypt_neon(struct ccchacha20_ctx *ctx, size_t nbytes, const void *in,
                                 void *out);
extern void ccpoly1305_update_neon(struct ccpoly1305_ctx *ctx, size_t nbytes, const void *data);

static int failed;
static int passed;

static void expect_true(const char *what, int condition)
{
    if (condition) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s: did not hold\n", what);
        failed++;
    }
}

static void expect_bytes(const char *what, unsigned iter, size_t len, const unsigned char *want,
                         const unsigned char *got, size_t n)
{
    if (memcmp(want, got, n) == 0) {
        passed++;
    }
    else {
        size_t at = 0;

        while (at < n && want[at] == got[at]) {
            at++;
        }
        fprintf(stderr, "  %s: iteration %u, %zu-byte message, first difference at byte %zu\n",
                what, iter, len, at);
        failed++;
    }
}

static int chacha_ctx_equal(const struct ccchacha20_ctx *a, const struct ccchacha20_ctx *b)
{
    return memcmp(a->state, b->state, sizeof(a->state)) == 0 &&
           memcmp(a->keystream, b->keystream, sizeof(a->keystream)) == 0 &&
           a->blocks == b->blocks && a->used == b->used && a->flags == b->flags;
}

static int poly_ctx_equal(const struct ccpoly1305_ctx *a, const struct ccpoly1305_ctx *b)
{
    return memcmp(a->r, b->r, sizeof(a->r)) == 0 && memcmp(a->h, b->h, sizeof(a->h)) == 0 &&
           memcmp(a->pad, b->pad, sizeof(a->pad)) == 0 && a->used == b->used;
}

static unsigned char nibble(char c)
{
    return (c <= '9') ? (unsigned char)(c - '0') : (unsigned char)(c - 'a' + 10);
}

static size_t unhex(const char *s, unsigned char *out)
{
    size_t n = 0;

    while (s[0] != 0 && s[1] != 0) {
        out[n++] = (unsigned char)((nibble(s[0]) << 4) | nibble(s[1]));
        s += 2;
    }
    return n;
}

static uint64_t rng = 0x243f6a8885a308d3ULL;

static uint64_t rnd64(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return rng;
}

static uint32_t rnd32(void)
{
    return (uint32_t)(rnd64() >> 32);
}

static void rnd_bytes(unsigned char *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        p[i] = (unsigned char)rnd64();
    }
}

/* One block from each of four counters, serialised, as the portable code does. */
static void portable_blocks4(const uint32_t state[CCCHACHA20_STATE_WORDS], unsigned char *out)
{
    uint32_t s[CCCHACHA20_STATE_WORDS];

    memcpy(s, state, sizeof(s));
    for (unsigned b = 0; b < 4; b++) {
        ccchacha20_block(s, out + b * CCCHACHA20_BLOCK_SIZE);
        s[12]++;
    }
}

static void test_rfc_vectors(void)
{
    unsigned char key[32], nonce[12], state[CCCHACHA20_STATE_WORDS * 4], want[256], got[256];
    unsigned char out[MAXBYTES];
    struct ccchacha20_ctx ctx;
    size_t n;

    /* §2.3.2: the block function at counter 1. */
    unhex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", key);
    unhex("000000090000004a00000000", nonce);
    ccchacha20_setup_state((uint32_t *)state, key, 1, nonce);
    n = unhex("10f1e7e4d13b5915500fdd1fa32071c4c7d1f4c733c068030422aa9ac3d46c4e"
              "d2826446079faa0914c2d705d98b02a2b5129cd1de164eb9cbd083e8a2503c4e",
              want);
    ccchacha20_blocks4_neon((const uint32_t *)state, got);
    expect_bytes("§2.3.2 NEON block 1", 0, CCCHACHA20_BLOCK_SIZE, want, got, n);

    /* Four blocks in lockstep, at the start and at the very top of the counter. */
    {
        static const uint32_t counters[] = {0, 1, 0xfffffffcu};

        for (unsigned i = 0; i < sizeof(counters) / sizeof(counters[0]); i++) {
            ccchacha20_setup_state((uint32_t *)state, key, counters[i], nonce);
            portable_blocks4((const uint32_t *)state, want);
            ccchacha20_blocks4_neon((const uint32_t *)state, got);
            expect_bytes("§2.3.2 NEON four blocks", counters[i], 4 * CCCHACHA20_BLOCK_SIZE, want,
                         got, 4 * CCCHACHA20_BLOCK_SIZE);
        }
    }

    /* §2.4.2: 114 bytes of stream cipher from counter 1. */
    unhex("000000000000004a00000000", nonce);
    expect_true("§2.4.2 init", ccchacha20_init(&ctx, 32, key) == 0);
    expect_true("§2.4.2 nonce", ccchacha20_set_nonce(&ctx, nonce) == 0);
    expect_true("§2.4.2 counter", ccchacha20_set_counter(&ctx, 1) == 0);
    expect_true("§2.4.2 NEON crypt",
                ccchacha20_crypt_neon(&ctx, 114,
                                      "Ladies and Gentlemen of the class of '99: If I could offer "
                                      "you only one tip for the future, sunscreen would be it.",
                                      out) == 0);
    n = unhex("6e2e359a2568f98041ba0728dd0d6981e97e7aec1d4360c20a27afccfd9fae0bf91b65c5524733ab"
              "8f593dabcd62b3571639d624e65152ab8f530c359f0861d807ca0dbf500d6a6156a38e088a22b65e"
              "52bc514d16ccf806818ce91ab77937365af90bbf74a35be6b40b8eedf2785e42874d",
              want);
    expect_bytes("§2.4.2 NEON ciphertext", 0, 114, want, out, n);

    /* §2.5.2: the tag of the RFC's 34-byte message. */
    {
        struct ccpoly1305_ctx pctx;
        static const char msg[] = "Cryptographic Forum Research Group";

        unhex("85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b", key);
        ccpoly1305_init(&pctx, key);
        ccpoly1305_update_neon(&pctx, 34, msg);
        ccpoly1305_finalize(&pctx, out);
        n = unhex("a8061dc1305136c6c22b8baf0c0127a9", want);
        expect_bytes("§2.5.2 NEON tag", 0, 34, want, out, n);

        /* And split, since the NEON update buffers the same way. */
        ccpoly1305_init(&pctx, key);
        ccpoly1305_update_neon(&pctx, 1, msg);
        ccpoly1305_update_neon(&pctx, 33, msg + 1);
        ccpoly1305_finalize(&pctx, out);
        expect_bytes("§2.5.2 NEON tag, split", 0, 34, want, out, n);
    }
}

static void test_counter_limit(void)
{
    struct ccchacha20_ctx pctx, nctx;
    unsigned char key[32] = {0}, pout[256], nout[256];
    int prc, nrc;

    expect_true("limit init", ccchacha20_init(&pctx, 32, key) == 0);
    expect_true("limit init", ccchacha20_init(&nctx, 32, key) == 0);
    expect_true("top counter", ccchacha20_set_counter(&pctx, 0xffffffffu) == 0);
    expect_true("top counter", ccchacha20_set_counter(&nctx, 0xffffffffu) == 0);
    memset(pout, 0xa5, sizeof(pout));
    memset(nout, 0xa5, sizeof(nout));
    expect_true("last block", ccchacha20_crypt(&pctx, CCCHACHA20_BLOCK_SIZE, pout, pout) == 0);
    expect_true("last block", ccchacha20_crypt_neon(&nctx, CCCHACHA20_BLOCK_SIZE, nout, nout) == 0);
    expect_bytes("top counter output", 0xffffffffu, CCCHACHA20_BLOCK_SIZE, pout, nout,
                 CCCHACHA20_BLOCK_SIZE);
    expect_true("wrap refused", ccchacha20_crypt(&pctx, 1, pout, pout) == CCERR_PARAMETER);
    expect_true("wrap refused", ccchacha20_crypt_neon(&nctx, 1, nout, nout) == CCERR_PARAMETER);
    expect_true("context after refusal", chacha_ctx_equal(&pctx, &nctx));

    /* Four blocks starting at 2^32-4 exactly fit; they must use the NEON path
     * and nothing may be generated past 2^32-1. */
    expect_true("near-top init", ccchacha20_init(&pctx, 32, key) == 0);
    expect_true("near-top init", ccchacha20_init(&nctx, 32, key) == 0);
    ccchacha20_set_counter(&pctx, 0xfffffffcu);
    ccchacha20_set_counter(&nctx, 0xfffffffcu);
    memset(pout, 0x5a, sizeof(pout));
    memset(nout, 0x5a, sizeof(nout));
    expect_true("four at the top",
                ccchacha20_crypt(&pctx, 4 * CCCHACHA20_BLOCK_SIZE, pout, pout) == 0);
    expect_true("four at the top",
                ccchacha20_crypt_neon(&nctx, 4 * CCCHACHA20_BLOCK_SIZE, nout, nout) == 0);
    expect_bytes("four at the top output", 0xfffffffcu, 4 * CCCHACHA20_BLOCK_SIZE, pout, nout,
                 4 * CCCHACHA20_BLOCK_SIZE);
    expect_true("context after four", chacha_ctx_equal(&pctx, &nctx));
    expect_true("next byte refused", ccchacha20_crypt(&pctx, 1, pout, pout) == CCERR_PARAMETER);
    expect_true("next byte refused",
                ccchacha20_crypt_neon(&nctx, 1, nout, nout) == CCERR_PARAMETER);
    expect_true("context after next byte", chacha_ctx_equal(&pctx, &nctx));

    /* A group straddling the top is left to the scalar loop, which refuses it
     * after the blocks that do fit. Both paths must stop at the same point. */
    expect_true("straddle init", ccchacha20_init(&pctx, 32, key) == 0);
    expect_true("straddle init", ccchacha20_init(&nctx, 32, key) == 0);
    ccchacha20_set_counter(&pctx, 0xfffffffeu);
    ccchacha20_set_counter(&nctx, 0xfffffffeu);
    memset(pout, 0x11, sizeof(pout));
    memset(nout, 0x11, sizeof(nout));
    prc = ccchacha20_crypt(&pctx, 4 * CCCHACHA20_BLOCK_SIZE, pout, pout);
    nrc = ccchacha20_crypt_neon(&nctx, 4 * CCCHACHA20_BLOCK_SIZE, nout, nout);
    expect_true("straddle refused", prc == CCERR_PARAMETER && nrc == CCERR_PARAMETER);
    expect_bytes("straddle output", 0xfffffffeu, 2 * CCCHACHA20_BLOCK_SIZE, pout, nout,
                 2 * CCCHACHA20_BLOCK_SIZE);
    expect_true("straddle context", chacha_ctx_equal(&pctx, &nctx));
}

static void test_split_stream(void)
{
    static const size_t splits[] = {7, 1, 256, 63, 697};
    unsigned char key[32], nonce[12], plain[MAXBYTES], pout[MAXBYTES], nout[MAXBYTES];
    struct ccchacha20_ctx pctx, nctx;
    struct ccpoly1305_ctx ppoly, npoly;
    unsigned char ptag[16], ntag[16];
    size_t at = 0;

    rnd_bytes(key, sizeof(key));
    rnd_bytes(nonce, sizeof(nonce));
    rnd_bytes(plain, sizeof(plain));

    expect_true("split init", ccchacha20_init(&pctx, 32, key) == 0);
    expect_true("split init", ccchacha20_init(&nctx, 32, key) == 0);
    ccchacha20_set_nonce(&pctx, nonce);
    ccchacha20_set_nonce(&nctx, nonce);
    ccchacha20_set_counter(&pctx, 9);
    ccchacha20_set_counter(&nctx, 9);
    for (unsigned i = 0; i < sizeof(splits) / sizeof(splits[0]); i++) {
        size_t take = splits[i];

        expect_true("split crypt", ccchacha20_crypt(&pctx, take, plain + at, pout + at) == 0);
        expect_true("split crypt", ccchacha20_crypt_neon(&nctx, take, plain + at, nout + at) == 0);
        at += take;
    }
    expect_bytes("split output", 0, 1024, pout, nout, 1024);
    expect_true("split context", chacha_ctx_equal(&pctx, &nctx));

    /* Poly1305 through the same boundaries; the accumulator must match after
     * each call, not only at finalize. */
    ccpoly1305_init(&ppoly, key);
    ccpoly1305_init(&npoly, key);
    at = 0;
    for (unsigned i = 0; i < sizeof(splits) / sizeof(splits[0]); i++) {
        ccpoly1305_update(&ppoly, splits[i], plain + at);
        ccpoly1305_update_neon(&npoly, splits[i], plain + at);
        at += splits[i];
        expect_true("split poly accumulator", poly_ctx_equal(&ppoly, &npoly));
    }
    ccpoly1305_finalize(&ppoly, ptag);
    ccpoly1305_finalize(&npoly, ntag);
    expect_bytes("split poly tag", 0, 1024, ptag, ntag, 16);
}

static void test_randomised(void)
{
    static const size_t lengths[] = {0, 1, 63, 64, 65, 255, 1024, 4096};
    struct ccchacha20_ctx pctx, nctx;
    struct ccpoly1305_ctx ppoly, npoly;
    unsigned char key[32], nonce[12], plain[MAXBYTES], pout[MAXBYTES], nout[MAXBYTES];
    unsigned char ptag[16], ntag[16];

    for (unsigned iter = 0; iter < 200; iter++) {
        size_t len = lengths[iter % (sizeof(lengths) / sizeof(lengths[0]))];
        uint32_t counter = rnd32() % 0xfffff000u;
        int ok = 1;

        rnd_bytes(key, sizeof(key));
        rnd_bytes(nonce, sizeof(nonce));
        rnd_bytes(plain, len);

        ccchacha20_init(&pctx, 32, key);
        ccchacha20_init(&nctx, 32, key);
        ccchacha20_set_nonce(&pctx, nonce);
        ccchacha20_set_nonce(&nctx, nonce);
        ccchacha20_set_counter(&pctx, counter);
        ccchacha20_set_counter(&nctx, counter);
        if (iter % 5 == 0) {
            /* In place: ciphertext replaces plaintext in the same buffer. */
            memcpy(nout, plain, len);
            ok &= ccchacha20_crypt(&pctx, len, plain, pout) == 0;
            ok &= ccchacha20_crypt_neon(&nctx, len, nout, nout) == 0;
        }
        else {
            ok &= ccchacha20_crypt(&pctx, len, plain, pout) == 0;
            ok &= ccchacha20_crypt_neon(&nctx, len, plain, nout) == 0;
        }
        ok &= memcmp(pout, nout, len) == 0;
        ok &= chacha_ctx_equal(&pctx, &nctx);
        expect_bytes("random ChaCha20", iter, len, pout, nout, len);

        /* Split the same message into up to three pieces for Poly1305. */
        ccpoly1305_init(&ppoly, key);
        ccpoly1305_init(&npoly, key);
        {
            size_t a = len == 0 ? 0 : (size_t)(rnd32() % (uint32_t)(len + 1));
            size_t b = len == 0 ? 0 : (size_t)(rnd32() % (uint32_t)(len - a + 1));

            ccpoly1305_update(&ppoly, a, plain);
            ccpoly1305_update_neon(&npoly, a, plain);
            ccpoly1305_update(&ppoly, b, plain + a);
            ccpoly1305_update_neon(&npoly, b, plain + a);
            ccpoly1305_update(&ppoly, len - a - b, plain + a + b);
            ccpoly1305_update_neon(&npoly, len - a - b, plain + a + b);
        }
        ok &= poly_ctx_equal(&ppoly, &npoly);
        ccpoly1305_finalize(&ppoly, ptag);
        ccpoly1305_finalize(&npoly, ntag);
        ok &= memcmp(ptag, ntag, 16) == 0;
        if (ok) {
            passed++;
        }
        else {
            fprintf(stderr, "  random Poly1305: iteration %u, %zu-byte message\n", iter, len);
            failed++;
        }
    }
}

static double now_seconds(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* Under qemu this measures the emulator, not a Cortex; reported as such. */
static void bench(void)
{
    enum { BENCH_BYTES = 4 * 1024 * 1024, REPS = 3 };
    static unsigned char in[BENCH_BYTES], out[BENCH_BYTES];
    struct ccchacha20_ctx ctx;
    double best_scalar = 1e9, best_neon = 1e9;

    memset(in, 0x3c, sizeof(in));
    for (unsigned r = 0; r < REPS; r++) {
        double t0, t1;

        ccchacha20_init(&ctx, 32, in);
        ccchacha20_set_nonce(&ctx, in + 32);
        ccchacha20_set_counter(&ctx, 0);
        t0 = now_seconds();
        ccchacha20_crypt(&ctx, BENCH_BYTES, in, out);
        t1 = now_seconds();
        if (t1 - t0 < best_scalar) {
            best_scalar = t1 - t0;
        }

        ccchacha20_init(&ctx, 32, in);
        ccchacha20_set_nonce(&ctx, in + 32);
        ccchacha20_set_counter(&ctx, 0);
        t0 = now_seconds();
        ccchacha20_crypt_neon(&ctx, BENCH_BYTES, in, out);
        t1 = now_seconds();
        if (t1 - t0 < best_neon) {
            best_neon = t1 - t0;
        }
    }
    printf("bench (qemu model, not silicon): NEON %.1f MiB/s, portable %.1f MiB/s\n",
           (double)BENCH_BYTES / best_neon / (1024.0 * 1024.0),
           (double)BENCH_BYTES / best_scalar / (1024.0 * 1024.0));
}

int main(void)
{
    test_rfc_vectors();
    test_counter_limit();
    test_split_stream();
    test_randomised();
    bench();

    printf("libcc_kext_arm64_chacha: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
