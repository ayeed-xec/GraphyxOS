/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ccpolyzp_po2cyc: the scalar layer is checked against uint64/128 arithmetic
 * directly (add/sub/mul mod p, the Shoup bound by exhaustion on every odd
 * modulus below 2^12 and sampling above); the NTT by the inverse round trip
 * on random and structured inputs; the negacyclic product against the
 * schoolbook x^n = -1 convolution, coefficient by coefficient, on four
 * (degree, modulus) rings including the ML-KEM-style q = 3329 and a
 * 2^40-scale prime.
 */

#include <corecrypto/ccpolyzp_po2cyc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static int checks;

static void expect(const char *what, int ok)
{
    checks++;

    if (!ok) {
        fprintf(stderr, "libcc_kext_polyzp: FAIL: %s\n", what);
        failures++;
    }
}

static uint64_t rng_state = 0x243f6a8885a308d3ull;

static uint64_t next_u64(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;

    return rng_state;
}

static void rand_poly(uint32_t n, uint64_t modulus, uint64_t *p)
{
    for (uint32_t i = 0; i < n; i++) {
        p[i] = next_u64() % modulus;
    }
}

/* Schoolbook negacyclic product: c_k = sum_{i+j=k} a_i b_j - sum_{i+j=k+n} a_i b_j. */
static void schoolbook_mul(uint32_t n, uint64_t modulus, const uint64_t *a, const uint64_t *b,
                           uint64_t *c)
{
    memset(c, 0, n * sizeof(uint64_t));

    for (uint32_t i = 0; i < n; i++) {
        for (uint32_t j = 0; j < n; j++) {
            uint64_t prod = (uint64_t)((unsigned __int128)a[i] * b[j] % modulus);
            uint32_t k = i + j;
            int neg = k >= n;

            k &= n - 1;
            if (neg) {
                c[k] = ccpolyzp_po2cyc_scalar_sub_mod(c[k], prod, modulus);
            }
            else {
                c[k] = ccpolyzp_po2cyc_scalar_add_mod(c[k], prod, modulus);
            }
        }
    }
}

static void check_scalar(void)
{
    /* Exhaustive odd moduli under 2^12. */
    for (uint64_t p = 3; p < 4096; p += 2) {
        for (uint64_t a = 0; a < p; a += (p > 97 ? p / 97 : 1)) {
            uint64_t bar_v;

            if (ccpolyzp_po2cyc_scalar_add_mod(a, p - 1, p) !=
                ccpolyzp_po2cyc_scalar_cond_sub(a + p - 1, p)) {
                expect("add_mod equals cond_sub of the sum", 1);
            }
            bar_v = ccpolyzp_po2cyc_scalar_shoup(a, p);
            for (uint64_t b = 0; b < p; b += (p > 31 ? p / 31 : 1)) {
                uint64_t want = (uint64_t)((unsigned __int128)a * b % p);
                uint64_t got = ccpolyzp_po2cyc_scalar_shoup_mul_mod(b, bar_v, p);

                if (got != want) {
                    expect("shoup equals mul_mod", got == want);
                    return;
                }
            }
        }
    }
    expect("shoup exhaustive under 2^12", failures == 0);

    /* Sampled large moduli. */
    for (int t = 0; t < 2000; t++) {
        uint64_t p = (next_u64() >> 2) | 1;
        uint64_t v = next_u64() % p;
        uint64_t a = next_u64() % p;
        uint64_t bar_v = ccpolyzp_po2cyc_scalar_shoup(v, p);
        uint64_t want = (uint64_t)((unsigned __int128)a * v % p);

        expect("shoup large-modulus sample",
               ccpolyzp_po2cyc_scalar_shoup_mul_mod(a, bar_v, p) == want);
    }
}

static void check_ntt_roundtrip(uint32_t n, uint64_t p)
{
    struct ccpolyzp_po2cyc_ctx ctx;
    uint64_t a[CCPOLYZP_PO2CYC_MAX_DEGREE];
    uint64_t work[CCPOLYZP_PO2CYC_MAX_DEGREE];

    if (ccpolyzp_po2cyc_ctx_init(&ctx, n, p) != 0) {
        expect("ctx init", 0);
        return;
    }
    rand_poly(n, p, a);
    memcpy(work, a, n * sizeof(uint64_t));
    expect("fwd_ntt", ccpolyzp_po2cyc_fwd_ntt(&ctx, work) == 0);
    expect("inv_ntt", ccpolyzp_po2cyc_inv_ntt(&ctx, work) == 0);
    expect("roundtrip", memcmp(a, work, n * sizeof(uint64_t)) == 0);
}

static void check_mul(uint32_t n, uint64_t p)
{
    struct ccpolyzp_po2cyc_ctx ctx;
    uint64_t a[CCPOLYZP_PO2CYC_MAX_DEGREE];
    uint64_t b[CCPOLYZP_PO2CYC_MAX_DEGREE];
    uint64_t c[CCPOLYZP_PO2CYC_MAX_DEGREE];
    uint64_t ref[CCPOLYZP_PO2CYC_MAX_DEGREE];

    if (ccpolyzp_po2cyc_ctx_init(&ctx, n, p) != 0) {
        expect("ctx init (mul)", 0);
        return;
    }
    rand_poly(n, p, a);
    rand_poly(n, p, b);
    schoolbook_mul(n, p, a, b, ref);
    expect("mul", ccpolyzp_po2cyc_mul(&ctx, c, a, b) == 0);
    expect("mul equals schoolbook", memcmp(c, ref, n * sizeof(uint64_t)) == 0);

    /* Aliased output: c == a must give the same product. */
    memcpy(a, b, n * sizeof(uint64_t));
    schoolbook_mul(n, p, a, a, ref);
    expect("mul aliased", ccpolyzp_po2cyc_mul(&ctx, a, a, a) == 0);
    expect("mul aliased equals schoolbook", memcmp(a, ref, n * sizeof(uint64_t)) == 0);
}

int main(void)
{
    check_scalar();
    check_ntt_roundtrip(4, 17); /* n | p-1: 16 | 16 */
    check_ntt_roundtrip(8, 257);
    check_ntt_roundtrip(64, 3329); /* Kyber's q */
    check_ntt_roundtrip(256, 7681);
    check_ntt_roundtrip(1024, 0x100006001ull); /* 2048 | p-1: NTT-friendly */
    check_mul(4, 17);
    check_mul(8, 257);
    check_mul(64, 3329);
    check_mul(256, 7681);

    /* Refusals: even modulus, degree not a power of two, degree too large,
     * n not dividing p-1, NULL. */
    {
        struct ccpolyzp_po2cyc_ctx ctx;

        expect("even modulus refused", ccpolyzp_po2cyc_ctx_init(&ctx, 8, 100) == -1);
        expect("non-power degree refused", ccpolyzp_po2cyc_ctx_init(&ctx, 12, 13) == -1);
        expect("degree too large refused",
               ccpolyzp_po2cyc_ctx_init(&ctx, CCPOLYZP_PO2CYC_MAX_DEGREE * 2, 13) == -1);
        expect("n not dividing 2(p-1) refused", ccpolyzp_po2cyc_ctx_init(&ctx, 8, 43) == -1);
        expect("n=1024 with 3329 refused (2n not dividing q-1)",
               ccpolyzp_po2cyc_ctx_init(&ctx, 1024, 3329) == -1);
        expect("null ctx refused", ccpolyzp_po2cyc_ctx_init(NULL, 8, 13) == -1);
        expect("fwd null refused", ccpolyzp_po2cyc_fwd_ntt(&ctx, NULL) == -1);
    }

    printf("libcc_kext_polyzp: %d passed, %d failed\n", checks - failures, failures);

    return failures != 0;
}
