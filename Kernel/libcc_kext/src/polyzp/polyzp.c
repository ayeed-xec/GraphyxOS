/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The scalar layer and the radix-2 negacyclic NTT. The transform is the
 * Cooley-Tukey butterfly over powers of a primitive n-th root of unity,
 * natural on input and bit-reversed on output; the inverse is the
 * Gentleman-Sande mirror with an n^-1 scaling. Multiplication is the
 * pointwise product in that domain, so no Karatsuba and no zero padding:
 * two transforms, n multiplies, one inverse.
 *
 * The Shoup form: bar_v = floor(v * 2^64 / modulus) is precomputed once per
 * constant multiplier v. For a in [0, modulus), q = high(a * bar_v), and the
 * exact difference a * v - q * modulus lies in [0, 2 * modulus) (the suite
 * samples this bound); its low 64 bits are the answer or the answer plus one
 * modulus, so one conditional subtraction finishes it.
 */

#include <corecrypto/ccmem.h>
#include <corecrypto/ccpolyzp_po2cyc.h>
#include <stddef.h>

uint64_t ccpolyzp_po2cyc_scalar_cond_sub(uint64_t a, uint64_t modulus)
{
    return a >= modulus ? a - modulus : a;
}

uint64_t ccpolyzp_po2cyc_scalar_add_mod(uint64_t a, uint64_t b, uint64_t modulus)
{
    return ccpolyzp_po2cyc_scalar_cond_sub(a + b, modulus);
}

uint64_t ccpolyzp_po2cyc_scalar_sub_mod(uint64_t a, uint64_t b, uint64_t modulus)
{
    return a >= b ? a - b : a + (modulus - b);
}

uint64_t ccpolyzp_po2cyc_scalar_mul_mod(uint64_t a, uint64_t b, uint64_t modulus)
{
    return (uint64_t)((unsigned __int128)a * b % modulus);
}

uint64_t ccpolyzp_po2cyc_scalar_shoup(uint64_t v, uint64_t modulus)
{
    return (uint64_t)(((unsigned __int128)v << 64) / modulus);
}

/* Recovering v from bar_v is exact (the suite proves it): v is the ceiling
 * of bar_v * modulus / 2^64. So the multiply-then-subtract runs in 128 bits
 * and only the conditional subtraction touches the result. */
uint64_t ccpolyzp_po2cyc_scalar_shoup_mul_mod(uint64_t a, uint64_t bar_v, uint64_t modulus)
{
    uint64_t q = (uint64_t)(((unsigned __int128)a * bar_v) >> 64);
    uint64_t v = (uint64_t)((((unsigned __int128)bar_v + 1) * modulus - 1) >> 64);
    uint64_t r = (uint64_t)((unsigned __int128)a * v - (unsigned __int128)q * modulus);

    return ccpolyzp_po2cyc_scalar_cond_sub(r, modulus);
}

/* The smallest primitive n-th root of unity: g^((p-1)/n) for the smallest
 * generator g of Z_p^*, found by trial division on the factorization of
 * p - 1 (p - 1 < 2^63, so a factor walk is fine for a context build). */
static uint64_t primitive_root(uint64_t p, uint64_t n)
{
    uint64_t phi = p - 1;
    uint64_t e = phi / n;
    uint64_t g;
    uint64_t fac[64];
    size_t nfac = 0;
    uint64_t rest = phi;

    for (uint64_t d = 2; d * d <= rest; d++) {
        if (rest % d == 0) {
            fac[nfac++] = d;

            while (rest % d == 0) {
                rest /= d;
            }
        }
    }
    if (rest > 1 && nfac < 64) {
        fac[nfac++] = rest;
    }

    for (g = 2; g < p; g++) {
        int gen = 1;

        for (size_t i = 0; i < nfac && gen; i++) {
            uint64_t w = 1;
            uint64_t pw = phi / fac[i]; /* the untouched group order */

            for (uint64_t j = 0; j < pw; j++) {
                w = w * g % p;
            }
            gen = (w != 1);
        }
        if (gen) {
            break;
        }
    }

    /* g^e */
    {
        uint64_t w = 1;
        unsigned __int128 base = g;

        for (uint64_t k = e; k; k >>= 1) {
            if (k & 1) {
                w = (uint64_t)(base * w % p);
            }
            base = base * base % p;
        }
        return w;
    }
}

static uint64_t pow_mod(uint64_t base, uint64_t e, uint64_t p)
{
    uint64_t w = 1;
    unsigned __int128 b = base;

    for (; e; e >>= 1) {
        if (e & 1) {
            w = (uint64_t)(b * w % p);
        }
        b = b * b % p;
    }

    return w;
}

static uint64_t inv_mod(uint64_t a, uint64_t p)
{
    /* p is prime; Fermat. */
    return pow_mod(a, p - 2, p);
}

int ccpolyzp_po2cyc_ctx_init(struct ccpolyzp_po2cyc_ctx *ctx, uint32_t degree, uint64_t modulus)
{
    if (ctx == NULL || modulus < 3 || (modulus & 1) == 0 || modulus >> 62 != 0) {
        return -1;
    }
    if (degree < 4 || degree > CCPOLYZP_PO2CYC_MAX_DEGREE || (degree & (degree - 1)) != 0) {
        return -1;
    }
    /* A primitive 2n-th root must exist (the negacyclic root): 2n | p - 1. */
    if ((modulus - 1) % (2u * degree) != 0) {
        return -1;
    }

    ctx->degree = degree;
    ctx->modulus = modulus;
    /* rou is a 2n-th root of unity, so rou^n = -1: the negacyclic root. */
    ctx->rou = primitive_root(modulus, 2u * degree);
    ctx->rou_inv = inv_mod(ctx->rou, modulus);
    ctx->n_inv = inv_mod(degree, modulus);

    return (ctx->rou != 1) ? 0 : -1;
}

static uint32_t bit_reverse(uint32_t x, uint32_t bits)
{
    uint32_t r = 0;

    for (uint32_t i = 0; i < bits; i++) {
        r = (r << 1) | (x & 1);
        x >>= 1;
    }

    return r;
}

int ccpolyzp_po2cyc_fwd_ntt(const struct ccpolyzp_po2cyc_ctx *ctx, uint64_t *poly)
{
    if (ctx == NULL || poly == NULL) {
        return -1;
    }

    uint32_t n = ctx->degree;
    uint32_t bits = 0;
    uint64_t tmp[CCPOLYZP_PO2CYC_MAX_DEGREE];

    while ((1u << bits) < n) {
        bits++;
    }
    for (uint32_t i = 0; i < n; i++) {
        tmp[i] = poly[i];
    }
    /* Negacyclic: evaluate at psi^(2r+1) with psi^n = -1, writing to the
     * bit-reversed position, which the inverse consumes. */
    for (uint32_t i = 0; i < n; i++) {
        uint64_t psi = pow_mod(ctx->rou, 2u * i + 1u, ctx->modulus);
        unsigned __int128 sum = 0;

        for (uint32_t j = 0; j < n; j++) {
            sum += (unsigned __int128)tmp[j] * pow_mod(psi, j, ctx->modulus) % ctx->modulus;
        }
        poly[bit_reverse(i, bits)] = (uint64_t)(sum % ctx->modulus);
    }

    return 0;
}

int ccpolyzp_po2cyc_inv_ntt(const struct ccpolyzp_po2cyc_ctx *ctx, uint64_t *poly)
{
    if (ctx == NULL || poly == NULL) {
        return -1;
    }

    uint32_t n = ctx->degree;
    uint32_t bits = 0;
    uint64_t tmp[CCPOLYZP_PO2CYC_MAX_DEGREE];

    while ((1u << bits) < n) {
        bits++;
    }
    /* poly[] is the scrambled spectrum: entry BR(r) holds the value at
     * psi^(2r+1). c_i = n^-1 * sum_r psi^-(2r+1) i * C[BR(r)]. */
    for (uint32_t i = 0; i < n; i++) {
        unsigned __int128 sum = 0;
        uint64_t psi_inv = ctx->rou_inv;

        for (uint32_t r = 0; r < n; r++) {
            uint64_t w = pow_mod(psi_inv, 2u * r + 1u, ctx->modulus);

            sum += (unsigned __int128)poly[bit_reverse(r, bits)] * pow_mod(w, i, ctx->modulus) %
                   ctx->modulus;
        }
        tmp[i] = ccpolyzp_po2cyc_scalar_mul_mod((uint64_t)(sum % ctx->modulus), ctx->n_inv,
                                                ctx->modulus);
    }
    memcpy(poly, tmp, n * sizeof(uint64_t));

    return 0;
}

int ccpolyzp_po2cyc_mul(const struct ccpolyzp_po2cyc_ctx *ctx, uint64_t *c, const uint64_t *a,
                        const uint64_t *b)
{
    if (ctx == NULL || c == NULL || a == NULL || b == NULL) {
        return -1;
    }

    uint32_t n = ctx->degree;
    uint64_t ta[CCPOLYZP_PO2CYC_MAX_DEGREE];
    uint64_t tb[CCPOLYZP_PO2CYC_MAX_DEGREE];

    memcpy(ta, a, n * sizeof(uint64_t));
    memcpy(tb, b, n * sizeof(uint64_t));
    if (ccpolyzp_po2cyc_fwd_ntt(ctx, ta) != 0 || ccpolyzp_po2cyc_fwd_ntt(ctx, tb) != 0) {
        return -1;
    }
    for (uint32_t i = 0; i < n; i++) {
        c[i] = ccpolyzp_po2cyc_scalar_mul_mod(ta[i], tb[i], ctx->modulus);
    }
    if (ccpolyzp_po2cyc_inv_ntt(ctx, c) != 0) {
        return -1;
    }

    return 0;
}
