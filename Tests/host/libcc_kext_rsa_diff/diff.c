/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* cczp_power() and the exponentiation for public exponents against the
 * reference beside this file. */

#include "../libcc_kext_rsa/words.h"

#include "../../../Kernel/libcc_kext/src/ccn/ccn_priv.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static void power_public(cczp_const_t zp, cc_unit *r, const cc_unit *a, size_t ebits,
                         const cc_unit *e)
{
    cc_unit ws[CCZP_POW_VARTIME_WS(CCZP_MAX_N)];

    cczp_to_mont(zp, r, a, ws);
    cczp_pow_vartime(zp, r, r, ebits, e, ws);
    cczp_from_mont(zp, r, r, ws);
}

static int mod_exp_public(uint32_t *dst, const uint32_t *base, const uint32_t *exp,
                          const uint32_t *modulus, size_t len_words)
{
    return rsa_mod_exp_with(power_public, dst, base, exp, modulus, len_words);
}

#define MAXW RSA_MAX_WORDS

static uint64_t rng = 0x2545f4914f6cdd1dULL;
static unsigned long compared;

static uint32_t rnd32(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (uint32_t)(rng >> 16);
}

static void fill(uint32_t *w, size_t n, unsigned shape)
{
    for (size_t i = 0; i < n; i++) {
        w[i] = shape == 1 ? 0u : shape == 2 ? 0xffffffffu : rnd32();
    }
    if (shape == 3) {
        const size_t zero = rnd32() % (n + 1);

        memset(w, 0, zero * sizeof(w[0]));
    }
}

static int one_case(size_t n, unsigned nshape, unsigned bshape, unsigned eshape, size_t ewords)
{
    uint32_t mod[MAXW], base[MAXW], exp[MAXW], want[MAXW], got[MAXW], pub[MAXW];
    int bad = 0;

    fill(mod, n, nshape);
    mod[n - 1] |= 1u;
    if (n == 1 && mod[0] < 3u) {
        mod[0] = 3u;
    }
    if (nshape == 3 && n > 1 && mod[n - 1] == 1u) {
        mod[n - 1] = 5u;
    }
    fill(base, n, bshape);
    memset(exp, 0, sizeof(exp));
    fill(exp + (n - ewords), ewords, eshape);
    if (eshape == 4) {
        memset(exp, 0, n * sizeof(exp[0]));
        exp[n - 1] = 65537u;
    }

    bad |= rsa_mod_exp_reference(want, base, exp, mod, n) != 0;
    bad |= rsa_mod_exp(got, base, exp, mod, n) != 0;
    bad |= mod_exp_public(pub, base, exp, mod, n) != 0;
    bad |= memcmp(want, got, n * sizeof(want[0])) != 0;
    bad |= memcmp(want, pub, n * sizeof(want[0])) != 0;

    memcpy(got, base, n * sizeof(got[0]));
    bad |= rsa_mod_exp(got, got, exp, mod, n) != 0;
    bad |= memcmp(want, got, n * sizeof(want[0])) != 0;

    fwrite(want, sizeof(want[0]), n, stdout);
    compared++;
    if (bad) {
        fprintf(stderr, "libcc_kext_rsa_diff: mismatch at %zu words, shapes %u %u %u\n", n, nshape,
                bshape, eshape);
    }
    return bad;
}

static int refused(void)
{
    uint32_t even[2] = {7u, 8u}, one[2] = {0u, 1u}, x[2] = {0u, 2u}, out[2];
    int bad = 0;

    bad |= rsa_mod_exp(out, x, x, even, 2) != -1;
    bad |= rsa_mod_exp(out, x, x, one, 2) != -1;
    bad |= rsa_mod_exp(out, x, x, even, 0) != -1;
    bad |= rsa_mod_exp(out, x, x, even, MAXW + 1) != -1;
    bad |= mod_exp_public(out, x, x, even, 2) != -1;
    bad |= mod_exp_public(out, x, x, one, 2) != -1;
    bad |= rsa_mod_exp(NULL, x, x, x, 2) != -1;
    if (bad) {
        fprintf(stderr, "libcc_kext_rsa_diff: an unusable modulus was accepted\n");
    }
    return bad;
}

int main(void)
{
    static const size_t large[] = {24, 31, 32, 33, 48, 63, 64, 65, 96, 127, 128};
    int bad = refused();

    for (size_t n = 1; n <= 16; n++) {
        for (unsigned round = 0; round < 40; round++) {
            bad |= one_case(n,
                            round % 4 == 3   ? 3
                            : round % 4 == 2 ? 2
                                             : 0,
                            round % 5 == 4 ? 2 : 0, round % 7, 1 + rnd32() % n);
        }
    }
    for (size_t i = 0; i < sizeof(large) / sizeof(large[0]); i++) {
        const size_t n = large[i];

        bad |= one_case(n, 0, 0, 0, n < 64 ? n : 2);
        bad |= one_case(n, 2, 2, 2, 1);
        bad |= one_case(n, 3, 0, 4, 1);
        bad |= one_case(n, 0, 3, 1, 1);
    }
    fprintf(stderr, "libcc_kext_rsa_diff: %lu comparisons\n", compared);
    return bad;
}
