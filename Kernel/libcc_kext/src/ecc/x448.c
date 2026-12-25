/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * X448 (RFC 7748) over GF(2^448 - 2^224 - 1), and the field arithmetic that
 * Ed448 shares with it.
 *
 * A field element is eight 56-bit limbs in uint64_t, little-endian. With
 * 2^448 = 2^224 + 1, a product's limbs above the eighth fold down by four
 * limb positions (2^224) and by the identity, which keeps every reduction
 * local; 56 bits leave room for the 128-bit accumulator and for the carries
 * that follow. Nothing branches on a limb value.
 *
 * The ladder is RFC 7748 section 5's, with a conditional swap on each bit of
 * the scalar, so the same operations run for every scalar.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccx448.h>

#define FE_MASK 0x00ffffffffffffffULL
#define FE_LIMBS 8

/* p = 2^448 - 2^224 - 1. */
static const struct ccx448_fe FE_P = {{
    0x00ffffffffffffffULL,
    0x00ffffffffffffffULL,
    0x00ffffffffffffffULL,
    0x00ffffffffffffffULL,
    0x00fffffffffffffeULL,
    0x00ffffffffffffffULL,
    0x00ffffffffffffffULL,
    0x00ffffffffffffffULL,
}};

/* a24 = (A - 2) / 4 = 39081 for Curve448. */
static const struct ccx448_fe FE_A24 = {{
    39081,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
}};

/* p - 2, little-endian, for inversion. */
static const uint8_t FE_INV_EXP[56] = {
    0xfd, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xfe, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
};

/* (p + 1) / 4 = 2^446 - 2^222, little-endian, for the square root. */
static const uint8_t FE_SQRT_EXP[56] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x3f,
};

typedef unsigned __int128 fe_u128;

static uint64_t load7(const uint8_t *p)
{
    uint64_t x = 0;

    for (int i = 6; i >= 0; i--) {
        x = (x << 8) | p[i];
    }
    return x;
}

static void store7(uint8_t *p, uint64_t x)
{
    for (int i = 0; i < 7; i++) {
        p[i] = (uint8_t)(x >> (8 * i));
    }
}

/*
 * Carries the limbs back below 2^56. A carry out of the top limb is a
 * multiple of 2^448 = 2^224 + 1, so it is added back at limbs 0 and 4.
 */
static void fe_carry(struct ccx448_fe *h)
{
    for (int pass = 0; pass < 5; pass++) {
        uint64_t carry = 0;

        for (int i = 0; i < FE_LIMBS; i++) {
            uint64_t x = h->v[i] + carry;

            h->v[i] = x & FE_MASK;
            carry = x >> 56;
        }
        h->v[0] += carry;
        h->v[4] += carry;
    }
}

/* Reduces the limbs to the canonical representative in [0, p). */
static void fe_canonical(struct ccx448_fe *h)
{
    uint64_t d[FE_LIMBS];
    uint64_t borrow = 0;
    uint64_t mask;

    fe_carry(h);
    for (int i = 0; i < FE_LIMBS; i++) {
        d[i] = h->v[i] - FE_P.v[i] - borrow;
        borrow = (d[i] >> 63) & 1;
    }
    /* borrow = 1 means h < p; otherwise use h - p. */
    mask = 0 - (borrow ^ 1);
    for (int i = 0; i < FE_LIMBS; i++) {
        h->v[i] = (h->v[i] & ~mask) | (d[i] & mask);
    }
}

int ccx448_fe_frombytes(struct ccx448_fe *h, const uint8_t s[CCX448_KEY_SIZE])
{
    for (int i = 0; i < FE_LIMBS; i++) {
        h->v[i] = load7(s + 7 * i);
    }
    h->v[7] &= 0x7fffffffffffffffULL;
    return 0;
}

int ccx448_fe_frombytes_canonical(struct ccx448_fe *h, const uint8_t s[CCX448_KEY_SIZE])
{
    uint64_t borrow = 0;

    for (int i = 0; i < FE_LIMBS; i++) {
        h->v[i] = load7(s + 7 * i);
    }
    for (int i = 0; i < FE_LIMBS; i++) {
        uint64_t d = h->v[i] - FE_P.v[i] - borrow;

        borrow = (d >> 63) & 1;
    }
    return borrow == 1 ? 0 : -1;
}

void ccx448_fe_tobytes(uint8_t s[CCX448_KEY_SIZE], const struct ccx448_fe *h)
{
    struct ccx448_fe t = *h;

    fe_canonical(&t);
    for (int i = 0; i < FE_LIMBS; i++) {
        store7(s + 7 * i, t.v[i]);
    }
}

void ccx448_fe_add(struct ccx448_fe *h, const struct ccx448_fe *f, const struct ccx448_fe *g)
{
    for (int i = 0; i < FE_LIMBS; i++) {
        h->v[i] = f->v[i] + g->v[i];
    }
    fe_carry(h);
}

void ccx448_fe_sub(struct ccx448_fe *h, const struct ccx448_fe *f, const struct ccx448_fe *g)
{
    for (int i = 0; i < FE_LIMBS; i++) {
        uint64_t two_p = i == 4 ? 0x01fffffffffffffcULL : 0x01fffffffffffffeULL;

        h->v[i] = f->v[i] + two_p - g->v[i];
    }
    fe_carry(h);
}

void ccx448_fe_mul(struct ccx448_fe *h, const struct ccx448_fe *f, const struct ccx448_fe *g)
{
    fe_u128 t[2 * FE_LIMBS - 1];
    fe_u128 carry = 0;
    struct ccx448_fe r;

    for (int i = 0; i < 2 * FE_LIMBS - 1; i++) {
        t[i] = 0;
    }
    for (int i = 0; i < FE_LIMBS; i++) {
        for (int j = 0; j < FE_LIMBS; j++) {
            t[i + j] += (fe_u128)f->v[i] * (fe_u128)g->v[j];
        }
    }
    /* t[k] counts 2^(56k) for k >= 8; fold it to k-8 (the 1) and k-4 (2^224). */
    for (int k = 2 * FE_LIMBS - 2; k >= FE_LIMBS; k--) {
        t[k - FE_LIMBS] += t[k];
        t[k - 4] += t[k];
    }
    for (int i = 0; i < FE_LIMBS; i++) {
        fe_u128 x = t[i] + carry;

        r.v[i] = (uint64_t)x & FE_MASK;
        carry = x >> 56;
    }
    r.v[0] += (uint64_t)carry;
    r.v[4] += (uint64_t)carry;
    fe_carry(&r);
    *h = r;
}

void ccx448_fe_sq(struct ccx448_fe *h, const struct ccx448_fe *f)
{
    ccx448_fe_mul(h, f, f);
}

/* The exponent is public, so branching on its bits leaks nothing. */
static void fe_pow(struct ccx448_fe *h, const struct ccx448_fe *f, const uint8_t *exp, int n)
{
    struct ccx448_fe r = {{1, 0, 0, 0, 0, 0, 0, 0}};
    struct ccx448_fe base = *f;

    for (int i = n - 1; i >= 0; i--) {
        for (int bit = 7; bit >= 0; bit--) {
            ccx448_fe_sq(&r, &r);
            if (((exp[i] >> bit) & 1) != 0) {
                ccx448_fe_mul(&r, &r, &base);
            }
        }
    }
    *h = r;
}

void ccx448_fe_invert(struct ccx448_fe *h, const struct ccx448_fe *f)
{
    fe_pow(h, f, FE_INV_EXP, (int)sizeof(FE_INV_EXP));
}

int ccx448_fe_sqrt(struct ccx448_fe *h, const struct ccx448_fe *f)
{
    struct ccx448_fe x;
    struct ccx448_fe check;
    uint8_t fb[CCX448_KEY_SIZE];
    uint8_t cb[CCX448_KEY_SIZE];

    fe_pow(&x, f, FE_SQRT_EXP, (int)sizeof(FE_SQRT_EXP));
    ccx448_fe_sq(&check, &x);
    ccx448_fe_tobytes(fb, f);
    ccx448_fe_tobytes(cb, &check);
    *h = x;
    return cc_cmp_safe(CCX448_KEY_SIZE, fb, cb) == 0 ? 0 : -1;
}

/* Constant-time swap: mask is all ones exactly when swap is 1. */
static void fe_cswap(struct ccx448_fe *a, struct ccx448_fe *b, uint64_t swap)
{
    uint64_t mask = 0 - swap;

    for (int i = 0; i < FE_LIMBS; i++) {
        uint64_t d = mask & (a->v[i] ^ b->v[i]);

        a->v[i] ^= d;
        b->v[i] ^= d;
    }
}

static void x448_scalarmult(uint8_t out[CCX448_KEY_SIZE], const uint8_t scalar[CCX448_SCALAR_SIZE],
                            const uint8_t point[CCX448_KEY_SIZE])
{
    uint8_t k[CCX448_SCALAR_SIZE];
    struct ccx448_fe x1, x2, z2, x3, z3;
    struct ccx448_fe a, aa, b, bb, e, c, d, da, cb, t;
    uint64_t swap = 0;

    cc_memcpy(k, scalar, sizeof(k));
    k[0] &= 252;
    k[55] |= 128;
    (void)ccx448_fe_frombytes(&x1, point);
    x2 = (struct ccx448_fe){{1, 0, 0, 0, 0, 0, 0, 0}};
    z2 = (struct ccx448_fe){{0, 0, 0, 0, 0, 0, 0, 0}};
    x3 = x1;
    z3 = (struct ccx448_fe){{1, 0, 0, 0, 0, 0, 0, 0}};

    for (int pos = 447; pos >= 0; pos--) {
        uint64_t bit = (uint64_t)((k[pos >> 3] >> (pos & 7)) & 1);

        swap ^= bit;
        fe_cswap(&x2, &x3, swap);
        fe_cswap(&z2, &z3, swap);
        swap = bit;

        ccx448_fe_add(&a, &x2, &z2);
        ccx448_fe_sq(&aa, &a);
        ccx448_fe_sub(&b, &x2, &z2);
        ccx448_fe_sq(&bb, &b);
        ccx448_fe_sub(&e, &aa, &bb);
        ccx448_fe_add(&c, &x3, &z3);
        ccx448_fe_sub(&d, &x3, &z3);
        ccx448_fe_mul(&da, &d, &a);
        ccx448_fe_mul(&cb, &c, &b);
        ccx448_fe_add(&t, &da, &cb);
        ccx448_fe_sq(&x3, &t);
        ccx448_fe_sub(&t, &da, &cb);
        ccx448_fe_sq(&t, &t);
        ccx448_fe_mul(&z3, &x1, &t);
        ccx448_fe_mul(&x2, &aa, &bb);
        ccx448_fe_mul(&t, &FE_A24, &e);
        ccx448_fe_add(&t, &aa, &t);
        ccx448_fe_mul(&z2, &e, &t);
    }
    fe_cswap(&x2, &x3, swap);
    fe_cswap(&z2, &z3, swap);
    ccx448_fe_invert(&t, &z2);
    ccx448_fe_mul(&t, &x2, &t);
    ccx448_fe_tobytes(out, &t);

    cc_clear(sizeof(k), k);
}

int ccx448(uint8_t out[CCX448_KEY_SIZE], const uint8_t scalar[CCX448_SCALAR_SIZE],
           const uint8_t point[CCX448_KEY_SIZE])
{
    x448_scalarmult(out, scalar, point);
    return 0;
}

int ccx448_keygen(uint8_t pub[CCX448_KEY_SIZE], uint8_t priv[CCX448_KEY_SIZE],
                  const uint8_t random[CCX448_KEY_SIZE])
{
    static const uint8_t base[CCX448_KEY_SIZE] = {5};

    cc_memcpy(priv, random, CCX448_KEY_SIZE);
    priv[0] &= 252;
    priv[55] |= 128;
    x448_scalarmult(pub, priv, base);
    return 0;
}
