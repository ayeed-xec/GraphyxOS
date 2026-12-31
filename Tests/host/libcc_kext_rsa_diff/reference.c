/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The modular exponentiation the library began with, over 32-bit limbs and one
 * step for each bit. It shares no code with src/ccn, which is what makes it a
 * reference for it.
 */

#include "../libcc_kext_rsa/words.h"

/* Little-endian limbs internally (word 0 least significant). */

static uint32_t bn_borrow(const uint32_t *a, const uint32_t *b, size_t len)
{
    uint64_t borrow = 0;

    for (size_t i = 0; i < len; i++) {
        uint64_t d = (uint64_t)a[i] - (uint64_t)b[i] - borrow;
        borrow = (d >> 63) & 1u;
    }
    return (uint32_t)borrow;
}

/* a -= (b & mask), word by word; the final borrow is dropped. */
static void bn_sub_mask(uint32_t *a, const uint32_t *b, size_t len, uint32_t mask)
{
    uint64_t borrow = 0;

    for (size_t i = 0; i < len; i++) {
        uint64_t d = (uint64_t)a[i] - ((uint64_t)b[i] & mask) - borrow;
        a[i] = (uint32_t)d;
        borrow = (d >> 63) & 1u;
    }
}

/* a -= n when `force` is set or a >= n. */
static void bn_reduce_once(uint32_t *a, const uint32_t *n, size_t len, uint32_t force)
{
    uint32_t borrow = bn_borrow(a, n, len);
    uint32_t mask = 0u - ((force != 0) | (borrow ^ 1u));

    bn_sub_mask(a, n, len, mask);
}

/* a = 2*a mod n for a < n; n >= 1. */
static void bn_double_mod(uint32_t *a, const uint32_t *n, size_t len)
{
    uint32_t carry = 0;

    for (size_t i = 0; i < len; i++) {
        uint32_t hi = a[i] >> 31;
        a[i] = (uint32_t)(a[i] << 1) | carry;
        carry = hi;
    }
    bn_reduce_once(a, n, len, carry);
}

/* -n0^-1 mod 2^32, by five Newton steps (each doubles the correct bits). */
static uint32_t bn_mont_inv(uint32_t n0)
{
    uint32_t inv = 1;

    for (unsigned i = 0; i < 5; i++) {
        inv *= 2u - n0 * inv;
    }
    return 0u - inv;
}

/*
 * z = a*b*R^-1 mod n (CIOS), R = 2^(32*len). Inputs are < n and n is odd.
 * `z` may alias `a` or `b`: the product is accumulated in `t` first.
 */
static void bn_mont_mul(uint32_t *z, const uint32_t *a, const uint32_t *b, const uint32_t *n,
                        size_t len, uint32_t n0inv)
{
    uint32_t t[RSA_MAX_WORDS + 2] = {0};

    for (size_t i = 0; i < len; i++) {
        uint64_t c = 0;
        uint64_t c2;
        uint32_t m;

        for (size_t j = 0; j < len; j++) {
            c += (uint64_t)t[j] + (uint64_t)a[j] * b[i];
            t[j] = (uint32_t)c;
            c >>= 32;
        }
        c += (uint64_t)t[len];
        t[len] = (uint32_t)c;
        t[len + 1] = (uint32_t)(c >> 32);

        m = t[0] * n0inv;
        c = (uint64_t)t[0] + (uint64_t)m * n[0];
        for (size_t j = 1; j < len; j++) {
            uint64_t s = (uint64_t)t[j] + (uint64_t)m * n[j] + (c >> 32);
            t[j - 1] = (uint32_t)s;
            c = s;
        }
        c2 = (uint64_t)t[len] + (c >> 32);
        t[len - 1] = (uint32_t)c2;
        t[len] = t[len + 1] + (uint32_t)(c2 >> 32);
        t[len + 1] = 0;
    }

    bn_reduce_once(t, n, len, t[len]);
    for (size_t i = 0; i < len; i++) {
        z[i] = t[i];
    }
}

int rsa_mod_exp_reference(uint32_t *dst, const uint32_t *base, const uint32_t *exp,
                          const uint32_t *modulus, size_t len_words)
{
    uint32_t n[RSA_MAX_WORDS];
    uint32_t a[RSA_MAX_WORDS];
    uint32_t e[RSA_MAX_WORDS];
    uint32_t r[RSA_MAX_WORDS];
    uint32_t bm[RSA_MAX_WORDS];
    uint32_t one[RSA_MAX_WORDS] = {0};
    uint32_t r2[RSA_MAX_WORDS];
    uint32_t prod[RSA_MAX_WORDS];
    uint32_t n0inv;
    int n_gt_one = 0;

    if (dst == NULL || base == NULL || exp == NULL || modulus == NULL || len_words == 0 ||
        len_words > RSA_MAX_WORDS) {
        return -1;
    }

    /* Big-endian limbs to little-endian, which the arithmetic uses. */
    for (size_t i = 0; i < len_words; i++) {
        n[i] = modulus[len_words - 1 - i];
        a[i] = base[len_words - 1 - i];
        e[i] = exp[len_words - 1 - i];
    }

    if ((n[0] & 1u) == 0) {
        return -1;
    }
    n_gt_one = n[0] > 1u;
    for (size_t i = 1; i < len_words; i++) {
        if (n[i] != 0) {
            n_gt_one = 1;
        }
    }
    if (!n_gt_one) {
        return -1;
    }

    n0inv = bn_mont_inv(n[0]);

    /* r = R mod n, R = 2^(32*len_words), by repeated doubling of 1. */
    r[0] = 1;
    for (size_t i = 1; i < len_words; i++) {
        r[i] = 0;
    }
    for (size_t i = 0; i < 32u * len_words; i++) {
        bn_double_mod(r, n, len_words);
    }
    /* r2 = R^2 mod n: the same doubling applied to R. */
    for (size_t i = 0; i < len_words; i++) {
        r2[i] = r[i];
    }
    for (size_t i = 0; i < 32u * len_words; i++) {
        bn_double_mod(r2, n, len_words);
    }

    /* one = Montgomery form of 1. */
    for (size_t i = 0; i < len_words; i++) {
        one[i] = r[i];
    }

    bn_reduce_once(a, n, len_words, 0);
    bn_mont_mul(bm, a, r2, n, len_words, n0inv);

    for (size_t i = 0; i < len_words; i++) {
        r[i] = one[i];
    }
    for (size_t bit = len_words * 32u; bit-- > 0;) {
        uint32_t v = (e[bit / 32u] >> (bit % 32u)) & 1u;
        uint32_t mask = 0u - v;

        bn_mont_mul(r, r, r, n, len_words, n0inv);
        bn_mont_mul(prod, r, bm, n, len_words, n0inv);
        for (size_t i = 0; i < len_words; i++) {
            r[i] ^= (r[i] ^ prod[i]) & mask;
        }
    }

    /* Out of Montgomery form: multiply by 1. */
    for (size_t i = 0; i < len_words; i++) {
        one[i] = 0;
    }
    one[0] = 1;
    bn_mont_mul(r, r, one, n, len_words, n0inv);

    for (size_t i = 0; i < len_words; i++) {
        dst[len_words - 1 - i] = r[i];
    }
    return 0;
}
