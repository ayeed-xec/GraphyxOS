/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Fixed-width modular arithmetic for ccrsa: Montgomery multiplication and
 * exponentiation over `uint32_t` limbs. Everything is a caller-provided or
 * stack array; there is no allocation and no I/O.
 */

#include <corecrypto/ccmem.h>
#include <corecrypto/ccrsa.h>

#include "bn_priv.h"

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
    uint32_t t[CCRSA_MAX_MODULUS_WORDS + 2] = {0};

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

int ccbn_mod_exp_ref(uint32_t *dst, const uint32_t *base, const uint32_t *exp,
                     const uint32_t *modulus, size_t len_words)
{
    uint32_t n[CCRSA_MAX_MODULUS_WORDS];
    uint32_t a[CCRSA_MAX_MODULUS_WORDS];
    uint32_t e[CCRSA_MAX_MODULUS_WORDS];
    uint32_t r[CCRSA_MAX_MODULUS_WORDS];
    uint32_t bm[CCRSA_MAX_MODULUS_WORDS];
    uint32_t one[CCRSA_MAX_MODULUS_WORDS] = {0};
    uint32_t r2[CCRSA_MAX_MODULUS_WORDS];
    uint32_t prod[CCRSA_MAX_MODULUS_WORDS];
    uint32_t n0inv;
    int n_gt_one = 0;

    if (dst == NULL || base == NULL || exp == NULL || modulus == NULL || len_words == 0 ||
        len_words > CCRSA_MAX_MODULUS_WORDS) {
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
    cc_clear(sizeof(e), e);
    cc_clear(sizeof(a), a);
    cc_clear(sizeof(bm), bm);
    cc_clear(sizeof(r), r);
    cc_clear(sizeof(prod), prod);
    cc_clear(sizeof(r2), r2);
    return 0;
}

#if defined(__SIZEOF_INT128__)

#define BN_LIMBS (CCRSA_MAX_MODULUS_WORDS / 2)
#define BN_WINDOW 4
#define BN_TABLE (1u << BN_WINDOW)

typedef unsigned __int128 bn_wide;

struct bn_mont {
    uint64_t n[BN_LIMBS];
    uint64_t one[BN_LIMBS];
    uint64_t r2[BN_LIMBS];
    uint64_t scratch[2 * BN_LIMBS + 2];
    uint64_t n0;
    size_t k;
};

static uint64_t bn64_sub(uint64_t *r, const uint64_t *a, const uint64_t *b, size_t k)
{
    uint64_t borrow = 0;

    for (size_t i = 0; i < k; i++) {
        const bn_wide d = (bn_wide)a[i] - b[i] - borrow;

        r[i] = (uint64_t)d;
        borrow = (uint64_t)(d >> 64) & 1u;
    }
    return borrow;
}

static void bn64_reduce_once(uint64_t *r, uint64_t *d, const uint64_t *t, uint64_t top,
                             const uint64_t *n, size_t k)
{
    const uint64_t borrow = bn64_sub(d, t, n, k);
    const uint64_t take = 0u - (top | (borrow ^ 1u));

    for (size_t i = 0; i < k; i++) {
        r[i] = t[i] ^ ((t[i] ^ d[i]) & take);
    }
}

static void bn64_mul(const struct bn_mont *m, uint64_t *t, uint64_t *z, const uint64_t *a,
                     const uint64_t *b)
{
    const uint64_t *n = m->n;
    const size_t k = m->k;

    for (size_t i = 0; i <= k; i++) {
        t[i] = 0;
    }
    for (size_t i = 0; i < k; i++) {
        const uint64_t bi = b[i];
        bn_wide p = (bn_wide)a[0] * bi + t[0];
        const uint64_t q = (uint64_t)p * m->n0;
        bn_wide r = (bn_wide)q * n[0] + (uint64_t)p;
        uint64_t c1 = (uint64_t)(p >> 64);
        uint64_t c2 = (uint64_t)(r >> 64);
        bn_wide top;

        for (size_t j = 1; j < k; j++) {
            uint64_t lo;

            p = (bn_wide)a[j] * bi + t[j];
            lo = (uint64_t)p + c1;
            c1 = (uint64_t)(p >> 64) + (lo < c1);
            r = (bn_wide)q * n[j] + lo;
            lo = (uint64_t)r + c2;
            c2 = (uint64_t)(r >> 64) + (lo < c2);
            t[j - 1] = lo;
        }
        top = (bn_wide)t[k] + c1 + c2;
        t[k - 1] = (uint64_t)top;
        t[k] = (uint64_t)(top >> 64);
    }
    bn64_reduce_once(z, t + k + 1, t, t[k], n, k);
}

static void bn64_double(struct bn_mont *m, uint64_t *a)
{
    uint64_t *t = m->scratch;
    uint64_t carry = 0;

    for (size_t i = 0; i < m->k; i++) {
        const uint64_t hi = a[i] >> 63;

        t[i] = (a[i] << 1) | carry;
        carry = hi;
    }
    bn64_reduce_once(a, t + m->k, t, carry, m->n, m->k);
}

static void bn64_load(uint64_t *r, size_t k, const uint32_t *be, size_t len_words)
{
    for (size_t i = 0; i < k; i++) {
        const size_t lo = 2 * i;
        uint64_t v = be[len_words - 1 - lo];

        if (lo + 1 < len_words) {
            v |= (uint64_t)be[len_words - 2 - lo] << 32;
        }
        r[i] = v;
    }
}

static void bn64_store(uint32_t *be, size_t len_words, const uint64_t *a)
{
    for (size_t i = 0; i < len_words; i++) {
        be[len_words - 1 - i] = (uint32_t)(a[i / 2] >> (32u * (unsigned)(i % 2)));
    }
}

/* Modulus content checks branch on the modulus words, so they are kept apart
   from the Montgomery setup: a caller whose modulus is a secret CRT prime
   must not run them. */
static int bn64_valid_public(const uint32_t *modulus, size_t len_words)
{
    uint32_t any = 0;

    if (modulus == NULL || len_words == 0 || len_words > CCRSA_MAX_MODULUS_WORDS) {
        return -1;
    }
    for (size_t i = 0; i + 1 < len_words; i++) {
        any |= modulus[i];
    }
    if ((modulus[len_words - 1] & 1u) == 0 || (any == 0 && modulus[len_words - 1] < 3u)) {
        return -1;
    }
    return 0;
}

/* The number of the modulus's bits, which the caller may let show. */
static size_t bn64_bits_public(const uint32_t *modulus, size_t len_words)
{
    size_t bits = 32u * len_words;

    for (size_t i = 0; modulus[i] == 0; i++) {
        bits -= 32u;
    }
    while (((modulus[len_words - 1 - (bits - 1) / 32u] >> ((bits - 1) % 32u)) & 1u) == 0) {
        bits--;
    }
    return bits;
}

/* Requires an odd modulus greater than one, of at least `bits` bits. Nothing
   here branches on or indexes by the modulus: R = 2^(64k) mod n is reached by
   doubling 2^(bits - 1), so a secret modulus is given with 1, which says
   nothing of it, and a public one with its size, which saves most of the work
   that an operation with a small exponent takes. */
static int bn64_setup(struct bn_mont *m, const uint32_t *modulus, size_t len_words, size_t bits)
{
    uint64_t acc[BN_LIMBS];
    uint64_t inv = 1;

    if (modulus == NULL || len_words == 0 || len_words > CCRSA_MAX_MODULUS_WORDS) {
        return -1;
    }
    m->k = (len_words + 1) / 2;
    bn64_load(m->n, m->k, modulus, len_words);
    for (unsigned i = 0; i < 6; i++) {
        inv *= 2u - m->n[0] * inv;
    }
    m->n0 = 0u - inv;

    for (size_t i = 0; i < m->k; i++) {
        m->one[i] = 0;
    }
    m->one[(bits - 1) / 64u] = (uint64_t)1 << ((bits - 1) % 64u);
    for (size_t i = bits - 1; i < 64u * m->k; i++) {
        bn64_double(m, m->one);
    }

    for (size_t i = 0; i < m->k; i++) {
        acc[i] = m->one[i];
        m->r2[i] = m->one[i];
    }
    for (unsigned i = 0; i < 64; i++) {
        bn64_double(m, acc);
    }
    for (unsigned bit = 8; bit-- > 0;) {
        if ((m->k >> bit) > 1u) {
            bn64_mul(m, m->scratch, m->r2, m->r2, m->r2);
        }
        if (((m->k >> bit) & 1u) != 0) {
            bn64_mul(m, m->scratch, m->r2, m->r2, acc);
        }
    }
    return 0;
}

static void bn64_finish(struct bn_mont *m, uint32_t *dst, size_t len_words, uint64_t *r,
                        const uint64_t *last)
{
    bn64_mul(m, m->scratch, r, r, last);
    bn64_store(dst, len_words, r);
    cc_clear(sizeof(*m), m);
}

/* Windowed exponentiation that touches the modulus only through bn64_setup,
   which takes `bits`. Used with a public modulus by ccbn_mod_exp and with the
   secret CRT primes by ccbn_mod_exp_secret. */
static int bn64_exp_private(uint32_t *dst, const uint32_t *base, const uint32_t *exp,
                            const uint32_t *modulus, size_t len_words, size_t bits)
{
    struct bn_mont m;
    uint64_t table[BN_TABLE][BN_LIMBS];
    uint64_t r[BN_LIMBS];
    uint64_t pick[BN_LIMBS];
    const uint64_t plain[BN_LIMBS] = {1};

    if (dst == NULL || base == NULL || exp == NULL ||
        bn64_setup(&m, modulus, len_words, bits) != 0) {
        return -1;
    }
    bn64_load(r, m.k, base, len_words);
    for (size_t i = 0; i < m.k; i++) {
        table[0][i] = m.one[i];
    }
    bn64_mul(&m, m.scratch, table[1], r, m.r2);
    for (unsigned e = 2; e < BN_TABLE; e++) {
        bn64_mul(&m, m.scratch, table[e], table[e - 1], table[1]);
    }

    for (size_t i = 0; i < m.k; i++) {
        r[i] = m.one[i];
    }
    for (size_t word = 0; word < len_words; word++) {
        for (unsigned shift = 32; shift != 0;) {
            uint32_t digit;

            shift -= BN_WINDOW;
            digit = (exp[word] >> shift) & (BN_TABLE - 1u);
            for (unsigned s = 0; s < BN_WINDOW; s++) {
                bn64_mul(&m, m.scratch, r, r, r);
            }
            for (size_t i = 0; i < m.k; i++) {
                pick[i] = 0;
            }
            for (uint32_t e = 0; e < BN_TABLE; e++) {
                const uint64_t same = (uint64_t)(((e ^ digit) - 1u) >> 31) & 1u;
                const uint64_t mask = 0u - same;

                for (size_t i = 0; i < m.k; i++) {
                    pick[i] |= table[e][i] & mask;
                }
            }
            bn64_mul(&m, m.scratch, r, r, pick);
        }
    }

    bn64_finish(&m, dst, len_words, r, plain);
    cc_clear(sizeof(table), table);
    cc_clear(sizeof(pick), pick);
    cc_clear(sizeof(r), r);
    return 0;
}

int ccbn_mod_exp(uint32_t *dst, const uint32_t *base, const uint32_t *exp, const uint32_t *modulus,
                 size_t len_words)
{
    if (bn64_valid_public(modulus, len_words) != 0) {
        return -1;
    }
    return bn64_exp_private(dst, base, exp, modulus, len_words,
                            bn64_bits_public(modulus, len_words));
}

int ccbn_mod_exp_secret(uint32_t *dst, const uint32_t *base, const uint32_t *exp,
                        const uint32_t *modulus, size_t len_words)
{
    return bn64_exp_private(dst, base, exp, modulus, len_words, 1);
}

int ccbn_mod_exp_public(uint32_t *dst, const uint32_t *base, const uint32_t *exp,
                        const uint32_t *modulus, size_t len_words)
{
    struct bn_mont m;
    uint64_t x[BN_LIMBS];
    uint64_t bm[BN_LIMBS];
    uint64_t r[BN_LIMBS];
    const uint64_t plain[BN_LIMBS] = {1};
    size_t top;

    if (dst == NULL || base == NULL || exp == NULL || bn64_valid_public(modulus, len_words) != 0 ||
        bn64_setup(&m, modulus, len_words, bn64_bits_public(modulus, len_words)) != 0) {
        return -1;
    }
    bn64_load(x, m.k, base, len_words);
    bn64_mul(&m, m.scratch, bm, x, m.r2);
    for (size_t i = 0; i < m.k; i++) {
        r[i] = m.one[i];
    }
    top = 32u * len_words;
    while (top > 0 && ((exp[len_words - 1 - (top - 1) / 32u] >> ((top - 1) % 32u)) & 1u) == 0) {
        top--;
    }
    for (size_t bit = top; bit-- > 1;) {
        bn64_mul(&m, m.scratch, r, r, r);
        if (((exp[len_words - 1 - bit / 32u] >> (bit % 32u)) & 1u) != 0) {
            bn64_mul(&m, m.scratch, r, r, bm);
        }
    }
    if (top > 1) {
        bn64_mul(&m, m.scratch, r, r, r);
    }
    bn64_finish(&m, dst, len_words, r, (exp[len_words - 1] & 1u) != 0 ? x : plain);
    return 0;
}

#else /* !__SIZEOF_INT128__ */

int ccbn_mod_exp(uint32_t *dst, const uint32_t *base, const uint32_t *exp, const uint32_t *modulus,
                 size_t len_words)
{
    return ccbn_mod_exp_ref(dst, base, exp, modulus, len_words);
}

int ccbn_mod_exp_secret(uint32_t *dst, const uint32_t *base, const uint32_t *exp,
                        const uint32_t *modulus, size_t len_words)
{
    return ccbn_mod_exp_ref(dst, base, exp, modulus, len_words);
}

int ccbn_mod_exp_public(uint32_t *dst, const uint32_t *base, const uint32_t *exp,
                        const uint32_t *modulus, size_t len_words)
{
    return ccbn_mod_exp_ref(dst, base, exp, modulus, len_words);
}

#endif /* __SIZEOF_INT128__ */
