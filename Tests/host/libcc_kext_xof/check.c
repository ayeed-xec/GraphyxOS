/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ccxof: the state machine must agree with the one-shot SHAKE in every
 * dimension that can drift — output continuation across calls, absorption in
 * awkward chunk sizes, the squeeze/absorb phase boundary, context clearing,
 * and both rates against FIPS 202 example outputs (checked through ccshake,
 * whose own suite pins those examples against the standard).
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccsha3.h>
#include <corecrypto/ccxof.h>
#include <stdio.h>
#include <string.h>

static int failures;
static int checks;

static void expect(const char *what, int ok)
{
    checks++;

    if (!ok) {
        fprintf(stderr, "libcc_kext_xof: FAIL: %s\n", what);
        failures++;
    }
}

static const unsigned char abc[3] = {'a', 'b', 'c'};

/* FIPS 202 examples, pinned independently in the SHA-3 suite. */
static const unsigned char shake128_abc_32[32] = {
    0x58, 0x81, 0x09, 0x2d, 0xd8, 0x18, 0xbf, 0x5c, 0xf8, 0xa3, 0xdd, 0xb7, 0x93, 0xfb, 0xcb, 0xa7,
    0x40, 0x97, 0xd5, 0xc5, 0x26, 0xa6, 0xd3, 0x5f, 0x97, 0xb8, 0x33, 0x51, 0x94, 0x0f, 0x2c, 0xc8};

static void check_against_shake(void)
{
    unsigned char got[32], via_shake[32];
    const struct ccxof_info *xi = ccxof_shake128_info();
    struct ccxof_ctx ctx;

    ccxof(xi, sizeof got, got, sizeof abc, abc);
    expect("one-shot shake128(abc) 32", memcmp(got, shake128_abc_32, sizeof got) == 0);

    ccshake128(sizeof via_shake, via_shake, sizeof abc, abc);
    expect("one-shot equals ccshake128", memcmp(got, via_shake, sizeof got) == 0);

    /* Streaming: absorb in two pieces, squeeze in three — same stream. */
    ccxof_init(xi, &ctx);
    ccxof_absorb(xi, &ctx, 1, abc);
    ccxof_absorb(xi, &ctx, 2, abc + 1);
    expect("not squeezing before output", ccxof_squeezing(xi, &ctx) == 0);
    ccxof_squeeze(xi, &ctx, 7, got);
    expect("squeezing after first output", ccxof_squeezing(xi, &ctx) != 0);
    ccxof_squeeze(xi, &ctx, 11, got + 7);
    ccxof_squeeze(xi, &ctx, 14, got + 18);
    expect("streamed equals one-shot", memcmp(got, shake128_abc_32, sizeof got) == 0);
}

/* Rate-256 instance and the clear-on-exit path. */
static void check_shake256_and_clear(void)
{
    const struct ccxof_info *xi = ccxof_shake256_info();
    struct ccxof_ctx ctx;
    unsigned char a[64], b[64], seed[136];

    memset(seed, 0x5a, sizeof seed);
    ccxof(xi, sizeof a, a, sizeof seed, seed);
    ccshake256(sizeof b, b, sizeof seed, seed);
    expect("one-shot shake256 equals ccshake256", memcmp(a, b, sizeof a) == 0);

    /* A different rate must not produce the same stream. */
    {
        unsigned char c[64];

        ccxof(ccxof_shake128_info(), sizeof c, c, sizeof seed, seed);
        expect("rates diverge", memcmp(a, c, sizeof c) != 0);
    }

    /* Zero-length absorb is legal and changes nothing. */
    ccxof_init(xi, &ctx);
    ccxof_absorb(xi, &ctx, 0, seed);
    ccxof_squeeze(xi, &ctx, sizeof a, a);
    ccxof_init(xi, &ctx);
    ccxof_squeeze(xi, &ctx, sizeof b, b);
    expect("zero-length absorb is identity", memcmp(a, b, sizeof a) == 0);

    ccxof_init(xi, &ctx);
    ccxof_absorb(xi, &ctx, sizeof seed, seed);
    ccxof_squeeze(xi, &ctx, sizeof b, b);
    CCXOF_CTX_CLEAR(xi, ctx);
    {
        const unsigned char zero[sizeof ctx] = {0};

        expect("context clear zeroes", memcmp(&ctx, zero, sizeof ctx) == 0);
    }
}

int main(void)
{
    check_against_shake();
    check_shake256_and_clear();

    printf("libcc_kext_xof: %d passed, %d failed\n", checks - failures, failures);

    return failures != 0;
}
