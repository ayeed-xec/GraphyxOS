/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * cche (BFV) against the scheme's own algebra: the round trip, homomorphic
 * add, homomorphic plaintext multiply, a depth-3 chain of those, and every
 * refusal the header promises. Apple ships no vectors for cche, so the
 * standard is the construction's arithmetic, as with SAE and CKG.
 */

#include <corecrypto/cche.h>

#include <stdio.h>
#include <string.h>

#define EXPECTED_CHECKS 63

static int passed;
static int failed;

static void check(int ok, const char *what)
{
    if (ok) {
        passed++;
    }
    else {
        failed++;
        fprintf(stderr, "  %s\n", what);
    }
}

/* degree, q (prime, 1 mod 2n), t. q/t is large enough that the noise a
 * plaintext multiply carries stays under Delta/2. */
static const struct {
    uint32_t degree;
    uint64_t q;
    uint64_t t;
} sets[] = {
    {8, 1073750017, 64},
    {64, 1073750017, 257},
    {256, 1073750017, 4096},
};

static uint64_t seed_words[3][CCHE_MAX_DEGREE / 2];

static void seeds_init(void)
{
    for (uint64_t s = 0; s < 3; s++) {
        uint64_t w = 0x9E3779B97F4A7C15ULL * (s + 1u);

        for (uint32_t i = 0; i < CCHE_MAX_DEGREE / 2; i++) {
            w ^= w << 13;
            w ^= w >> 7;
            w ^= w << 17;
            seed_words[s][i] = w;
        }
    }
}

static void run_set(int si)
{
    uint32_t n = sets[si].degree;
    uint64_t q = sets[si].q;
    uint64_t t = sets[si].t;
    struct cche_ctx ctx;
    uint64_t secret[CCHE_MAX_DEGREE];
    uint64_t pub_a[CCHE_MAX_DEGREE];
    uint64_t pub_b[CCHE_MAX_DEGREE];
    uint64_t noises[3] = {1, 2, 3};
    struct cche_ct ct, ct2, sum, prod, chain;
    uint64_t m;

    if (cche_ctx_init(&ctx, n, q, t) != 0) {
        check(0, "ctx_init refuses a legal set");
        return;
    }
    check(1, "ctx_init takes a legal set");

    cche_ternary_from_seed(seed_words[si], n, q, secret);
    check(cche_make_pub(&ctx, secret, pub_a, pub_b) == 0, "make_pub");

    /* Round trip, including 0, 1 and t-1. */
    {
        uint64_t wants[4];

        wants[0] = 0;
        wants[1] = 1;
        wants[2] = (7 < t) ? 7 : 1;
        wants[3] = t - 1;
        for (uint32_t c = 0; c < 4; c++) {
            if (cche_encrypt(&ctx, pub_a, pub_b, wants[c], 2, noises, &ct) != 0) {
                check(0, "encrypt refuses a legal call");
                return;
            }
            check(cche_decrypt(&ctx, secret, &ct, &m) == 0 && m == wants[c], "round trip decrypts");
        }
    }

    /* Add of two ciphertexts. */
    {
        uint64_t m1 = 3 % t, m2 = 5 % t;

        check(cche_encrypt(&ctx, pub_a, pub_b, m1, 2, noises, &ct) == 0, "encrypt for add");
        check(cche_encrypt(&ctx, pub_a, pub_b, m2, 2, noises, &ct2) == 0, "encrypt for add 2");
        check(cche_add(&ctx, &sum, &ct, &ct2) == 0, "add runs");
        check(cche_decrypt(&ctx, secret, &sum, &m) == 0 && m == (m1 + m2) % t,
              "add decrypts to sum");
    }

    /* Plaintext multiply, then a depth-3 chain of add and mul. */
    {
        uint64_t m1 = 3 % t, k = 2 % t;

        check(cche_mul(&ctx, &prod, &ct, k) == 0, "mul runs");
        check(cche_decrypt(&ctx, secret, &prod, &m) == 0 && m == (m1 * k) % t,
              "mul decrypts to product");
        check(cche_add(&ctx, &chain, &prod, &ct) == 0, "add after mul runs");
        check(cche_decrypt(&ctx, secret, &chain, &m) == 0 && m == (m1 * k + m1) % t,
              "depth-2 chain decrypts");
        check(cche_mul(&ctx, &chain, &chain, k) == 0, "second mul runs");
        check(cche_decrypt(&ctx, secret, &chain, &m) == 0 && m == ((m1 * k + m1) * k) % t,
              "depth-3 chain decrypts");
    }

    /* The refusals. */
    check(cche_ctx_init(&ctx, 6, q, t) != 0, "ctx_init refuses a non-power-of-2 degree");
    check(cche_ctx_init(&ctx, n, q, 1) != 0, "ctx_init refuses t = 1");
    check(cche_ctx_init(&ctx, n, q, q) != 0, "ctx_init refuses t = q");
    check(cche_encrypt(&ctx, pub_a, pub_b, t, 2, noises, &ct) != 0, "encrypt refuses m >= t");
    check(cche_mul(&ctx, &prod, &ct, t) != 0, "mul refuses a plaintext >= t");
}

int main(void)
{
    seeds_init();
    for (int si = 0; si < 3; si++) {
        run_set(si);
    }

    if (passed + failed != EXPECTED_CHECKS) {
        fprintf(stderr, "  expected %d checks, ran %d\n", EXPECTED_CHECKS, passed + failed);
    }
    printf("libcc_kext_he: %d passed, %d failed\n", passed, failed);

    return failed != 0;
}
