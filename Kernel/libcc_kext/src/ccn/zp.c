/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Arithmetic modulo an odd number (P. L. Montgomery, "Modular multiplication
 * without trial division", 1985), over the products of ccn_mul.c.
 *
 * Exponentiation with a secret takes five bits of the exponent at a time, for
 * every exponent of the same length the same squarings and multiplications,
 * and reads the whole table for each digit.
 */

#include "ccn_priv.h"

int cczp_init_ws(cczp_t zp, cc_unit *ws)
{
    const cc_size n = zp->n;
    cc_unit *p = cczp_prime_writable(zp);
    cc_unit *square = ws;
    cc_unit above = 0;
    cc_unit unusable;

    for (cc_size i = 1; i < n; i++) {
        above |= p[i];
    }
    if (n == 0) {
        return CCERR_PARAMETER;
    }
    unusable = (~p[0] & 1) | (ccn_mask_zero(above) & ccn_mask_zero(p[0] ^ 1));
    cc_declassify(sizeof(unusable), &unusable);
    if (unusable != 0) {
        return CCERR_PARAMETER;
    }
    zp->bitlen = ccn_bitlen(n, p);
    cc_declassify(sizeof(zp->bitlen), &zp->bitlen);
    zp->n0 = 0 - ccn_inv64(p[0]);
    zp->reserved = 0;

    /* R^2 mod p. The division wants a top limb that is not zero. */
    ccn_seti(2 * n, square, 0);
    square[2 * n] = 1;
    {
        const cc_size top = ccn_nof(zp->bitlen);
        cc_unit *r2 = p + n;

        ccn_seti(n, r2, 0);
        ccn_divmod(2 * n + 1, NULL, square, top, r2, p, ws + 2 * n + 1);
    }
    return CCERR_OK;
}

void cczp_mul_ws(cczp_const_t zp, cc_unit *r, const cc_unit *a, const cc_unit *b, cc_unit *ws)
{
    ccn_mul(cczp_n(zp), ws, a, cczp_n(zp), b);
    cczp_redc(zp, r, ws);
}

void cczp_sqr_ws(cczp_const_t zp, cc_unit *r, const cc_unit *a, cc_unit *ws)
{
    ccn_sqr(cczp_n(zp), ws, a);
    cczp_redc(zp, r, ws);
}

void cczp_to_mont(cczp_const_t zp, cc_unit *r, const cc_unit *a, cc_unit *ws)
{
    cczp_mul_ws(zp, r, a, cczp_r2(zp), ws);
}

void cczp_from_mont(cczp_const_t zp, cc_unit *r, const cc_unit *a, cc_unit *ws)
{
    const cc_size n = cczp_n(zp);

    ccn_set(n, ws, a);
    ccn_seti(n, ws + n, 0);
    cczp_redc(zp, r, ws);
}

void cczp_one(cczp_const_t zp, cc_unit *r, cc_unit *ws)
{
    cczp_from_mont(zp, r, cczp_r2(zp), ws);
}

void cczp_reduce_to_mont(cczp_const_t zp, cc_unit *r, cc_size na, const cc_unit *a, cc_unit *ws)
{
    const cc_size n = cczp_n(zp);

    for (cc_size i = 0; i < 2 * n; i++) {
        ws[i] = i < na ? a[i] : 0;
    }
    cczp_redc(zp, r, ws);                   /* a / R */
    cczp_mul_ws(zp, r, r, cczp_r2(zp), ws); /* a */
    cczp_mul_ws(zp, r, r, cczp_r2(zp), ws); /* a R */
}

/* r = table[digit], reading all of it. */
static void pick(cc_size n, size_t entries, cc_unit *r, const cc_unit *table, cc_unit digit)
{
    ccn_seti(n, r, 0);
    for (cc_unit e = 0; e < entries; e++) {
        const cc_unit mask = ccn_mask_zero(e ^ digit);

        for (cc_size i = 0; i < n; i++) {
            r[i] |= table[i] & mask;
        }
        table += n;
    }
}

void cczp_pow_ws(cczp_const_t zp, cc_unit *r, const cc_unit *a, size_t ebits, const cc_unit *e,
                 cc_unit *ws)
{
    const cc_size n = cczp_n(zp);
    const unsigned window = CCZP_WINDOW(n);
    const size_t entries = (size_t)1 << window;
    cc_unit *table = ws;
    cc_unit *acc = table + entries * n;
    cc_unit *factor = acc + n;
    cc_unit *product = factor + n;
    size_t bit = (ebits + window - 1) / window * window;

    cczp_one(zp, table, product);
    ccn_set(n, table + n, a);
    for (size_t i = 2; i < entries; i++) {
        if ((i & 1) == 0) {
            cczp_sqr_ws(zp, table + i * n, table + i / 2 * n, product);
        }
        else {
            cczp_mul_ws(zp, table + i * n, table + (i - 1) * n, a, product);
        }
    }
    ccn_set(n, acc, table);
    while (bit != 0) {
        cc_unit digit;
        cc_size limb;
        unsigned shift;

        bit -= window;
        limb = bit / 64;
        shift = (unsigned)(bit % 64);
        digit = bit < ebits ? e[limb] >> shift : 0;
        if (shift > 64 - window && (limb + 1) * 64 < ebits) {
            digit |= e[limb + 1] << (64 - shift);
        }
        /* The caller's exponent may have more limbs than ebits says. */
        digit &= ((cc_unit)1 << (ebits - bit < window ? ebits - bit : window)) - 1;
        for (unsigned i = 0; i < window; i++) {
            cczp_sqr_ws(zp, acc, acc, product);
        }
        pick(n, entries, factor, table, digit);
        cczp_mul_ws(zp, acc, acc, factor, product);
    }
    ccn_set(n, r, acc);
}

void cczp_pow_vartime(cczp_const_t zp, cc_unit *r, const cc_unit *a, size_t ebits, const cc_unit *e,
                      cc_unit *ws)
{
    const cc_size n = cczp_n(zp);
    cc_unit *acc = ws;
    cc_unit *base = ws + n;
    cc_unit *product = ws + 2 * n;

    while (ebits != 0 && ((e[(ebits - 1) / 64] >> ((ebits - 1) % 64)) & 1) == 0) {
        ebits--;
    }
    if (ebits == 0) {
        cczp_one(zp, r, product);
        return;
    }
    ccn_set(n, base, a);
    ccn_set(n, acc, a);
    for (size_t bit = ebits - 1; bit-- > 0;) {
        cczp_sqr_ws(zp, acc, acc, product);
        if (((e[bit / 64] >> (bit % 64)) & 1) != 0) {
            cczp_mul_ws(zp, acc, acc, base, product);
        }
    }
    ccn_set(n, r, acc);
}

int cczp_init(cczp_t zp)
{
    const cc_size n = zp->n;

    if (n == 0 || n > CCZP_MAX_N) {
        return CCERR_PARAMETER;
    }
    {
        ccn_ws_decl(CCZP_INIT_WS(n), ws);
        const int status = cczp_init_ws(zp, ws);

        ccn_clear(CCZP_INIT_WS(n), ws);
        return status;
    }
}

void cczp_add(cczp_const_t zp, cc_unit *r, const cc_unit *a, const cc_unit *b)
{
    const cc_size n = cczp_n(zp);
    const cc_unit carry = ccn_add(n, r, a, b);
    const cc_unit less = 0 - (cc_unit)((unsigned)ccn_cmp(n, r, cczp_prime(zp)) >> 31);

    (void)ccn_sub_masked(n, r, cczp_prime(zp), ccn_mask_nonzero(carry) | ~less);
}

void cczp_sub(cczp_const_t zp, cc_unit *r, const cc_unit *a, const cc_unit *b)
{
    const cc_size n = cczp_n(zp);
    const cc_unit borrow = ccn_sub(n, r, a, b);

    (void)ccn_add_masked(n, r, cczp_prime(zp), 0 - borrow);
}

void cczp_mul(cczp_const_t zp, cc_unit *r, const cc_unit *a, const cc_unit *b)
{
    const cc_size n = cczp_n(zp);
    ccn_ws_decl(CCZP_MUL_WS(n) + n, ws);
    cc_unit *lifted = ws + CCZP_MUL_WS(n);

    cczp_to_mont(zp, lifted, a, ws);
    cczp_mul_ws(zp, r, lifted, b, ws);
    ccn_clear(CCZP_MUL_WS(n) + n, ws);
}

void cczp_sqr(cczp_const_t zp, cc_unit *r, const cc_unit *a)
{
    cczp_mul(zp, r, a, a);
}

int cczp_inv(cczp_const_t zp, cc_unit *r, const cc_unit *a)
{
    const cc_size n = cczp_n(zp);
    ccn_ws_decl(CCN_INVMOD_WS(n), ws);
    const int status = ccn_invmod(n, r, a, cczp_prime(zp), ws);

    ccn_clear(CCN_INVMOD_WS(n), ws);
    return status;
}

void cczp_power(cczp_const_t zp, cc_unit *r, const cc_unit *a, size_t ebits, const cc_unit *e)
{
    const cc_size n = cczp_n(zp);
    ccn_ws_decl(CCZP_POW_WS(n) + n, ws);
    cc_unit *lifted = ws + CCZP_POW_WS(n);

    cczp_to_mont(zp, lifted, a, ws);
    cczp_pow_ws(zp, lifted, lifted, ebits, e, ws);
    cczp_from_mont(zp, r, lifted, ws);
    ccn_clear(CCZP_POW_WS(n) + n, ws);
}

int cczp_modn(cczp_const_t zp, cc_unit *r, cc_size na, const cc_unit *a)
{
    const cc_size n = cczp_n(zp);
    const cc_size top = ccn_nof(cczp_bitlen(zp));

    if (na > 2 * CCZP_MAX_N) {
        return CCERR_PARAMETER;
    }
    {
        ccn_ws_decl(CCN_DIVMOD_WS(na, n), ws);

        ccn_divmod(na, NULL, a, top, r, cczp_prime(zp), ws);
        ccn_clear(CCN_DIVMOD_WS(na, n), ws);
    }
    for (cc_size i = top; i < n; i++) {
        r[i] = 0;
    }
    return CCERR_OK;
}
