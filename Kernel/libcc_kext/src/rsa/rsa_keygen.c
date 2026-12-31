/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RSA key pairs (FIPS 186-5 A.1.3, random probable primes, and the same way for
 * the lengths it leaves out: below 1024 bits, and odd ones).
 *
 * A candidate is thrown away as soon as something is found against it, and the
 * time shows how many there were and why; of the primes that stay it shows
 * nothing.
 */

#include "rsa_priv.h"

#include <corecrypto/ccmem.h>

/* The first 64 bits of 2^64 / sqrt(2), rounded up: with both primes at or above
   it their product has all its bits. */
#define SQRT_HALF 0xB504F333F9DE6485ULL

/* FIPS 186-5 gives up after 5 nlen candidates for p and 10 nlen for q, nlen
   being twice the bits of either. It does not count a draw below the bound
   above, which most are; one in 177 of the others is a prime of 512 bits. */
#define CANDIDATES_PER_BIT_P 10
#define CANDIDATES_PER_BIT_Q 20
/* So many draws below it in a row, and the generator is stuck. */
#define SMALL_DRAWS 512

/* The top 64 of the lowest `bits` bits of s. */
static cc_unit top_limb(const cc_unit *s, size_t bits)
{
    const cc_size at = (bits - 64) / 64;
    const unsigned shift = (unsigned)((bits - 64) % 64);

    return shift == 0 ? s[at] : (s[at] >> shift) | (s[at + 1] << (64 - shift));
}

/* |p - q| > 2^(bits - 100). */
static int far_apart(cc_size n, const cc_unit *p, const cc_unit *q, size_t bits, cc_unit *ws)
{
    cc_unit *difference = ws;
    cc_unit *other = ws + n;
    const cc_unit borrow = ccn_sub(n, difference, p, q);

    (void)ccn_sub(n, other, q, p);
    ccn_select(n, difference, 0 - borrow, other, difference);
    return ccn_bitlen(n, difference) > bits - 100 + 1;
}

/* A prime p of so many bits with gcd(p - 1, e) = 1, away from `other`, which is
   as long, if there is one. */
#define PRIME_WS(_n_) (cczp_nof_n(_n_) + CCPRIME_TEST_WS(_n_))
static int random_prime(size_t bits, size_t candidates, cc_unit *p, const cc_unit *other,
                        cc_size ne, const cc_unit *e, struct ccrng_state *rng,
                        struct ccrng_state *rng_test, cc_unit *ws)
{
    const cc_size n = ccn_nof(bits);
    const cczp_t zp = (cczp_t)(void *)ws;
    cc_unit *scratch = ws + cczp_nof_n(n);
    int small = 0;

    for (size_t tried = 0; tried < candidates && small < SMALL_DRAWS;) {
        int status = ccn_random_bits(bits, p, rng);

        if (status != CCERR_OK) {
            return status;
        }
        if (top_limb(p, bits) < SQRT_HALF) {
            small++;
            continue;
        }
        small = 0;
        tried++;
        p[0] |= 1;
        if (ccprime_trial_division(n, p) == 0 ||
            (other != NULL && !far_apart(n, p, other, bits, scratch))) {
            continue;
        }
        CCZP_N(zp) = n;
        ccn_set(n, cczp_prime_writable(zp), p);
        status = cczp_init_ws(zp, scratch);
        if (status != CCERR_OK) {
            return status;
        }
        status = ccprime_miller_rabin(zp, ccprime_rounds(bits), rng_test, scratch);
        if (status < 0) {
            return status;
        }
        if (status == 1) {
            /* gcd(e, p - 1), with e cut to n limbs, which hold it. */
            cc_unit *less = scratch;
            cc_unit *exponent = scratch + n;
            cc_unit *g = scratch + 2 * n;

            ccn_set(n, less, p);
            less[0] ^= 1;
            ccn_seti(n, exponent, 0);
            ccn_set(ne, exponent, e);
            ccn_gcd(n, g, less, exponent, scratch + 3 * n);
            g[0] ^= 1;
            if (ccn_zero(n, g) != 0) {
                return CCERR_OK;
            }
        }
    }
    return CCERR_INTERNAL;
}

/* The pair works on a random number: ccrsa_priv_crypt() checks its result. */
static int try_out(ccrsa_full_ctx_t fk, struct ccrng_state *rng)
{
    const cc_size n = ccrsa_ctx_n(fk);
    ccn_ws_decl(n, x);
    int status = ccn_random_below(n, x, ccrsa_ctx_m(fk), rng);

    if (status == CCERR_OK) {
        status = ccrsa_priv_crypt(fk, x, x);
    }
    ccn_clear(n, x);
    return status;
}

int ccrsa_generate_fips186_key(size_t nbits, ccrsa_full_ctx_t fk, size_t e_nbytes, const uint8_t *e,
                               struct ccrng_state *rng, struct ccrng_state *rng_test)
{
    /* An odd length has its odd bit in p. Then p is far above q anyway. */
    const size_t bits_q = nbits / 2;
    const size_t bits_p = nbits - bits_q;
    const cc_size n = ccn_nof(nbits);
    const cc_size np = ccn_nof(bits_p);
    cc_unit eu[4]; /* 256 bits */
    size_t e_bits;
    int status;

    while (e != NULL && e_nbytes != 0 && e[0] == 0) {
        e++;
        e_nbytes--;
    }
    if (fk == NULL || e == NULL || nbits < CCRSA_MIN_GENERATED_BITS ||
        nbits > CCRSA_MAX_MODULUS_BITS || ccrsa_ctx_n(fk) < n ||
        ccn_read_uint(4, eu, e_nbytes, e) != 0) {
        return CCERR_PARAMETER;
    }
    e_bits = ccn_bitlen(4, eu);
    if ((eu[0] & 1) == 0 || e_bits < 17) {
        return CCERR_PARAMETER;
    }
    {
        /* A prime of ccrsa_set_priv() has as many limbs as the context gives it. */
        const cc_size h = ccrsa_prime_n_(n);
        const cc_size total = 2 * h + PRIME_WS(np);
        ccn_ws_decl(total, ws);
        cc_unit *p = ws;
        cc_unit *q = ws + h;
        cc_unit *scratch = q + h;

        ccn_seti(h, p, 0);
        ccn_seti(h, q, 0);
        do {
            status = random_prime(bits_p, bits_p * CANDIDATES_PER_BIT_P, p, NULL, 4, eu, rng,
                                  rng_test, scratch);
            if (status == CCERR_OK) {
                status = random_prime(bits_q, bits_q * CANDIDATES_PER_BIT_Q, q,
                                      bits_p == bits_q ? p : NULL, 4, eu, rng, rng_test, scratch);
            }
            if (status == CCERR_OK) {
                status = ccrsa_set_priv(fk, h, p, q, 4, eu, 0, NULL, 0, NULL);
            }
            /* A d of half the length or less happens once in 2^(nbits / 2). */
        } while (status == CCERR_OK && ccn_bitlen(ccrsa_ctx_n(fk), ccrsa_ctx_d(fk)) <= bits_q);
        if (status == CCERR_OK) {
            status = try_out(fk, rng_test);
        }
        ccn_clear(total, ws);
    }
    if (status != CCERR_OK) {
        cc_clear(ccrsa_full_ctx_size(ccn_sizeof_n(n)), fk);
        ccrsa_ctx_n(fk) = n;
    }
    return status;
}
