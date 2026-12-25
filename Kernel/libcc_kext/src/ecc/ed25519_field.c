/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Field and group arithmetic for Ed25519 (RFC 8032 section 5.1): the field
 * GF(2^255 - 19) in five 51-bit limbs, points on the twisted Edwards curve
 * -x^2 + y^2 = 1 + d x^2 y^2 in extended coordinates, and scalars modulo the
 * group order L.
 *
 * The limb formulas are the usual 51-bit schoolbook ones; a field element is
 * kept loosely reduced between operations (limbs below 2^54, the product
 * accumulated in 128 bits) and is reduced canonically only in `fe_tobytes`
 * and `fe_frombytes`. Addition is the complete extended formula for a = -1,
 * so a scalar multiplication never needs an exceptional case and its control
 * flow depends only on the bit count, never on the scalar.
 *
 * The scalar multiplications use a 4-bit window. A table entry is never
 * indexed by a digit: every entry is read and `fe_cmov` keeps the one that
 * matches, so there is no data-dependent address and no data-dependent
 * branch. The bit-at-a-time routine stays as the reference they are tested
 * against.
 */

#include <corecrypto/cc.h>
#include <corecrypto/cced25519.h>

#include <corecrypto/ccmem.h>

#include "ed25519_priv.h"

#define MASK51 0x7ffffffffffffULL
#define CARRY51(x) ((x) >> 51)

typedef struct cced25519_fe fe;
typedef struct cced25519_ge ge;

static const fe FE_D = {{0x34dca135978a3ULL, 0x1a8283b156ebdULL, 0x5e7a26001c029ULL,
                         0x739c663a03cbbULL, 0x52036cee2b6ffULL}};
static const fe FE_D2 = {{0x69b9426b2f159ULL, 0x35050762add7aULL, 0x3cf44c0038052ULL,
                          0x6738cc7407977ULL, 0x2406d9dc56dffULL}};
static const fe FE_SQRTM1 = {{0x61b274a0ea0b0ULL, 0x0d5a5fc8f189dULL, 0x7ef5e9cbd0c60ULL,
                              0x78595a6804c9eULL, 0x2b8324804fc1dULL}};
static const fe FE_ONE = {{1, 0, 0, 0, 0}};

/* 2p, so fe_sub never underflows for loosely reduced inputs while every
 * limb stays below 2^53 and fe_mul's 128-bit accumulators cannot overflow. */
#define SUB0 0xfffffffffffdaULL
#define SUB1 0xffffffffffffeULL

static uint64_t load64(const unsigned char *p)
{
    uint64_t r = 0;

    for (int i = 7; i >= 0; i--) {
        r = (r << 8) | (uint64_t)p[i];
    }
    return r;
}

static void fe_0(fe *h)
{
    for (int i = 0; i < 5; i++) {
        h->v[i] = 0;
    }
}

static void fe_1(fe *h)
{
    fe_0(h);
    h->v[0] = 1;
}

/* Copies `g` into `f` when b is 1, leaves `f` alone when b is 0. */
static void fe_cmov(fe *f, const fe *g, uint64_t b)
{
    uint64_t mask = (uint64_t)0 - b;

    for (int i = 0; i < 5; i++) {
        f->v[i] ^= mask & (f->v[i] ^ g->v[i]);
    }
}

void cced25519_fe_add(fe *h, const fe *f, const fe *g)
{
    for (int i = 0; i < 5; i++) {
        h->v[i] = f->v[i] + g->v[i];
    }
}

void cced25519_fe_sub(fe *h, const fe *f, const fe *g)
{
    h->v[0] = f->v[0] + SUB0 - g->v[0];
    h->v[1] = f->v[1] + SUB1 - g->v[1];
    h->v[2] = f->v[2] + SUB1 - g->v[2];
    h->v[3] = f->v[3] + SUB1 - g->v[3];
    h->v[4] = f->v[4] + SUB1 - g->v[4];
}

static void fe_mul_ref(fe *h, const fe *f, const fe *g)
{
    unsigned __int128 r0, r1, r2, r3, r4;
    uint64_t s0, s1, s2, s3, s4, q;

    r0 = (unsigned __int128)f->v[0] * g->v[0] +
         19 * ((unsigned __int128)f->v[1] * g->v[4] + (unsigned __int128)f->v[2] * g->v[3] +
               (unsigned __int128)f->v[3] * g->v[2] + (unsigned __int128)f->v[4] * g->v[1]);
    r1 = (unsigned __int128)f->v[0] * g->v[1] + (unsigned __int128)f->v[1] * g->v[0] +
         19 * ((unsigned __int128)f->v[2] * g->v[4] + (unsigned __int128)f->v[3] * g->v[3] +
               (unsigned __int128)f->v[4] * g->v[2]);
    r2 = (unsigned __int128)f->v[0] * g->v[2] + (unsigned __int128)f->v[1] * g->v[1] +
         (unsigned __int128)f->v[2] * g->v[0] +
         19 * ((unsigned __int128)f->v[3] * g->v[4] + (unsigned __int128)f->v[4] * g->v[3]);
    r3 = (unsigned __int128)f->v[0] * g->v[3] + (unsigned __int128)f->v[1] * g->v[2] +
         (unsigned __int128)f->v[2] * g->v[1] + (unsigned __int128)f->v[3] * g->v[0] +
         19 * ((unsigned __int128)f->v[4] * g->v[4]);
    r4 = (unsigned __int128)f->v[0] * g->v[4] + (unsigned __int128)f->v[1] * g->v[3] +
         (unsigned __int128)f->v[2] * g->v[2] + (unsigned __int128)f->v[3] * g->v[1] +
         (unsigned __int128)f->v[4] * g->v[0];

    q = (uint64_t)CARRY51(r0);
    s0 = (uint64_t)r0 & MASK51;
    r1 += q;
    q = (uint64_t)CARRY51(r1);
    s1 = (uint64_t)r1 & MASK51;
    r2 += q;
    q = (uint64_t)CARRY51(r2);
    s2 = (uint64_t)r2 & MASK51;
    r3 += q;
    q = (uint64_t)CARRY51(r3);
    s3 = (uint64_t)r3 & MASK51;
    r4 += q;
    q = (uint64_t)CARRY51(r4);
    s4 = (uint64_t)r4 & MASK51;

    s0 += q * 19;
    s1 += CARRY51(s0);
    s0 &= MASK51;
    s2 += CARRY51(s1);
    s1 &= MASK51;
    s3 += CARRY51(s2);
    s2 &= MASK51;
    s4 += CARRY51(s3);
    s3 &= MASK51;
    s0 += 19 * CARRY51(s4);
    s4 &= MASK51;
    s1 += CARRY51(s0);
    s0 &= MASK51;

    h->v[0] = s0;
    h->v[1] = s1;
    h->v[2] = s2;
    h->v[3] = s3;
    h->v[4] = s4;
}

static void fe_sq_ref(fe *h, const fe *f)
{
    unsigned __int128 r0, r1, r2, r3, r4;
    uint64_t s0, s1, s2, s3, s4, q;

    r0 = (unsigned __int128)f->v[0] * f->v[0] +
         38 * ((unsigned __int128)f->v[1] * f->v[4] + (unsigned __int128)f->v[2] * f->v[3]);
    r1 = 2 * (unsigned __int128)f->v[0] * f->v[1] + 38 * (unsigned __int128)f->v[2] * f->v[4] +
         19 * (unsigned __int128)f->v[3] * f->v[3];
    r2 = (unsigned __int128)f->v[1] * f->v[1] + 2 * (unsigned __int128)f->v[0] * f->v[2] +
         38 * (unsigned __int128)f->v[3] * f->v[4];
    r3 = 2 * (unsigned __int128)f->v[0] * f->v[3] + 2 * (unsigned __int128)f->v[1] * f->v[2] +
         19 * (unsigned __int128)f->v[4] * f->v[4];
    r4 = 2 * (unsigned __int128)f->v[1] * f->v[3] + 2 * (unsigned __int128)f->v[0] * f->v[4] +
         (unsigned __int128)f->v[2] * f->v[2];

    q = (uint64_t)CARRY51(r0);
    s0 = (uint64_t)r0 & MASK51;
    r1 += q;
    q = (uint64_t)CARRY51(r1);
    s1 = (uint64_t)r1 & MASK51;
    r2 += q;
    q = (uint64_t)CARRY51(r2);
    s2 = (uint64_t)r2 & MASK51;
    r3 += q;
    q = (uint64_t)CARRY51(r3);
    s3 = (uint64_t)r3 & MASK51;
    r4 += q;
    q = (uint64_t)CARRY51(r4);
    s4 = (uint64_t)r4 & MASK51;

    s0 += q * 19;
    s1 += CARRY51(s0);
    s0 &= MASK51;
    s2 += CARRY51(s1);
    s1 &= MASK51;
    s3 += CARRY51(s2);
    s2 &= MASK51;
    s4 += CARRY51(s3);
    s3 &= MASK51;
    s0 += 19 * CARRY51(s4);
    s4 &= MASK51;
    s1 += CARRY51(s0);
    s0 &= MASK51;

    h->v[0] = s0;
    h->v[1] = s1;
    h->v[2] = s2;
    h->v[3] = s3;
    h->v[4] = s4;
}

static inline void fe_carry_wide(fe *h, unsigned __int128 r0, unsigned __int128 r1,
                                 unsigned __int128 r2, unsigned __int128 r3, unsigned __int128 r4)
{
    uint64_t s0, s1, s2, s3, s4, q;

    q = (uint64_t)CARRY51(r0);
    s0 = (uint64_t)r0 & MASK51;
    r1 += q;
    q = (uint64_t)CARRY51(r1);
    s1 = (uint64_t)r1 & MASK51;
    r2 += q;
    q = (uint64_t)CARRY51(r2);
    s2 = (uint64_t)r2 & MASK51;
    r3 += q;
    q = (uint64_t)CARRY51(r3);
    s3 = (uint64_t)r3 & MASK51;
    r4 += q;
    q = (uint64_t)CARRY51(r4);
    s4 = (uint64_t)r4 & MASK51;

    s0 += q * 19;
    s1 += CARRY51(s0);
    s0 &= MASK51;

    h->v[0] = s0;
    h->v[1] = s1;
    h->v[2] = s2;
    h->v[3] = s3;
    h->v[4] = s4;
}

void cced25519_fe_mul(fe *h, const fe *f, const fe *g)
{
    const uint64_t f0 = f->v[0], f1 = f->v[1], f2 = f->v[2], f3 = f->v[3], f4 = f->v[4];
    const uint64_t g0 = g->v[0], g1 = g->v[1], g2 = g->v[2], g3 = g->v[3], g4 = g->v[4];
    const uint64_t g1_19 = 19 * g1, g2_19 = 19 * g2, g3_19 = 19 * g3, g4_19 = 19 * g4;
    unsigned __int128 r0, r1, r2, r3, r4;

    r0 = (unsigned __int128)f0 * g0 + (unsigned __int128)f1 * g4_19 +
         (unsigned __int128)f2 * g3_19 + (unsigned __int128)f3 * g2_19 +
         (unsigned __int128)f4 * g1_19;
    r1 = (unsigned __int128)f0 * g1 + (unsigned __int128)f1 * g0 + (unsigned __int128)f2 * g4_19 +
         (unsigned __int128)f3 * g3_19 + (unsigned __int128)f4 * g2_19;
    r2 = (unsigned __int128)f0 * g2 + (unsigned __int128)f1 * g1 + (unsigned __int128)f2 * g0 +
         (unsigned __int128)f3 * g4_19 + (unsigned __int128)f4 * g3_19;
    r3 = (unsigned __int128)f0 * g3 + (unsigned __int128)f1 * g2 + (unsigned __int128)f2 * g1 +
         (unsigned __int128)f3 * g0 + (unsigned __int128)f4 * g4_19;
    r4 = (unsigned __int128)f0 * g4 + (unsigned __int128)f1 * g3 + (unsigned __int128)f2 * g2 +
         (unsigned __int128)f3 * g1 + (unsigned __int128)f4 * g0;
    fe_carry_wide(h, r0, r1, r2, r3, r4);
}

static void fe_sq(fe *h, const fe *f)
{
    const uint64_t f0 = f->v[0], f1 = f->v[1], f2 = f->v[2], f3 = f->v[3], f4 = f->v[4];
    const uint64_t f0_2 = 2 * f0, f1_2 = 2 * f1;
    const uint64_t f1_38 = 38 * f1, f2_38 = 38 * f2, f3_38 = 38 * f3;
    const uint64_t f3_19 = 19 * f3, f4_19 = 19 * f4;
    unsigned __int128 r0, r1, r2, r3, r4;

    r0 = (unsigned __int128)f0 * f0 + (unsigned __int128)f1_38 * f4 + (unsigned __int128)f2_38 * f3;
    r1 = (unsigned __int128)f0_2 * f1 + (unsigned __int128)f2_38 * f4 +
         (unsigned __int128)f3_19 * f3;
    r2 = (unsigned __int128)f0_2 * f2 + (unsigned __int128)f1 * f1 + (unsigned __int128)f3_38 * f4;
    r3 =
        (unsigned __int128)f0_2 * f3 + (unsigned __int128)f1_2 * f2 + (unsigned __int128)f4_19 * f4;
    r4 = (unsigned __int128)f0_2 * f4 + (unsigned __int128)f1_2 * f3 + (unsigned __int128)f2 * f2;
    fe_carry_wide(h, r0, r1, r2, r3, r4);
}

static void fe_neg(fe *h, const fe *f)
{
    fe zero;

    fe_0(&zero);
    cced25519_fe_sub(h, &zero, f);
}

/* h = 1/f, by the fixed addition chain for p - 2. */
static void fe_invert(fe *h, const fe *f)
{
    fe t0, t1, t2, t3;
    int i;

    fe_sq(&t0, f);
    fe_sq(&t1, &t0);
    fe_sq(&t1, &t1);
    cced25519_fe_mul(&t1, f, &t1);
    cced25519_fe_mul(&t0, &t0, &t1);
    fe_sq(&t2, &t0);
    cced25519_fe_mul(&t1, &t1, &t2);
    fe_sq(&t2, &t1);
    for (i = 1; i < 5; i++) {
        fe_sq(&t2, &t2);
    }
    cced25519_fe_mul(&t1, &t2, &t1);
    fe_sq(&t2, &t1);
    for (i = 1; i < 10; i++) {
        fe_sq(&t2, &t2);
    }
    cced25519_fe_mul(&t2, &t2, &t1);
    fe_sq(&t3, &t2);
    for (i = 1; i < 20; i++) {
        fe_sq(&t3, &t3);
    }
    cced25519_fe_mul(&t2, &t3, &t2);
    fe_sq(&t2, &t2);
    for (i = 1; i < 10; i++) {
        fe_sq(&t2, &t2);
    }
    cced25519_fe_mul(&t1, &t2, &t1);
    fe_sq(&t2, &t1);
    for (i = 1; i < 50; i++) {
        fe_sq(&t2, &t2);
    }
    cced25519_fe_mul(&t2, &t2, &t1);
    fe_sq(&t3, &t2);
    for (i = 1; i < 100; i++) {
        fe_sq(&t3, &t3);
    }
    cced25519_fe_mul(&t2, &t3, &t2);
    fe_sq(&t2, &t2);
    for (i = 1; i < 50; i++) {
        fe_sq(&t2, &t2);
    }
    cced25519_fe_mul(&t1, &t2, &t1);
    fe_sq(&t1, &t1);
    for (i = 1; i < 5; i++) {
        fe_sq(&t1, &t1);
    }
    cced25519_fe_mul(h, &t1, &t0);
}

/* h = f^(2^252 - 3), the exponent the square-root step needs. */
static void fe_pow22523(fe *h, const fe *f)
{
    fe t0, t1, t2;
    int i;

    fe_sq(&t0, f);
    fe_sq(&t1, &t0);
    fe_sq(&t1, &t1);
    cced25519_fe_mul(&t1, f, &t1);
    cced25519_fe_mul(&t0, &t0, &t1);
    fe_sq(&t0, &t0);
    cced25519_fe_mul(&t0, &t1, &t0);
    fe_sq(&t1, &t0);
    for (i = 1; i < 5; i++) {
        fe_sq(&t1, &t1);
    }
    cced25519_fe_mul(&t0, &t1, &t0);
    fe_sq(&t1, &t0);
    for (i = 1; i < 10; i++) {
        fe_sq(&t1, &t1);
    }
    cced25519_fe_mul(&t1, &t1, &t0);
    fe_sq(&t2, &t1);
    for (i = 1; i < 20; i++) {
        fe_sq(&t2, &t2);
    }
    cced25519_fe_mul(&t1, &t2, &t1);
    fe_sq(&t1, &t1);
    for (i = 1; i < 10; i++) {
        fe_sq(&t1, &t1);
    }
    cced25519_fe_mul(&t0, &t1, &t0);
    fe_sq(&t1, &t0);
    for (i = 1; i < 50; i++) {
        fe_sq(&t1, &t1);
    }
    cced25519_fe_mul(&t1, &t1, &t0);
    fe_sq(&t2, &t1);
    for (i = 1; i < 100; i++) {
        fe_sq(&t2, &t2);
    }
    cced25519_fe_mul(&t1, &t2, &t1);
    fe_sq(&t1, &t1);
    for (i = 1; i < 50; i++) {
        fe_sq(&t1, &t1);
    }
    cced25519_fe_mul(&t0, &t1, &t0);
    fe_sq(&t0, &t0);
    fe_sq(&t0, &t0);
    cced25519_fe_mul(h, &t0, f);
}

/* Returns 0 and writes the canonical encoding of h. */
void cced25519_fe_tobytes(unsigned char s[32], const fe *h)
{
    uint64_t t[5], u[5], c, mask;
    int i;

    for (i = 0; i < 5; i++) {
        t[i] = h->v[i];
    }
    /* Three passes fully carry limbs that may have grown to 2^54 in fe_add. */
    for (int pass = 0; pass < 3; pass++) {
        for (i = 0; i < 4; i++) {
            c = CARRY51(t[i]);
            t[i] &= MASK51;
            t[i + 1] += c;
        }
        c = CARRY51(t[4]);
        t[4] &= MASK51;
        t[0] += c * 19;
    }

    /* t is now below 2^255; select t + 19 - 2^255 (that is, t - p) when t >= p. */
    c = 19;
    for (i = 0; i < 5; i++) {
        u[i] = t[i] + c;
        c = CARRY51(u[i]);
        u[i] &= MASK51;
    }
    mask = (uint64_t)0 - c;
    for (i = 0; i < 5; i++) {
        t[i] = (u[i] & mask) | (t[i] & ~mask);
    }
    {
        uint64_t w[4];

        w[0] = t[0] | (t[1] << 51);
        w[1] = (t[1] >> 13) | (t[2] << 38);
        w[2] = (t[2] >> 26) | (t[3] << 25);
        w[3] = (t[3] >> 39) | (t[4] << 12);
        for (i = 0; i < 8; i++) {
            s[i] = (unsigned char)(w[0] >> (8 * i));
            s[8 + i] = (unsigned char)(w[1] >> (8 * i));
            s[16 + i] = (unsigned char)(w[2] >> (8 * i));
            s[24 + i] = (unsigned char)(w[3] >> (8 * i));
        }
    }
}

/* Returns 0 when the 32-byte little-endian value is a canonical y < p. */
int cced25519_fe_frombytes(fe *h, const unsigned char s[32])
{
    uint64_t t[5], c;

    h->v[0] = load64(s) & MASK51;
    h->v[1] = (load64(s + 6) >> 3) & MASK51;
    h->v[2] = (load64(s + 12) >> 6) & MASK51;
    h->v[3] = (load64(s + 19) >> 1) & MASK51;
    h->v[4] = (load64(s + 24) >> 12) & MASK51;

    /* y >= p exactly when adding 19 carries out of bit 255. */
    c = 19;
    for (int i = 0; i < 5; i++) {
        t[i] = h->v[i] + c;
        c = CARRY51(t[i]);
    }
    return c != 0 ? -1 : 0;
}

static int fe_isnegative(const fe *f)
{
    unsigned char s[32];

    cced25519_fe_tobytes(s, f);
    return s[0] & 1;
}

static int fe_isnonzero(const fe *f)
{
    unsigned char s[32];
    unsigned int acc = 0;

    cced25519_fe_tobytes(s, f);
    for (int i = 0; i < 32; i++) {
        acc |= (unsigned int)s[i];
    }
    return acc != 0;
}

static void ge_cmov(ge *r, const ge *a, uint64_t b)
{
    fe_cmov(&r->X, &a->X, b);
    fe_cmov(&r->Y, &a->Y, b);
    fe_cmov(&r->Z, &a->Z, b);
    fe_cmov(&r->T, &a->T, b);
}

void cced25519_ge_add(ge *r, const ge *p, const ge *q)
{
    fe a, b, c, d, e, f, g, h, t;

    cced25519_fe_sub(&a, &p->Y, &p->X);
    cced25519_fe_sub(&t, &q->Y, &q->X);
    cced25519_fe_mul(&a, &a, &t);
    cced25519_fe_add(&b, &p->Y, &p->X);
    cced25519_fe_add(&t, &q->Y, &q->X);
    cced25519_fe_mul(&b, &b, &t);
    cced25519_fe_mul(&c, &p->T, &q->T);
    cced25519_fe_mul(&c, &c, &FE_D2);
    cced25519_fe_mul(&d, &p->Z, &q->Z);
    cced25519_fe_add(&d, &d, &d);
    cced25519_fe_sub(&e, &b, &a);
    cced25519_fe_sub(&f, &d, &c);
    cced25519_fe_add(&g, &d, &c);
    cced25519_fe_add(&h, &b, &a);
    cced25519_fe_mul(&r->X, &e, &f);
    cced25519_fe_mul(&r->Y, &g, &h);
    cced25519_fe_mul(&r->T, &e, &h);
    cced25519_fe_mul(&r->Z, &f, &g);
}

static void ge_double(ge *r, const ge *p)
{
    fe a, b, c, d, e, f, g, h;

    fe_sq(&a, &p->X);
    fe_sq(&b, &p->Y);
    fe_sq(&c, &p->Z);
    cced25519_fe_add(&c, &c, &c);
    fe_neg(&d, &a);
    cced25519_fe_add(&e, &p->X, &p->Y);
    fe_sq(&e, &e);
    cced25519_fe_sub(&e, &e, &a);
    cced25519_fe_sub(&e, &e, &b);
    cced25519_fe_add(&g, &d, &b);
    cced25519_fe_sub(&f, &g, &c);
    cced25519_fe_sub(&h, &d, &b);
    cced25519_fe_mul(&r->X, &e, &f);
    cced25519_fe_mul(&r->Y, &g, &h);
    cced25519_fe_mul(&r->T, &e, &h);
    cced25519_fe_mul(&r->Z, &f, &g);
}

static void ge_identity(ge *h)
{
    fe_0(&h->X);
    fe_1(&h->Y);
    fe_1(&h->Z);
    fe_0(&h->T);
}

void cced25519_ge_encode2(unsigned char s1[32], const ge *h1, unsigned char s2[32], const ge *h2)
{
    fe zi, z1i, z2i, x, y;

    cced25519_fe_mul(&zi, &h1->Z, &h2->Z);
    fe_invert(&zi, &zi);
    cced25519_fe_mul(&z1i, &zi, &h2->Z);
    cced25519_fe_mul(&z2i, &zi, &h1->Z);

    cced25519_fe_mul(&x, &h1->X, &z1i);
    cced25519_fe_mul(&y, &h1->Y, &z1i);
    cced25519_fe_tobytes(s1, &y);
    s1[31] ^= (unsigned char)((unsigned int)fe_isnegative(&x) << 7);

    cced25519_fe_mul(&x, &h2->X, &z2i);
    cced25519_fe_mul(&y, &h2->Y, &z2i);
    cced25519_fe_tobytes(s2, &y);
    s2[31] ^= (unsigned char)((unsigned int)fe_isnegative(&x) << 7);

    cc_clear(sizeof(zi), &zi);
    cc_clear(sizeof(z1i), &z1i);
    cc_clear(sizeof(z2i), &z2i);
    cc_clear(sizeof(x), &x);
    cc_clear(sizeof(y), &y);
}

int cced25519_fe_matches(const uint64_t f[5], const uint64_t g[5])
{
    fe a, b, want, got;
    unsigned char w[32], v[32];
    int same = 1;

    for (int i = 0; i < 5; i++) {
        a.v[i] = f[i] & 0x3fffffffffffffULL;
        b.v[i] = g[i] & 0x3fffffffffffffULL;
    }
    fe_mul_ref(&want, &a, &b);
    cced25519_fe_mul(&got, &a, &b);
    cced25519_fe_tobytes(w, &want);
    cced25519_fe_tobytes(v, &got);
    same &= memcmp(w, v, 32) == 0;
    fe_sq_ref(&want, &a);
    fe_sq(&got, &a);
    cced25519_fe_tobytes(w, &want);
    cced25519_fe_tobytes(v, &got);
    same &= memcmp(w, v, 32) == 0;
    for (int i = 0; i < 5; i++) {
        same &= got.v[i] < ((uint64_t)1 << 52);
    }
    return same;
}

void cced25519_ge_encode(unsigned char s[32], const ge *h)
{
    fe zi, x, y;

    fe_invert(&zi, &h->Z);
    cced25519_fe_mul(&x, &h->X, &zi);
    cced25519_fe_mul(&y, &h->Y, &zi);
    cced25519_fe_tobytes(s, &y);
    s[31] ^= (unsigned char)((unsigned int)fe_isnegative(&x) << 7);
}

int cced25519_ge_decode(ge *h, const unsigned char s[32])
{
    fe u, v, v3, vxx, check;
    unsigned char t[32];
    unsigned int sign;

    memcpy(t, s, sizeof(t));
    sign = (unsigned int)(t[31] >> 7);
    t[31] &= 0x7f;
    if (cced25519_fe_frombytes(&h->Y, t) != 0) {
        return -1;
    }
    fe_1(&h->Z);
    fe_sq(&u, &h->Y);
    cced25519_fe_mul(&v, &u, &FE_D);
    cced25519_fe_sub(&u, &u, &FE_ONE); /* u = y^2 - 1 */
    cced25519_fe_add(&v, &v, &FE_ONE); /* v = d y^2 + 1 */

    fe_sq(&v3, &v);
    cced25519_fe_mul(&v3, &v3, &v); /* v3 = v^3 */
    fe_sq(&h->X, &v3);
    cced25519_fe_mul(&h->X, &h->X, &v);
    cced25519_fe_mul(&h->X, &h->X, &u); /* x = u v^7 */
    fe_pow22523(&h->X, &h->X);
    cced25519_fe_mul(&h->X, &h->X, &v3);
    cced25519_fe_mul(&h->X, &h->X, &u); /* x = u v^3 (u v^7)^((p-5)/8) */

    fe_sq(&vxx, &h->X);
    cced25519_fe_mul(&vxx, &vxx, &v);
    cced25519_fe_sub(&check, &vxx, &u);
    if (fe_isnonzero(&check)) {
        cced25519_fe_add(&check, &vxx, &u);
        if (fe_isnonzero(&check)) {
            return -1;
        }
        cced25519_fe_mul(&h->X, &h->X, &FE_SQRTM1);
    }
    if (!fe_isnonzero(&h->X) && sign != 0) {
        return -1; /* x = 0 with the sign bit set is not a point encoding */
    }
    if ((unsigned int)fe_isnegative(&h->X) != sign) {
        fe_neg(&h->X, &h->X);
    }
    cced25519_fe_mul(&h->T, &h->X, &h->Y);
    return 0;
}

int cced25519_ge_base(ge *h)
{
    static const unsigned char base[32] = {
        0x58, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
        0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
        0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    };

    return cced25519_ge_decode(h, base);
}

void cced25519_ge_scalarmult_ref(ge *r, const ge *p, const unsigned char s[32])
{
    ge q, t;

    ge_identity(&q);
    for (int i = 255; i >= 0; i--) {
        uint64_t bit = (uint64_t)((s[(unsigned)i >> 3] >> ((unsigned)i & 7)) & 1);
        ge_double(&q, &q);
        cced25519_ge_add(&t, &q, p);
        ge_cmov(&q, &t, bit);
    }
    *r = q;
}

void cced25519_ge_scalarmult(ge *r, const ge *p, const unsigned char s[32])
{
    ge table[16], q, pick;

    ge_identity(&table[0]);
    table[1] = *p;
    for (int i = 2; i < 16; i++) {
        cced25519_ge_add(&table[i], &table[i - 1], p);
    }

    ge_identity(&q);
    for (int i = 63; i >= 0; i--) {
        const uint64_t digit = (uint64_t)(s[(unsigned)i >> 1] >> (4 * ((unsigned)i & 1))) & 15;

        ge_double(&q, &q);
        ge_double(&q, &q);
        ge_double(&q, &q);
        ge_double(&q, &q);
        pick = table[0];
        for (uint64_t e = 1; e < 16; e++) {
            ge_cmov(&pick, &table[e], ((e ^ digit) - 1) >> 63);
        }
        cced25519_ge_add(&q, &q, &pick);
    }
    *r = q;
    cc_clear(sizeof(table), table);
    cc_clear(sizeof(q), &q);
    cc_clear(sizeof(pick), &pick);
}

static const fe cced25519_base_table[CCED25519_BASE_WINDOWS][CCED25519_BASE_ENTRIES][3] = {
    {
        {{{0x493c6f58c3b85ULL, 0x0df7181c325f7ULL, 0x0f50b0b3e4cb7ULL, 0x5329385a44c32ULL,
           0x07cf9d3a33d4bULL}},
         {{0x03905d740913eULL, 0x0ba2817d673a2ULL, 0x23e2827f4e67cULL, 0x133d2e0c21a34ULL,
           0x44fd2f9298f81ULL}},
         {{0x11205877aaa68ULL, 0x479955893d579ULL, 0x50d66309b67a0ULL, 0x2d42d0dbee5eeULL,
           0x6f117b689f0c6ULL}}},
        {{{0x4e7fc933c71d7ULL, 0x2cf41feb6b244ULL, 0x7581c0a7d1a76ULL, 0x7172d534d32f0ULL,
           0x590c063fa87d2ULL}},
         {{0x1a56042b4d5a8ULL, 0x189cc159ed153ULL, 0x5b8deaa3cae04ULL, 0x2aaf04f11b5d8ULL,
           0x6bb595a669c92ULL}},
         {{0x2a8b3a59b7a5fULL, 0x3abb359ef087fULL, 0x4f5a8c4db05afULL, 0x5b9a807d04205ULL,
           0x701af5b13ea50ULL}}},
        {{{0x5b0a84cee9730ULL, 0x61d10c97155e4ULL, 0x4059cc8096a10ULL, 0x47a608da8014fULL,
           0x7a164e1b9a80fULL}},
         {{0x11fe8a4fcd265ULL, 0x7bcb8374faaccULL, 0x52f5af4ef4d4fULL, 0x5314098f98d10ULL,
           0x2ab91587555bdULL}},
         {{0x6933f0dd0d889ULL, 0x44386bb4c4295ULL, 0x3cb6d3162508cULL, 0x26368b872a2c6ULL,
           0x5a2826af12b9bULL}}},
        {{{0x351b98efc099fULL, 0x68fbfa4a7050eULL, 0x42a49959d971bULL, 0x393e51a469efdULL,
           0x680e910321e58ULL}},
         {{0x6050a056818bfULL, 0x62acc1f5532bfULL, 0x28141ccc9fa25ULL, 0x24d61f471e683ULL,
           0x27933f4c7445aULL}},
         {{0x3fbe9c476ff09ULL, 0x0af6b982e4b42ULL, 0x0ad1251ba78e5ULL, 0x715aeedee7c88ULL,
           0x7f9d0cbf63553ULL}}},
        {{{0x2bc4408a5bb33ULL, 0x078ebdda05442ULL, 0x2ffb112354123ULL, 0x375ee8df5862dULL,
           0x2945ccf146e20ULL}},
         {{0x182c3a447d6baULL, 0x22964e536eff2ULL, 0x192821f540053ULL, 0x2f9f19e788e5cULL,
           0x154a7e73eb1b5ULL}},
         {{0x3dbf1812a8285ULL, 0x0fa17ba3f9797ULL, 0x6f69cb49c3820ULL, 0x34d5a0db3858dULL,
           0x43aabe696b3bbULL}}},
        {{{0x4eeeb77157131ULL, 0x1201915f10741ULL, 0x1669cda6c9c56ULL, 0x45ec032db346dULL,
           0x51e57bb6a2cc3ULL}},
         {{0x006b67b7d8ca4ULL, 0x084fa44e72933ULL, 0x1154ee55d6f8aULL, 0x4425d842e7390ULL,
           0x38b64c41ae417ULL}},
         {{0x4326702ea4b71ULL, 0x06834376030b5ULL, 0x0ef0512f9c380ULL, 0x0f1a9f2512584ULL,
           0x10b8e91a9f0d6ULL}}},
        {{{0x25cd0944ea3bfULL, 0x75673b81a4d63ULL, 0x150b925d1c0d4ULL, 0x13f38d9294114ULL,
           0x461bea69283c9ULL}},
         {{0x72c9aaa3221b1ULL, 0x267774474f74dULL, 0x064b0e9b28085ULL, 0x3f04ef53b27c9ULL,
           0x1d6edd5d2e531ULL}},
         {{0x36dc801b8b3a2ULL, 0x0e0a7d4935e30ULL, 0x1deb7cecc0d7dULL, 0x053a94e20dd2cULL,
           0x7a9fbb1c6a0f9ULL}}},
        {{{0x7596604dd3e8fULL, 0x6fc510e058b36ULL, 0x3670c8db2cc0dULL, 0x297d899ce332fULL,
           0x0915e76061bceULL}},
         {{0x75dedf39234d9ULL, 0x01c36ab1f3c54ULL, 0x0f08fee58f5daULL, 0x0e19613a0d637ULL,
           0x3a9024a1320e0ULL}},
         {{0x1f5d9c9a2911aULL, 0x7117994fafcf8ULL, 0x2d8a8cae28dc5ULL, 0x74ab1b2090c87ULL,
           0x26907c5c2ecc4ULL}}},
        {{{0x6678aa6a8632fULL, 0x5ea3788d8b365ULL, 0x21bd6d6994279ULL, 0x7ace75919e4e3ULL,
           0x34b9ed338add7ULL}},
         {{0x6217e039d8064ULL, 0x6dea408337e6dULL, 0x57ac112628206ULL, 0x647cb65e30473ULL,
           0x49c05a51fadc9ULL}},
         {{0x4e8bf9045af1bULL, 0x514e33a45e0d6ULL, 0x7533c5b8bfe0fULL, 0x583557b7e14c9ULL,
           0x73c172021b008ULL}}},
        {{{0x593d2b360748eULL, 0x282c2fc0affe3ULL, 0x555191917d4d3ULL, 0x0f686aa81b1cdULL,
           0x43ac7628aae59ULL}},
         {{0x3558e227081ddULL, 0x6ccb53e05eebeULL, 0x770e56013e060ULL, 0x3814239cba2faULL,
           0x0353832c4950bULL}},
         {{0x52ae403d0f8d8ULL, 0x17a7e0c681a07ULL, 0x4c6d424743073ULL, 0x673ff8b4f87b3ULL,
           0x0ec62af470bf4ULL}}},
        {{{0x700848a802adeULL, 0x1e04605c4e5f7ULL, 0x5c0d01b9767fbULL, 0x7d7889f42388bULL,
           0x4275aae2546d8ULL}},
         {{0x75b0249864348ULL, 0x52ee11070262bULL, 0x237ae54fb5acdULL, 0x3bfd1d03aaab5ULL,
           0x18ab598029d5cULL}},
         {{0x32cc5fd6089e9ULL, 0x426505c949b05ULL, 0x46a18880c7ad2ULL, 0x4a4221888ccdaULL,
           0x3dc65522b53dfULL}}},
        {{{0x58042a71e7539ULL, 0x2fb069a353c46ULL, 0x069be4e2378f7ULL, 0x6ac22f66e9738ULL,
           0x078aafde8d3cdULL}},
         {{0x78375b53d54b9ULL, 0x219964b6490adULL, 0x3576f748ecafeULL, 0x176c426fdb72bULL,
           0x7956ece28a602ULL}},
         {{0x594d87f944553ULL, 0x47449c3017dd4ULL, 0x25d9187d9b368ULL, 0x0637fe5ac4d7aULL,
           0x37c6a5151c83dULL}}},
        {{{0x0c222a2007f6dULL, 0x356b79bdb77eeULL, 0x41ee81efe12ceULL, 0x120a9bd07097dULL,
           0x234fd7eec346fULL}},
         {{0x7013b327fbf93ULL, 0x1336eeded6a0dULL, 0x2b565a2bbf3afULL, 0x253ce89591955ULL,
           0x0267882d17602ULL}},
         {{0x0a119732ea378ULL, 0x63bf1ba8e2a6cULL, 0x69f94cc90df9aULL, 0x431d1779bfc48ULL,
           0x497ba6fdaa097ULL}}},
        {{{0x070ec3f213df2ULL, 0x00afdf530e4dfULL, 0x206f756009dffULL, 0x3180d23a60214ULL,
           0x6eaf60b2464d1ULL}},
         {{0x38a44d4171280ULL, 0x1fb6f94663bfbULL, 0x3b11ea739a6c8ULL, 0x06908972b78b7ULL,
           0x2df0ea2c5b3c8ULL}},
         {{0x1c5877a1e1b82ULL, 0x5b45537ea92d4ULL, 0x32c6eabc08e5fULL, 0x649ce0fefb81fULL,
           0x24bf7e3cd8ba9ULL}}},
        {{{0x6cc0313cfeaa0ULL, 0x1a313848da499ULL, 0x7cb534219230aULL, 0x39596dedefd60ULL,
           0x61e22917f12deULL}},
         {{0x3cd86468ccf0bULL, 0x48553221ac081ULL, 0x6c9464b4e0a6eULL, 0x75fba84180403ULL,
           0x43b5cd4218d05ULL}},
         {{0x2762f9bd0b516ULL, 0x1c6e7fbddcbb3ULL, 0x75909c3ace2bdULL, 0x42101972d3ec9ULL,
           0x511d61210ae4dULL}}},
    },
    {
        {{{0x34c597c6691aeULL, 0x7a150b6990fc4ULL, 0x52beb9d922274ULL, 0x70eed7164861aULL,
           0x0a871e070c6a9ULL}},
         {{0x07d44744346beULL, 0x282b6a564a81dULL, 0x4ed80f875236bULL, 0x6fbbe1d450c50ULL,
           0x4eb728c12fcdbULL}},
         {{0x1b5994bbc8989ULL, 0x74b7ba84c0660ULL, 0x75678f1cdaeb8ULL, 0x23206b0d6f10cULL,
           0x3ee7300f2685dULL}}},
        {{{0x27947841e7518ULL, 0x32c7388dae87fULL, 0x414add3971be9ULL, 0x01850832f0ef1ULL,
           0x7d47c6a2cfb89ULL}},
         {{0x255e49e7dd6b7ULL, 0x38c2163d59ebaULL, 0x3861f2a005845ULL, 0x2e11e4ccbaec9ULL,
           0x1381576297912ULL}},
         {{0x2d0148ef0d6e0ULL, 0x3522a8de787fbULL, 0x2ee055e74f9d2ULL, 0x64038f6310813ULL,
           0x148cf58d34c9eULL}}},
        {{{0x72f7d9ae4756dULL, 0x7711e690ffc4aULL, 0x582a2355b0d16ULL, 0x0dccfe885b6b4ULL,
           0x278febad4eaeaULL}},
         {{0x492f67934f027ULL, 0x7ded0815528d4ULL, 0x58461511a6612ULL, 0x5ea2e50de1544ULL,
           0x3ff2fa1ebd5dbULL}},
         {{0x2681f8c933966ULL, 0x3840521931635ULL, 0x674f14a308652ULL, 0x3bd9c88a94890ULL,
           0x4104dd02fe9c6ULL}}},
        {{{0x14e06db096ab8ULL, 0x1219c89e6b024ULL, 0x278abd486a2dbULL, 0x240b292609520ULL,
           0x0165b5a48efcaULL}},
         {{0x2bf5e1124422aULL, 0x673146756ae56ULL, 0x14ad99a87e830ULL, 0x1eaca65b080fdULL,
           0x2c863b00afaf5ULL}},
         {{0x0a474a0846a76ULL, 0x099a5ef981e32ULL, 0x2a8ae3c4bbfe6ULL, 0x45c34af14832cULL,
           0x591b67d9bffecULL}}},
        {{{0x1b3719f18b55dULL, 0x754318c83d337ULL, 0x27c17b7919797ULL, 0x145b084089b61ULL,
           0x489b4f8670301ULL}},
         {{0x70d1c80b49bfaULL, 0x3d57e7d914625ULL, 0x3c0722165e545ULL, 0x5e5b93819e04fULL,
           0x3de02ec7ca8f7ULL}},
         {{0x2102d3aeb92efULL, 0x68c22d50c3a46ULL, 0x42ea89385894eULL, 0x75f9ebf55f38cULL,
           0x49f5fbba496cbULL}}},
        {{{0x5628c1e9c572eULL, 0x598b108e822abULL, 0x55d8fae29361aULL, 0x0adc8d1a97b28ULL,
           0x06a1a6c288675ULL}},
         {{0x49a108a5bcfd4ULL, 0x6178c8e7d6612ULL, 0x1f03473710375ULL, 0x73a49614a6098ULL,
           0x5604a86dcbfa6ULL}},
         {{0x0d1d47c1764b6ULL, 0x01c08316a2e51ULL, 0x2b3db45c95045ULL, 0x1634f818d300cULL,
           0x20989e89fe274ULL}}},
        {{{0x4278b85eaec2eULL, 0x0ef59657be2ceULL, 0x72fd169588770ULL, 0x2e9b205260b30ULL,
           0x730b9950f7059ULL}},
         {{0x777fd3a2dcc7fULL, 0x594a9fb124932ULL, 0x01f8e80ca15f0ULL, 0x714d13cec3269ULL,
           0x0403ed1d0ca67ULL}},
         {{0x32d35874ec552ULL, 0x1f3048df1b929ULL, 0x300d73b179b23ULL, 0x6e67be5a37d0bULL,
           0x5bd7454308303ULL}}},
        {{{0x4932115e7792aULL, 0x457b9bbb930b8ULL, 0x68f5d8b193226ULL, 0x4164e8f1ed456ULL,
           0x5bb7db123067fULL}},
         {{0x2d19528b24cc2ULL, 0x4ac66b8302ff3ULL, 0x701c8d9fdad51ULL, 0x6c1b35c5b3727ULL,
           0x133a78007380aULL}},
         {{0x1f467c6ca62beULL, 0x2c4232a5dc12cULL, 0x7551dc013b087ULL, 0x0690c11b03bcdULL,
           0x740dca6d58f0eULL}}},
        {{{0x6f336dcbab6b2ULL, 0x25a7bbfcfaf10ULL, 0x72b5eabe83318ULL, 0x65c3ca20024afULL,
           0x428a79c1e6dc8ULL}},
         {{0x16048dce43aafULL, 0x62b45019cd2d3ULL, 0x6998fcb1dbd0cULL, 0x7df60dca4e044ULL,
           0x103235cc1b248ULL}},
         {{0x4367f4a713b5bULL, 0x36354a312d97fULL, 0x5116aa8b9f36dULL, 0x43bb17cf02fcaULL,
           0x715262d4127acULL}}},
        {{{0x7af2a977c6a08ULL, 0x12eed540f2afdULL, 0x251061e5e6f0fULL, 0x73abe6cf2739dULL,
           0x70287d2c82e50ULL}},
         {{0x0c92566bcfeb4ULL, 0x601047ccdd21bULL, 0x3422d0407d74fULL, 0x295579aad2b99ULL,
           0x231640de46586ULL}},
         {{0x45a96aa81046bULL, 0x63301b7c84c1eULL, 0x1657cc9748613ULL, 0x7440b825edc2fULL,
           0x43851c16d8334ULL}}},
        {{{0x0e1b5e20733cfULL, 0x69855e0f3f575ULL, 0x221636026eac6ULL, 0x54b9c55cd0110ULL,
           0x4218447a5274fULL}},
         {{0x5c3432b75ef7fULL, 0x4f7bc22c77767ULL, 0x6f9035cdd870cULL, 0x53d4bb8d14e34ULL,
           0x638cfa67132eeULL}},
         {{0x59318190df1f8ULL, 0x5ef7f46724658ULL, 0x725c71ee45c1aULL, 0x2ec0d69cb084cULL,
           0x40b74afef2be4ULL}}},
        {{{0x5d0b66735aa76ULL, 0x3fa6a63d9306dULL, 0x0dd3ce2d8ffffULL, 0x4b77a78c49d95ULL,
           0x3f591c4e0c4f8ULL}},
         {{0x061e4810fed7bULL, 0x699f3499d7f94ULL, 0x5c3f6157c3551ULL, 0x74b050f841227ULL,
           0x6c62b751b795eULL}},
         {{0x7d9fa35f26febULL, 0x64316ca0b628fULL, 0x5fe963c217c09ULL, 0x008a1ef8b1c3dULL,
           0x317be8e4d6916ULL}}},
        {{{0x4a3b8b8dcb339ULL, 0x4a4589af0c6dfULL, 0x3a357fc8e9a2cULL, 0x44573d000b316ULL,
           0x4a6ff1b1aaca2ULL}},
         {{0x12c7901c1c104ULL, 0x32e7b95437f61ULL, 0x05db1769cc02dULL, 0x67f8565798951ULL,
           0x71039a31e29e2ULL}},
         {{0x590ed40a3c01cULL, 0x4f6b9452fc48bULL, 0x1ca98a814678bULL, 0x11734bbe30559ULL,
           0x632f8aed4a849ULL}}},
        {{{0x3745f056baa18ULL, 0x693572c29bb05ULL, 0x1a951d3f8d1fdULL, 0x7c4b8c0bf7f04ULL,
           0x36731694b87e1ULL}},
         {{0x6436f86ee10eeULL, 0x1f51ae51082d6ULL, 0x2f27f5f36b45bULL, 0x4b995407c2bdcULL,
           0x5daa1454ed419ULL}},
         {{0x7b7398104cf17ULL, 0x5a9d45b948100ULL, 0x690ef5b79a978ULL, 0x7ccc4f9955f97ULL,
           0x3e11a7903ae5aULL}}},
        {{{0x60b01223457fcULL, 0x1cf1214917641ULL, 0x13ce7a16df285ULL, 0x0114ffda52c04ULL,
           0x577d0f10b46cdULL}},
         {{0x0b15640790ae7ULL, 0x650302b0b133cULL, 0x5ef7c45ce1bf0ULL, 0x17c70accbc280ULL,
           0x2034c0a6aab8cULL}},
         {{0x5a369e1324158ULL, 0x63edec89ca0a2ULL, 0x190831a820412ULL, 0x05d320a2f3c62ULL,
           0x4980e4cde591dULL}}},
    },
    {
        {{{0x5b69f7b85c5e8ULL, 0x17a2d175650ecULL, 0x4cc3e6dbfc19eULL, 0x73e1d3873be0eULL,
           0x3a5f6d51b0af8ULL}},
         {{0x68756a60dac5fULL, 0x55d757b8aec26ULL, 0x3383df45f80bdULL, 0x6783f8c9f96a6ULL,
           0x20234a7789ecdULL}},
         {{0x20db67178b252ULL, 0x73aa3da2c0edaULL, 0x79045c01c70d3ULL, 0x1b37b15251059ULL,
           0x7cd682353cffeULL}}},
        {{{0x5cd6068acf4f3ULL, 0x3079afc7a74ccULL, 0x58097650b64b4ULL, 0x47fabac9c4e99ULL,
           0x3ef0253b2b2cdULL}},
         {{0x1a45bd887fab6ULL, 0x65748076dc17cULL, 0x5b98000aa11a8ULL, 0x4a1ecc9080974ULL,
           0x2838c8863bdc0ULL}},
         {{0x3b0cf4a465030ULL, 0x022b8aef57a2dULL, 0x2ad0677e925adULL, 0x4094167d7457aULL,
           0x21dcb8a606a82ULL}}},
        {{{0x500fabe7731baULL, 0x7cc53c3113351ULL, 0x7cf65fe080d81ULL, 0x3c5d966011ba1ULL,
           0x5d840dbf6c6f6ULL}},
         {{0x004468c9d9fc8ULL, 0x5da8554796b8cULL, 0x3b8be70950025ULL, 0x6d5892da6a609ULL,
           0x0bc3d08194a31ULL}},
         {{0x6380d309fe18bULL, 0x4d73c2cb8ee0dULL, 0x6b882adbac0b6ULL, 0x36eabdddd4cbeULL,
           0x3a4276232ac19ULL}}},
        {{{0x0c172db447ecbULL, 0x3f8c505b7a77fULL, 0x6a857f97f3f10ULL, 0x4fcc0567fe03aULL,
           0x0770c9e824e1aULL}},
         {{0x2432c8a7084faULL, 0x47bf73ca8a968ULL, 0x1639176262867ULL, 0x5e8df4f8010ceULL,
           0x1ff177cea16deULL}},
         {{0x1d99a45b5b5fdULL, 0x523674f2499ecULL, 0x0f8fa26182613ULL, 0x58f7398048c98ULL,
           0x39f264fd41500ULL}}},
        {{{0x34aabfe097be1ULL, 0x43bfc03253a33ULL, 0x29bc7fe91b7f3ULL, 0x0a761e4844a16ULL,
           0x65c621272c35fULL}},
         {{0x53417dbe7e29cULL, 0x54573827394f5ULL, 0x565eea6f650ddULL, 0x42050748dc749ULL,
           0x1712d73468889ULL}},
         {{0x389f8ce3193ddULL, 0x2d424b8177ce5ULL, 0x073fa0d3440cdULL, 0x139020cd49e97ULL,
           0x22f9800ab19ceULL}}},
        {{{0x29fdd9a6efdacULL, 0x7c694a9282840ULL, 0x6f7cdeee44b3aULL, 0x55a3207b25cc3ULL,
           0x4171a4d38598cULL}},
         {{0x2368a3e9ef8cbULL, 0x454aa08e2ac0bULL, 0x490923f8fa700ULL, 0x372aa9ea4582fULL,
           0x13f416cd64762ULL}},
         {{0x758aa99c94c8cULL, 0x5f6001700ff44ULL, 0x7694e488c01bdULL, 0x0d5fde948eed6ULL,
           0x508214fa574bdULL}}},
        {{{0x215bb53d003d6ULL, 0x1179e792ca8c3ULL, 0x1a0e96ac840a2ULL, 0x22393e2bb3ab6ULL,
           0x3a7758a4c86cbULL}},
         {{0x269153ed6fe4bULL, 0x72a23aef89840ULL, 0x052be5299699cULL, 0x3a5e5ef132316ULL,
           0x22f960ec6fabaULL}},
         {{0x111f693ae5076ULL, 0x3e3bfaa94ca90ULL, 0x445799476b887ULL, 0x24a0912464879ULL,
           0x5d9fd15f8de7fULL}}},
        {{{0x44d2aeed7521eULL, 0x50865d2c2a7e4ULL, 0x2705b5238ea40ULL, 0x46c70b25d3b97ULL,
           0x3bc187fa47eb9ULL}},
         {{0x408d36d63727fULL, 0x5faf8f6a66062ULL, 0x2bb892da8de6bULL, 0x769d4f0c7e2e6ULL,
           0x332f35914f8fbULL}},
         {{0x70115ea86c20cULL, 0x16d88da24ada8ULL, 0x1980622662adfULL, 0x501ebbc195a9dULL,
           0x450d81ce906fbULL}}},
        {{{0x6bb164481ba30ULL, 0x4381adefd7024ULL, 0x240970a67512dULL, 0x233f4887ffe7fULL,
           0x6d521d2b02713ULL}},
         {{0x21e63c5c0f01eULL, 0x39d9ead47067cULL, 0x50d6680c0caf6ULL, 0x6ff9f4d8a3896ULL,
           0x062f119c8add0ULL}},
         {{0x7caa6b617d75eULL, 0x7fda3536cc87cULL, 0x07c64ac93dd92ULL, 0x7971627fdc182ULL,
           0x6cc46911baf4fULL}}},
        {{{0x3a9f3596401baULL, 0x1becaf1847b63ULL, 0x4a4e43b6a7764ULL, 0x326b1643d6a08ULL,
           0x124fbf9c55a11ULL}},
         {{0x480e410929b01ULL, 0x49bd4bb5a04e4ULL, 0x4004d1e087ff9ULL, 0x5b50d305f71f4ULL,
           0x7940f668ff70cULL}},
         {{0x5b217f01b876dULL, 0x404caa41b186bULL, 0x693c53f55c32cULL, 0x66fee3fc238a4ULL,
           0x5fff202058593ULL}}},
        {{{0x45cc8a39ddc65ULL, 0x4ab0158a4c9b0ULL, 0x20a01edc3c627ULL, 0x19639f2ec2797ULL,
           0x35f5ad66c0711ULL}},
         {{0x4297e2d671e05ULL, 0x58c7dc0b86374ULL, 0x5dec5d5645311ULL, 0x02a530f3ea830ULL,
           0x3a84225830ab1ULL}},
         {{0x1a7cd67352608ULL, 0x63ea414742b6cULL, 0x7b817f76bd861ULL, 0x68d4b4c58945cULL,
           0x14df78105ce81ULL}}},
        {{{0x1db6392924049ULL, 0x0b82e6f2a7e32ULL, 0x6704bc5817497ULL, 0x65c0cfd90776eULL,
           0x1d301f6612e59ULL}},
         {{0x666758270e1aaULL, 0x0ec706c126dc5ULL, 0x63a2582c9e9dcULL, 0x3c9d4c7c89ae6ULL,
           0x744abb830edf5ULL}},
         {{0x6059f8c36fab8ULL, 0x5a5289e9afac8ULL, 0x27c697a28d618ULL, 0x1f21e0ce51d28ULL,
           0x65c35cc8ba0c7ULL}}},
        {{{0x41ea75a8620d0ULL, 0x55a44cb57ba78ULL, 0x041f973ee3661ULL, 0x43f9b6e43904fULL,
           0x20d67ccddbc09ULL}},
         {{0x56a609c66edb3ULL, 0x5801bb39467d8ULL, 0x3b0d47aba06e8ULL, 0x7630072916426ULL,
           0x35cdda5981210ULL}},
         {{0x0efd632cbf47eULL, 0x3d89bb35835e9ULL, 0x7312d027059f1ULL, 0x02a54d2574273ULL,
           0x77f69f2895ab2ULL}}},
        {{{0x0f47948604565ULL, 0x4232845435517ULL, 0x1d824ae80e7deULL, 0x3667123fdd801ULL,
           0x1c43bd858d536ULL}},
         {{0x44b7aaab37db6ULL, 0x141f65fb82222ULL, 0x7136edc90ac1cULL, 0x16a491017028dULL,
           0x7d4c6a725e10dULL}},
         {{0x0e11a1f8e7b4aULL, 0x5c46e1196b8bbULL, 0x420e031216901ULL, 0x607ffb121aeaeULL,
           0x2c24055303861ULL}}},
        {{{0x08e526c2d6d92ULL, 0x24cd6e5609b3fULL, 0x0113d859468d6ULL, 0x5307799ccc153ULL,
           0x15119e31ba71aULL}},
         {{0x18b2d8f4d3bf0ULL, 0x539aa69c79733ULL, 0x57a10ed77dcfeULL, 0x451ae71b912a4ULL,
           0x3bc09eda8aa4fULL}},
         {{0x23871361e639bULL, 0x1157a1f17c48cULL, 0x3ff2bc921ca2fULL, 0x070b4566492e8ULL,
           0x2cd4300a5aa4aULL}}},
    },
    {
        {{{0x62b434f460efbULL, 0x294c6c0fad3fcULL, 0x68368937b4c0fULL, 0x5c9f82910875bULL,
           0x237e7dbe00545ULL}},
         {{0x6f74bc53c1431ULL, 0x1c40e5dbbd9c2ULL, 0x6c8fb9cae5c97ULL, 0x4845c5ce1b7daULL,
           0x7e2e0e450b5ccULL}},
         {{0x575ed6701b430ULL, 0x4d3e17fa20026ULL, 0x791fc888c4253ULL, 0x2f1ba99078ac1ULL,
           0x71afa699b1115ULL}}},
        {{{0x23c1c473b50d6ULL, 0x3e7671de21d48ULL, 0x326fa5547a1e8ULL, 0x50e4dc25fafd9ULL,
           0x00731fbc78f89ULL}},
         {{0x66f9b3953b61dULL, 0x555f4283cccb9ULL, 0x7dd67fb1960e7ULL, 0x14707a1affed4ULL,
           0x021142e9c2b1cULL}},
         {{0x0c71848f81880ULL, 0x44bd9d8233c86ULL, 0x6e8578efe5830ULL, 0x4045b6d7041b5ULL,
           0x4c4d6f3347e15ULL}}},
        {{{0x4ddfc988f1970ULL, 0x4f6173ea365e1ULL, 0x645daf9ae4588ULL, 0x7d43763db623bULL,
           0x38bf9500a88f9ULL}},
         {{0x7eccfc17d1fc9ULL, 0x4ca280782831eULL, 0x7b8337db1d7d6ULL, 0x5116def3895fbULL,
           0x193fddaaa7e47ULL}},
         {{0x2c93c37e8876fULL, 0x3431a28c583faULL, 0x49049da8bd879ULL, 0x4b4a8407ac11cULL,
           0x6a6fb99ebf0d4ULL}}},
        {{{0x122b5b6e423c6ULL, 0x21e50dff1ddd6ULL, 0x73d76324e75c0ULL, 0x588485495418eULL,
           0x136fda9f42c5eULL}},
         {{0x6c1bb560855ebULL, 0x71f127e13ad48ULL, 0x5c6b304905aecULL, 0x3756b8e889bc7ULL,
           0x75f76914a3189ULL}},
         {{0x4dfb1a305bdd1ULL, 0x3b3ff05811f29ULL, 0x6ed62283cd92eULL, 0x65d1543ec52e1ULL,
           0x022183510be8dULL}}},
        {{{0x2710143307a7fULL, 0x3d88fb48bf3abULL, 0x249eb4ec18f7aULL, 0x136115dff295fULL,
           0x1387c441fd404ULL}},
         {{0x766385ead2d14ULL, 0x0194f8b06095eULL, 0x08478f6823b62ULL, 0x6018689d37308ULL,
           0x6a071ce17b806ULL}},
         {{0x3c3d187978af8ULL, 0x7afe1c88276baULL, 0x51df281c8ad68ULL, 0x64906bda4245dULL,
           0x3171b26aaf1edULL}}},
        {{{0x5b7d8b28a47d1ULL, 0x2c2ee149e34c1ULL, 0x776f5629afc53ULL, 0x1f4ea50fc49a9ULL,
           0x6c514a6334424ULL}},
         {{0x7319097564ca8ULL, 0x1844ebc233525ULL, 0x21d4543fdeee1ULL, 0x1ad27aaff1bd2ULL,
           0x221fd4873cf08ULL}},
         {{0x2204f3a156341ULL, 0x537414065a464ULL, 0x43c0c3bedcf83ULL, 0x5557e706ea620ULL,
           0x48daa596fb924ULL}}},
        {{{0x61d5dc84c9793ULL, 0x47de83040c29eULL, 0x189deb26507e7ULL, 0x4d4e6fadc479aULL,
           0x58c837fa0e8a7ULL}},
         {{0x28e665ca59cc7ULL, 0x165c715940dd9ULL, 0x0785f3aa11c95ULL, 0x57b98d7e38469ULL,
           0x676dd6fccad84ULL}},
         {{0x1688596fc9058ULL, 0x66f6ad403619fULL, 0x4d759a87772efULL, 0x7856e6173bea4ULL,
           0x1c4f73f2c6a57ULL}}},
        {{{0x6706efc7c3484ULL, 0x6987839ec366dULL, 0x0731f95cf7f26ULL, 0x3ae758ebce4bcULL,
           0x70459adb7daf6ULL}},
         {{0x24fbd305fa0bbULL, 0x40a98cc75a1cfULL, 0x78ce1220a7533ULL, 0x6217a10e1c197ULL,
           0x795ac80d1bf64ULL}},
         {{0x1db4991b42bb3ULL, 0x469605b994372ULL, 0x631e3715c9a58ULL, 0x7e9cfefcf728fULL,
           0x5fe162848ce21ULL}}},
        {{{0x5f8718ed12d9dULL, 0x5baa20ff97633ULL, 0x26f894b41eaf8ULL, 0x68671a451d436ULL,
           0x1d65bd894a9c7ULL}},
         {{0x67f8c0c5e532aULL, 0x22d440edf0db3ULL, 0x63bf954b71ec0ULL, 0x774f8e0b80910ULL,
           0x6eaf6def038b4ULL}},
         {{0x5056edd9d19afULL, 0x2e1250d451ac7ULL, 0x40b0eb78fd3ebULL, 0x58775f971f537ULL,
           0x387b085931884ULL}}},
        {{{0x1b83bd843ef80ULL, 0x785099e84f58bULL, 0x16c332aca1925ULL, 0x6e91b305b059cULL,
           0x23fe7564850bbULL}},
         {{0x41883c6f65f40ULL, 0x5995b50d1a590ULL, 0x5108eb6beff43ULL, 0x295624644dca5ULL,
           0x3f94f1a9bdc23ULL}},
         {{0x1f5b229efb0cfULL, 0x433d48040cfa5ULL, 0x3b4efbdd7821aULL, 0x35ab0d96754aaULL,
           0x7f61b4ad84d37ULL}}},
        {{{0x7fc7eb589d7d8ULL, 0x0c4360ef035eaULL, 0x3b8a06a641dd3ULL, 0x4efd48f835dc0ULL,
           0x2e6ff9668b091ULL}},
         {{0x0a026f12c0d8aULL, 0x7df556d7c5d5dULL, 0x2f4766ddb58e2ULL, 0x3b8806d88710cULL,
           0x1f1d1909d735fULL}},
         {{0x412f51c2e2dbcULL, 0x50a1f233b0307ULL, 0x2ff03edd30bd8ULL, 0x55645334ef696ULL,
           0x4683852098268ULL}}},
        {{{0x7d50423856f94ULL, 0x32a6636f6adbbULL, 0x0b5b2293c04e5ULL, 0x36237e84a0eb5ULL,
           0x242248a82c64aULL}},
         {{0x7cf5f66e10884ULL, 0x1f9579bb91eefULL, 0x1b3dd5c7ad292ULL, 0x6c6a2d3548002ULL,
           0x73e118d4ed1d0ULL}},
         {{0x1d04192d88051ULL, 0x1a7104b651b49ULL, 0x72f98cafce889ULL, 0x6aee15804649eULL,
           0x01cdf7aa40ddfULL}}},
        {{{0x4b9edbbeba5ecULL, 0x037aa43ca91d9ULL, 0x614ce20b4cdb2ULL, 0x02f69a4291009ULL,
           0x1ca5c367ec2b6ULL}},
         {{0x21bc721c57fffULL, 0x20a931811943dULL, 0x634ff41d4907cULL, 0x47b7e346125fbULL,
           0x209071ac1f480ULL}},
         {{0x35ac8de0ff080ULL, 0x0e8c038c2af2cULL, 0x6978eb3e2901dULL, 0x46bfd6a426bb8ULL,
           0x6caaa614a4e2fULL}}},
        {{{0x5a802760ac0feULL, 0x095ec5feb1354ULL, 0x618726cd389fcULL, 0x62a0191706696ULL,
           0x4330817fc22c0ULL}},
         {{0x1d9b6e552651fULL, 0x0ef4c9984581fULL, 0x5afe564f1f7b2ULL, 0x655bc12325ca1ULL,
           0x5dec6eda62bc7ULL}},
         {{0x40d5fa085ec5bULL, 0x4cdaacf7015beULL, 0x525c13ff049ffULL, 0x3586d918496c8ULL,
           0x38ee5aebeee7dULL}}},
        {{{0x4cca233c16c65ULL, 0x7cf74cb0ce875ULL, 0x6488dc05a6c4bULL, 0x0ba40198713a7ULL,
           0x2bd0e69041e13ULL}},
         {{0x731f63f922cc2ULL, 0x30f14059064f3ULL, 0x310a525373a13ULL, 0x11a798f51c06bULL,
           0x4f1c96cdf4aa6ULL}},
         {{0x4a3a9c4ac7e37ULL, 0x294e7b80c87e9ULL, 0x77b54abfbb3aaULL, 0x0e07e933ee303ULL,
           0x59718a4dabd48ULL}}},
    },
    {
        {{{0x265e777d1f515ULL, 0x0f1f54c1e39a5ULL, 0x2f01b95522646ULL, 0x4fdd8db9dde6dULL,
           0x654878cba97ccULL}},
         {{0x38ec78df6b0feULL, 0x13caebea36a22ULL, 0x5ebc6e54e5f6aULL, 0x32804903d0eb8ULL,
           0x2102fdba2b20dULL}},
         {{0x6e405055ce6a1ULL, 0x5024a35a532d3ULL, 0x1f69054daf29dULL, 0x15d1d0d7a8bd5ULL,
           0x0ad725db29ecbULL}}},
        {{{0x7bc0c9b056f85ULL, 0x51cfebffaffd8ULL, 0x44abbe94df549ULL, 0x7ecbbd7e33121ULL,
           0x4f675f5302399ULL}},
         {{0x267b1834e2457ULL, 0x6ae19c378bb88ULL, 0x7457b5ed9d512ULL, 0x3280d783d05fbULL,
           0x4aefcffb71a03ULL}},
         {{0x536360415171eULL, 0x2313309077865ULL, 0x251444334afbcULL, 0x2b0c3853756e8ULL,
           0x0bccbb72a2a86ULL}}},
        {{{0x55e4c50fe1296ULL, 0x05fdd13efc30dULL, 0x1c0c6c380e5eeULL, 0x3e11de3fb62a8ULL,
           0x6678fd69108f3ULL}},
         {{0x6962feab1a9c8ULL, 0x6aca28fb9a30bULL, 0x56db7ca1b9f98ULL, 0x39f58497018ddULL,
           0x4024f0ab59d6bULL}},
         {{0x6fa31636863c2ULL, 0x10ae5a67e42b0ULL, 0x27abbf01fda31ULL, 0x380a7b9e64fbcULL,
           0x2d42e2108ead4ULL}}},
        {{{0x17b0d0f537593ULL, 0x16263c0c9842eULL, 0x4ab827e4539a4ULL, 0x6370ddb43d73aULL,
           0x420bf3a79b423ULL}},
         {{0x5131594dfd29bULL, 0x3a627e98d52feULL, 0x1154041855661ULL, 0x19175d09f8384ULL,
           0x676b2608b8d2dULL}},
         {{0x0ba651c5b2b47ULL, 0x5862363701027ULL, 0x0c4d6c219c6dbULL, 0x0f03dff8658deULL,
           0x745d2ffa9c0cfULL}}},
        {{{0x6df5721d34e6aULL, 0x4f32f767a0c06ULL, 0x1d5abeac76e20ULL, 0x41ce9e104e1e4ULL,
           0x06e15be54c1dcULL}},
         {{0x25a1e2bc9c8bdULL, 0x104c8f3b037eaULL, 0x405576fa96c98ULL, 0x2e86a88e3876fULL,
           0x1ae23ceb960cfULL}},
         {{0x25d871932994aULL, 0x6b9d63b560b6eULL, 0x2df2814c8d472ULL, 0x0fbbee20aa4edULL,
           0x58ded861278ecULL}}},
        {{{0x35ba8b6c2c9a8ULL, 0x1dea58b3185bfULL, 0x4b455cd23bbbeULL, 0x5ec19c04883f8ULL,
           0x08ba696b531d5ULL}},
         {{0x73793f266c55cULL, 0x0b988a9c93b02ULL, 0x09b0ea32325dbULL, 0x37cae71c17c5eULL,
           0x2ff39de85485fULL}},
         {{0x53eeec3efc57aULL, 0x2fa9fe9022efdULL, 0x699c72c138154ULL, 0x72a751ebd1ff8ULL,
           0x120633b4947cfULL}}},
        {{{0x531474912100aULL, 0x5afcdf7c0d057ULL, 0x7a9e71b788dedULL, 0x5ef708f3b0c88ULL,
           0x07433be3cb393ULL}},
         {{0x4987891610042ULL, 0x79d9d7f5d0172ULL, 0x3c293013b9ec4ULL, 0x0c2b85f39cacaULL,
           0x35d30a99b4d59ULL}},
         {{0x144c05ce997f4ULL, 0x4960b8a347fefULL, 0x1da11f15d74f7ULL, 0x54fac19c0feadULL,
           0x2d873ede7af6dULL}}},
        {{{0x202e14e5df981ULL, 0x2ea02bc3eb54cULL, 0x38875b2883564ULL, 0x1298c513ae9ddULL,
           0x0543618a01600ULL}},
         {{0x2316443373409ULL, 0x5de95503b22afULL, 0x699201beae2dfULL, 0x3db5849ff737aULL,
           0x2e773654707faULL}},
         {{0x2bdf4974c23c1ULL, 0x4b3b9c8d261bdULL, 0x26ae8b2a9bc28ULL, 0x3068210165c51ULL,
           0x4b1443362d079ULL}}},
        {{{0x04c2481dce666ULL, 0x5929a0b603c1cULL, 0x6e83d94bf44aeULL, 0x5d46707f80356ULL,
           0x06129a399608aULL}},
         {{0x7abbdeca2bb1fULL, 0x1f6326f4315b3ULL, 0x07eb3eeda43c5ULL, 0x72f6307a63478ULL,
           0x4b9bc6b65eb3bULL}},
         {{0x384e16373339aULL, 0x4b9d4ea0da3e7ULL, 0x5975dda768cddULL, 0x358fd6ec3fafdULL,
           0x016ebc2d29edfULL}}},
        {{{0x1672ddc5e732aULL, 0x46eac82ecabe9ULL, 0x130b4a454157aULL, 0x5f827189b71aeULL,
           0x3719bfdbc4548ULL}},
         {{0x3a241c9162b28ULL, 0x00d7637f05164ULL, 0x17bbb8a3aafecULL, 0x0fac3cd5263b7ULL,
           0x02f578ec9a5a7ULL}},
         {{0x5ab0f2f605518ULL, 0x6d19ef1c59997ULL, 0x0f161e80323d6ULL, 0x58aeb44f7bebaULL,
           0x4280ae77a8228ULL}}},
        {{{0x3c9a0f9929effULL, 0x5eda4285ec2a5ULL, 0x6bfe5ef70fa05ULL, 0x606836fb1d93cULL,
           0x01b8446a186ebULL}},
         {{0x6e23f06ba91feULL, 0x08d6acfba0795ULL, 0x551b87dfebf91ULL, 0x44215e2d289acULL,
           0x51b8bb2592ef3ULL}},
         {{0x78e10e172d287ULL, 0x53538457ea856ULL, 0x17abd0c45d4e8ULL, 0x5c04beffb2460ULL,
           0x5a492a4e4a141ULL}}},
        {{{0x10ff606f09880ULL, 0x53ba947023c98ULL, 0x161d13d700346ULL, 0x1f722f3f55353ULL,
           0x53cadf8d52e96ULL}},
         {{0x63eb31cc113c0ULL, 0x702d846108ba4ULL, 0x2415743337afaULL, 0x5d70375fafac0ULL,
           0x75c6ac1496383ULL}},
         {{0x3343f186e4a37ULL, 0x49f196c2cb04bULL, 0x6612f69d9eb60ULL, 0x5a684d89714bdULL,
           0x036d4dff214ccULL}}},
        {{{0x0915fc0dcf155ULL, 0x08b01b62ddfadULL, 0x35307f1f7bbe0ULL, 0x7c15cbfa517e9ULL,
           0x34d6119a76d6dULL}},
         {{0x7231dad8c37b8ULL, 0x1c725b31e0773ULL, 0x7bfc65a44454aULL, 0x593ed443f11d2ULL,
           0x2031b09eefab1ULL}},
         {{0x111d6ae5e0fdeULL, 0x33540c4bc46ddULL, 0x547598e5f5194ULL, 0x3126ac9b210a3ULL,
           0x7d4c7f0c6a6f7ULL}}},
        {{{0x3ead6374dfd02ULL, 0x7d30150c87fa0ULL, 0x68d7571ac391fULL, 0x61b9f3ba66417ULL,
           0x2bce4610c35a9ULL}},
         {{0x2cf46cd9e38d0ULL, 0x78e78f38f2c86ULL, 0x189a3e6cfc436ULL, 0x5827fd914c15aULL,
           0x3101c3210f55bULL}},
         {{0x43cb43533e1d5ULL, 0x6ef4e7e25b98eULL, 0x0a5f91cdb88d7ULL, 0x3cf6afbe290d7ULL,
           0x510eef823e1b9ULL}}},
        {{{0x1946239470d1cULL, 0x26662e484bec6ULL, 0x138a99d34235aULL, 0x61592b8219b98ULL,
           0x1aa65abbf76baULL}},
         {{0x55b694658195fULL, 0x0e6e3437fc6aeULL, 0x5c3f6f97f3bb9ULL, 0x0b257be910c09ULL,
           0x44e320e72af11ULL}},
         {{0x2cb09f2ec7cc5ULL, 0x2e6e9f1287b54ULL, 0x75c54789681e4ULL, 0x210776c27e988ULL,
           0x11ad37999fb73ULL}}},
    },
    {
        {{{0x0aaf9b4b75601ULL, 0x26b91b5ae44f3ULL, 0x6de808d7ab1c8ULL, 0x6a769675530b0ULL,
           0x1bbfb284e98f7ULL}},
         {{0x5058a382b33f3ULL, 0x175a91816913eULL, 0x4f6cdb96b8ae8ULL, 0x17347c9da81d2ULL,
           0x5aa3ed9d95a23ULL}},
         {{0x777e9c7d96561ULL, 0x28e58f006ccacULL, 0x541bbbb2cac49ULL, 0x3e63282994cecULL,
           0x4a07e14e5e895ULL}}},
        {{{0x358cdc477a49bULL, 0x3cc88fe02e481ULL, 0x721aab7f4e36bULL, 0x0408cc9469953ULL,
           0x50af7aed84afaULL}},
         {{0x412cb980df999ULL, 0x5e78dd8ee29dcULL, 0x171dff68c575dULL, 0x2015dd2f6ef49ULL,
           0x3f0bac391d313ULL}},
         {{0x7de0115f65be5ULL, 0x4242c21364dc9ULL, 0x6b75b64a66098ULL, 0x0033c0102c085ULL,
           0x1921a316baebdULL}}},
        {{{0x2ad9ad9f3c18bULL, 0x5ec1638339aebULL, 0x5703b6559a83bULL, 0x3fa9f4d05d612ULL,
           0x7b049deca062cULL}},
         {{0x22f7edfb870fcULL, 0x569eed677b128ULL, 0x30937dcb0a5afULL, 0x758039c78ea1bULL,
           0x6458df41e273aULL}},
         {{0x3e37a35444483ULL, 0x661fdb7d27b99ULL, 0x317761dd621e4ULL, 0x7323c30026189ULL,
           0x6093dccbc2950ULL}}},
        {{{0x6eebe6084034bULL, 0x6cf01f70a8d7bULL, 0x0b41a54c6670aULL, 0x6c84b99bb55dbULL,
           0x6e3180c98b647ULL}},
         {{0x39a8585e0706dULL, 0x3167ce72663feULL, 0x63d14ecdb4297ULL, 0x4be21dcf970b8ULL,
           0x57d1ea084827aULL}},
         {{0x2b6e7a128b071ULL, 0x5b27511755dcfULL, 0x08584c2930565ULL, 0x68c7bda6f4159ULL,
           0x363e999ddd97bULL}}},
        {{{0x048dce24baec6ULL, 0x2b75795ec05e3ULL, 0x3bfa4c5da6dc9ULL, 0x1aac8659e371eULL,
           0x231f979bc6f9bULL}},
         {{0x043c135ee1fc4ULL, 0x2a11c9919f2d5ULL, 0x6334cc25dbacdULL, 0x295da17b400daULL,
           0x48ee9b78693a0ULL}},
         {{0x1de4bcc2af3c6ULL, 0x61fc411a3eb86ULL, 0x53ed19ac12ec0ULL, 0x209dbc6b804e0ULL,
           0x079bfa9b08792ULL}}},
        {{{0x1ed80a2d54245ULL, 0x70efec72a5e79ULL, 0x42151d42a822dULL, 0x1b5ebb6d631e8ULL,
           0x1ef4fb1594706ULL}},
         {{0x03a51da300df4ULL, 0x467b52b561c72ULL, 0x4d5920210e590ULL, 0x0ca769e789685ULL,
           0x038c77f684817ULL}},
         {{0x65ee65b167becULL, 0x052da19b850a9ULL, 0x0408665656429ULL, 0x7ab39596f9a4cULL,
           0x575ee92a4a0bfULL}}},
        {{{0x6bc450aa4d801ULL, 0x4f4a6773b0ba8ULL, 0x6241b0b0ebc48ULL, 0x40d9c4f1d9315ULL,
           0x200a1e7e382f5ULL}},
         {{0x080908a182fcfULL, 0x0532913b7ba98ULL, 0x3dccf78c385c3ULL, 0x68002dd5eaba9ULL,
           0x43d4e7112cd3fULL}},
         {{0x5b967eaf93ac5ULL, 0x360acca580a31ULL, 0x1c65fd5c6f262ULL, 0x71c7f15c2ecabULL,
           0x050eca52651e4ULL}}},
        {{{0x4397660e668eaULL, 0x7c2a75692f2f5ULL, 0x3b29e7e6c66efULL, 0x72ba658bcda9aULL,
           0x6151c09fa131aULL}},
         {{0x31ade453f0c9cULL, 0x3dfee07737868ULL, 0x611ecf7a7d411ULL, 0x2637e6cbd64f6ULL,
           0x4b0ee6c21c58fULL}},
         {{0x55c0dfdf05d96ULL, 0x405569dcf475eULL, 0x05c5c277498bbULL, 0x18588d95dc389ULL,
           0x1fef24fa800f0ULL}}},
        {{{0x189bd2b03ff59ULL, 0x108744de0c28bULL, 0x23ab1ae03211bULL, 0x2ee29237a2346ULL,
           0x37de25a68e392ULL}},
         {{0x1415fee42707eULL, 0x7138bd2175823ULL, 0x1e34dd2d2ddeeULL, 0x256ed0552fe24ULL,
           0x7f3b3c8ab8e55ULL}},
         {{0x699a3e971ea7eULL, 0x64e3704c25c92ULL, 0x4ea9d924dd8fdULL, 0x6ec6dae99047dULL,
           0x4101ae8202430ULL}}},
        {{{0x63019541b5adcULL, 0x73fd5a0db3c7aULL, 0x3881c50dab206ULL, 0x6387047bce685ULL,
           0x49466a16e7a9cULL}},
         {{0x50da3231955baULL, 0x37403ccc4e5f2ULL, 0x20927608c940eULL, 0x343affe4c1c3eULL,
           0x14e6262c635a8ULL}},
         {{0x05db4d99b7873ULL, 0x68cdd3cc22d21ULL, 0x3ca6879873335ULL, 0x44ce204170114ULL,
           0x06c33ec93bf0aULL}}},
        {{{0x712c9ff3f6699ULL, 0x3094f49328070ULL, 0x488066e9c6739ULL, 0x520720711bce8ULL,
           0x620192966d6bdULL}},
         {{0x1de76af0916fcULL, 0x5a29704b4d48cULL, 0x5b39e577e3247ULL, 0x7460273fa0b0fULL,
           0x76baa89b608d0ULL}},
         {{0x327ded56846f4ULL, 0x69b71d45df3ccULL, 0x289bd45b46004ULL, 0x034966789c645ULL,
           0x1422088ce676cULL}}},
        {{{0x5e4243e3f8d56ULL, 0x54f1cf7bf8623ULL, 0x6d39978cb8da5ULL, 0x2d56693ecf456ULL,
           0x0cb40e456c36eULL}},
         {{0x5806036caf803ULL, 0x3d093a9e24cfeULL, 0x570c5cb8b5403ULL, 0x346e09c317881ULL,
           0x68d1529a53e07ULL}},
         {{0x495f1ea24ee60ULL, 0x5afba2cb859a1ULL, 0x2c9c3b671084fULL, 0x180e6f656201bULL,
           0x1a1a04e7879caULL}}},
        {{{0x7de9f69906e79ULL, 0x718513fd2a6e4ULL, 0x47010ae1f6a0aULL, 0x1a7032e99b63dULL,
           0x49832ee871024ULL}},
         {{0x42b34be5fb035ULL, 0x29dcdbbea8af7ULL, 0x6b5a1d2118de2ULL, 0x044065a93e554ULL,
           0x2af6269ddac48ULL}},
         {{0x3212b5381c115ULL, 0x245c64e57ed92ULL, 0x0b625a0ba3e0eULL, 0x10e4d27e38bd9ULL,
           0x5d3f41dd6061dULL}}},
        {{{0x2570673e49b05ULL, 0x535670a03d604ULL, 0x50d5119c8078aULL, 0x790d46be16b57ULL,
           0x5207af90c5d67ULL}},
         {{0x64c2b79519940ULL, 0x1273a9f570627ULL, 0x7d856ae8a7197ULL, 0x6a8424dd90be5ULL,
           0x6912f842709b1ULL}},
         {{0x571f0d7089be2ULL, 0x6f53e3504751dULL, 0x0659b4251c3f9ULL, 0x612303efa245fULL,
           0x4a3e7a3a6473bULL}}},
        {{{0x73ed992378f5cULL, 0x2cfb9cd33d760ULL, 0x4d933ef3915d4ULL, 0x3a9f6f1270840ULL,
           0x3fdc0d88a7009ULL}},
         {{0x5b731f7712e75ULL, 0x7ecb15110fd44ULL, 0x2d03bd5c3307cULL, 0x168ed55c1cde2ULL,
           0x6edef7213d47fULL}},
         {{0x2b7ce124b75aeULL, 0x19abf40086be2ULL, 0x00e7293ca8685ULL, 0x2ba0c993c2d56ULL,
           0x2ba8aff614f68ULL}}},
    },
    {
        {{{0x0639c12ddb0a4ULL, 0x6180490cd7ab3ULL, 0x3f3918297467cULL, 0x74568be1781acULL,
           0x07a195152e095ULL}},
         {{0x7a9c59c2ec4deULL, 0x7e9f09e79652dULL, 0x6a3e422f22d86ULL, 0x2ae8e3b836c8bULL,
           0x63b795fc7ad32ULL}},
         {{0x68f02389e5fc8ULL, 0x059f1bc877506ULL, 0x504990e410cecULL, 0x09bd7d0feaee2ULL,
           0x3e8fe83d032f0ULL}}},
        {{{0x04c8de8efd13cULL, 0x1c67c06e6210eULL, 0x183378f7f146aULL, 0x64352ceaed289ULL,
           0x22d60899a6258ULL}},
         {{0x315b90570a294ULL, 0x60ce108a925f1ULL, 0x6eff61253c909ULL, 0x003ef0e2d70b0ULL,
           0x75ba3b797fac4ULL}},
         {{0x1dbc070cdd196ULL, 0x16d8fb1534c47ULL, 0x500498183fa2aULL, 0x72f59c423de75ULL,
           0x0904d07b87779ULL}}},
        {{{0x22d6648f940b9ULL, 0x197a5a1873e86ULL, 0x207e4c41a54bcULL, 0x5360b3b4bd6d0ULL,
           0x6240aacebaf72ULL}},
         {{0x61fd4ddba919cULL, 0x7d8e991b55699ULL, 0x61b31473cc76cULL, 0x7039631e631d6ULL,
           0x43e2143fbc1ddULL}},
         {{0x4749c5ba295a0ULL, 0x37946fa4b5f06ULL, 0x724c5ab5a51f1ULL, 0x65633789dd3f3ULL,
           0x56bdaf238db40ULL}}},
        {{{0x0d36cc19d3bb2ULL, 0x6ec4470d72262ULL, 0x6853d7018a9aeULL, 0x3aa3e4dc2c8ebULL,
           0x03aa31507e1e5ULL}},
         {{0x2b9e3f53533ebULL, 0x2add727a806c5ULL, 0x56955c8ce15a3ULL, 0x18c4f070a290eULL,
           0x1d24a86d83741ULL}},
         {{0x47648ffd4ce1fULL, 0x60a9591839e9dULL, 0x424d5f38117abULL, 0x42cc46912c10eULL,
           0x43b261dc9aeb4ULL}}},
        {{{0x13d8b6c951364ULL, 0x4c0017e8f632aULL, 0x53e559e53f9c4ULL, 0x4b20146886eeaULL,
           0x02b4d5e242940ULL}},
         {{0x31e1988bb79bbULL, 0x7b82f46b3bcabULL, 0x0f7a8ce827b41ULL, 0x5e15816177130ULL,
           0x326055cf5b276ULL}},
         {{0x155cb28d18df2ULL, 0x0c30d9ca11694ULL, 0x2090e27ab3119ULL, 0x208624e7a49b6ULL,
           0x27a6c809ae5d3ULL}}},
        {{{0x4270ac43d6954ULL, 0x2ed4cd95659a5ULL, 0x75c0db37528f9ULL, 0x2ccbcfd2c9234ULL,
           0x221503603d8c2ULL}},
         {{0x6ebcd1f0db188ULL, 0x74ceb4b7d1174ULL, 0x7d56168df4f5cULL, 0x0bf79176fd18aULL,
           0x2cb67174ff60aULL}},
         {{0x6cdf9390be1d0ULL, 0x08e519c7e2b3dULL, 0x253c3d2a50881ULL, 0x21b41448e333dULL,
           0x7b1df4b73890fULL}}},
        {{{0x6221807f8f58cULL, 0x3fa92813a8be5ULL, 0x6da98c38d5572ULL, 0x01ed95554468fULL,
           0x68698245d352eULL}},
         {{0x2f2e0b3b2a224ULL, 0x0c56aa22c1c92ULL, 0x5fdec39f1b278ULL, 0x4c90af5c7f106ULL,
           0x61fcef2658fc5ULL}},
         {{0x15d852a18187aULL, 0x270dbb59afb76ULL, 0x7db120bcf92abULL, 0x0e7a25d714087ULL,
           0x46cf4c473daf0ULL}}},
        {{{0x46ea7f1498140ULL, 0x70725690a8427ULL, 0x0a73ae9f079fbULL, 0x2dd924461c62bULL,
           0x1065aae50d8ccULL}},
         {{0x525ed9ec4e5f9ULL, 0x022d20660684cULL, 0x7972b70397b68ULL, 0x7a03958d3f965ULL,
           0x29387bcd14eb5ULL}},
         {{0x44525df200d57ULL, 0x2d7f94ce94385ULL, 0x60d00c170ecb7ULL, 0x38b0503f3d8f0ULL,
           0x69a198e64f1ceULL}}},
        {{{0x4725b8c0b77edULL, 0x73d2c49fc26d5ULL, 0x4292f1df82a8fULL, 0x557abced8b0a3ULL,
           0x6e370171be4dcULL}},
         {{0x55531a8008200ULL, 0x5800ea6329118ULL, 0x46883bec58bb7ULL, 0x2c07daac103c6ULL,
           0x5af14d2f26e26ULL}},
         {{0x7ee959af78abdULL, 0x1d3962f1dbb19ULL, 0x37e5eab72f919ULL, 0x562e9fe7389e7ULL,
           0x60323d90642d0ULL}}},
        {{{0x555d3e59e035eULL, 0x2ca50c4ba3f56ULL, 0x2e1e492182a97ULL, 0x28a8cd0db95f0ULL,
           0x07c99f0fe56d3ULL}},
         {{0x144c5947f2254ULL, 0x6b3e942acf23fULL, 0x1a80a36ae3389ULL, 0x3f9afbbbff66bULL,
           0x2b892c891fd49ULL}},
         {{0x547405eacad6eULL, 0x41eaafbd3dbc8ULL, 0x0b3ab8eec5933ULL, 0x2c1cba82bc926ULL,
           0x0e5406da42137ULL}}},
        {{{0x5c0b6d93deed1ULL, 0x0a66bd96a1a81ULL, 0x5aad2e25300b3ULL, 0x46d8bed68f80bULL,
           0x36ee03441063bULL}},
         {{0x69fe3c77a43f0ULL, 0x059e6df4c96a1ULL, 0x06dacdc23c3f7ULL, 0x573b42d291f72ULL,
           0x64669a5f42c28ULL}},
         {{0x7480894895815ULL, 0x5166190204d93ULL, 0x0035652cde9c6ULL, 0x2bb70874602cdULL,
           0x64197797c994aULL}}},
        {{{0x735dd318ad089ULL, 0x1ec698c875f4fULL, 0x11cd215ceffd0ULL, 0x3318e6e0863d1ULL,
           0x19705014a4990ULL}},
         {{0x339c7426f6b96ULL, 0x0a117d4d03ef3ULL, 0x47abd55c6c8faULL, 0x5045963fb3b6aULL,
           0x4ba27608710b2ULL}},
         {{0x1d3068afd2af5ULL, 0x2f8d93f0dab9eULL, 0x04ab1d82ac752ULL, 0x5a7352ff2c43bULL,
           0x29448a53ec33aULL}}},
        {{{0x3ce694d144a49ULL, 0x6c942f8dd3827ULL, 0x6e16c5d6fa4dfULL, 0x484ea2f2917b4ULL,
           0x05ed922e78d3bULL}},
         {{0x7b7d1da0bd10aULL, 0x3027b30996ce6ULL, 0x1e595937de946ULL, 0x697cb65fa214bULL,
           0x30d54fc53a943ULL}},
         {{0x144f39241b7b6ULL, 0x3a59b7a11b574ULL, 0x6aa2cbcfb3002ULL, 0x631c0464561b6ULL,
           0x6aa6c86942cecULL}}},
        {{{0x10c475ba92a5cULL, 0x79f21ef1e84abULL, 0x3cc1768b1c915ULL, 0x01e27695745a2ULL,
           0x2fa92084208d9ULL}},
         {{0x7648a2a8557f6ULL, 0x4e625e7ae8486ULL, 0x5caa1a51ade93ULL, 0x75847decbff44ULL,
           0x465836b6ed036ULL}},
         {{0x463176e7d043aULL, 0x003786d37f5a9ULL, 0x768b47fa1bae9ULL, 0x1d56370a1f86bULL,
           0x0958b9aeb147bULL}}},
        {{{0x133b3e858171fULL, 0x397d9ccc196d3ULL, 0x369e95f2f24bfULL, 0x57846b1d172caULL,
           0x013fbd47827fcULL}},
         {{0x3b2429ef5e79cULL, 0x7db2f6bef249fULL, 0x257f628468d7aULL, 0x02a6abc603a0eULL,
           0x0259815ef0bb5ULL}},
         {{0x6377cc96aac5bULL, 0x58c506bae112cULL, 0x62d56afcd4affULL, 0x169db348256f6ULL,
           0x53640740e32faULL}}},
    },
    {
        {{{0x7d1ef5fddc09cULL, 0x7beeaebb9dad9ULL, 0x058d30ba0acfbULL, 0x5cd92eab5ae90ULL,
           0x3041c6bb04ed2ULL}},
         {{0x42b256768d593ULL, 0x2e88459427b4fULL, 0x02b3876630701ULL, 0x34878d405eae5ULL,
           0x29cdd1adc088aULL}},
         {{0x2f2f9d956e148ULL, 0x6b3e6ad65c1feULL, 0x5b00972b79e5dULL, 0x53d8d234c5dafULL,
           0x104bbd6814049ULL}}},
        {{{0x59a5fd67ff163ULL, 0x3a998ead0352bULL, 0x083c95fa4af9aULL, 0x6fadbfc01266fULL,
           0x204f2a20fb072ULL}},
         {{0x0fd3168f1ed67ULL, 0x1bb0de7784a3eULL, 0x34bcb78b20477ULL, 0x0a4a26e2e2182ULL,
           0x5be8cc57092a7ULL}},
         {{0x43b3d30ebb079ULL, 0x357aca5c61902ULL, 0x5b570c5d62455ULL, 0x30fb29e1e18c7ULL,
           0x2570fb17c2791ULL}}},
        {{{0x6a9550bb8245aULL, 0x511f20a1a2325ULL, 0x29324d7239beeULL, 0x3343cc37516c4ULL,
           0x241c5f91de018ULL}},
         {{0x2367f2cb61575ULL, 0x6c39ac04d87dfULL, 0x6d4958bd7e5bdULL, 0x566f4638a1532ULL,
           0x3dcb65ea53030ULL}},
         {{0x0172940de6caaULL, 0x6045b2e67451bULL, 0x56c07463efcb3ULL, 0x0728b6bfe6e91ULL,
           0x08420edd5fcdfULL}}},
        {{{0x0c34e04f410ceULL, 0x344edc0d0a06bULL, 0x6e45486d84d6dULL, 0x44e2ecb3863f5ULL,
           0x04d654f321db8ULL}},
         {{0x720ab8362fa4aULL, 0x29c4347cdd9bfULL, 0x0e798ad5f8463ULL, 0x4fef18bcb0bfeULL,
           0x0d9a53efbc176ULL}},
         {{0x5c116ddbdb5d5ULL, 0x6d1b4bba5abcfULL, 0x4d28a48a5537aULL, 0x56b8e5b040b99ULL,
           0x4a7a4f2618991ULL}}},
        {{{0x3b291af372a4bULL, 0x60e3028fe4498ULL, 0x2267bca4f6a09ULL, 0x719eec242b243ULL,
           0x4a96314223e0eULL}},
         {{0x718025fb15f95ULL, 0x68d6b8371fe94ULL, 0x3804448f7d97cULL, 0x42466fe784280ULL,
           0x11b50c4cddd31ULL}},
         {{0x0274408a4ffd6ULL, 0x7d382aedb34ddULL, 0x40acfc9ce385dULL, 0x628bb99a45b1eULL,
           0x4f4bce4dce6bcULL}}},
        {{{0x2616ec49d0b6fULL, 0x1f95d8462e61cULL, 0x1ad3e9b9159c6ULL, 0x79ba475a04df9ULL,
           0x3042cee561595ULL}},
         {{0x7ce5ae2242584ULL, 0x2d25eb153d4e3ULL, 0x3a8f3d09ba9c9ULL, 0x0f3690d04eb8eULL,
           0x73fcdd14b71c0ULL}},
         {{0x67079449bac41ULL, 0x5b79c4621484fULL, 0x61069f2156b8dULL, 0x0eb26573b10afULL,
           0x389e740c9a9ceULL}}},
        {{{0x578f6570eac28ULL, 0x644f2339c3937ULL, 0x66e47b7956c2cULL, 0x34832fe1f55d0ULL,
           0x25c425e5d6263ULL}},
         {{0x4b3ae34dcb9ceULL, 0x47c691a15ac9fULL, 0x318e06e5d400cULL, 0x3c422d9f83eb1ULL,
           0x61545379465a6ULL}},
         {{0x606a6f1d7de6eULL, 0x4f1c0c46107e7ULL, 0x229b1dcfbe5d8ULL, 0x3acc60a7b1327ULL,
           0x6539a08915484ULL}}},
        {{{0x4dbd414bb4a19ULL, 0x7930849f1dbb8ULL, 0x329c5a466caf0ULL, 0x6c824544feb9bULL,
           0x0f65320ef019bULL}},
         {{0x21f74c3d2f773ULL, 0x024b88d08bd3aULL, 0x6e678cf054151ULL, 0x43631272e747cULL,
           0x11c5e4aac5cd1ULL}},
         {{0x6d1b1cafde0c6ULL, 0x462c76a303a90ULL, 0x3ca4e693cff9bULL, 0x3952cd45786fdULL,
           0x4cabc7bdec330ULL}}},
        {{{0x3e5b0bd9a2774ULL, 0x58ead42e344bbULL, 0x472aa8cef1786ULL, 0x45539131e0406ULL,
           0x3d540cf737842ULL}},
         {{0x6ae5772632467ULL, 0x63b6b6355194aULL, 0x3c129a8e573d8ULL, 0x51e5adcbc6903ULL,
           0x60ec0f45f326bULL}},
         {{0x36034432cb2d5ULL, 0x467cf2b73ce06ULL, 0x4273add63aaa9ULL, 0x50ed81e51e3e3ULL,
           0x04f112a59ff9eULL}}},
        {{{0x188812b4e52a6ULL, 0x5394ecee49bc4ULL, 0x293dfbb665224ULL, 0x39fad2a6acf3eULL,
           0x457b66d2ba6d5ULL}},
         {{0x0e5c09877656eULL, 0x39ece0a77afa9ULL, 0x5b95ce5e4fa6eULL, 0x74f768efd626dULL,
           0x44c457ead57c5ULL}},
         {{0x0b66ef6fb1f85ULL, 0x32f2768f127dfULL, 0x413f4180bd68dULL, 0x2647f8e5a5a17ULL,
           0x1f338f41ec15cULL}}},
        {{{0x4fe9f7c8a0fddULL, 0x29fdddf466315ULL, 0x16b5f22736f43ULL, 0x35a5d29a5ce8bULL,
           0x6f55a52c5bec3ULL}},
         {{0x49cbc5e34d177ULL, 0x1310409a48922ULL, 0x09cb27327f0cbULL, 0x369c7cec8574fULL,
           0x0ee46185ce4c5ULL}},
         {{0x055cf7f9dfaa7ULL, 0x116a3f8b7572cULL, 0x63fd5091f44f7ULL, 0x7365fe53f05cbULL,
           0x483bd5b8be7bfULL}}},
        {{{0x63a73ae2a66b9ULL, 0x3f79a02d05c67ULL, 0x63cfecec1a09bULL, 0x439fc61bd3fa5ULL,
           0x24d23ef9b4addULL}},
         {{0x28b0ba80e9de2ULL, 0x792a23120ddb4ULL, 0x5ef4cf1804017ULL, 0x291d31e38cfa0ULL,
           0x632276d896c32ULL}},
         {{0x71faf5f960d08ULL, 0x55b0e9c40a438ULL, 0x5150dbc2558e1ULL, 0x077c19fa02f5eULL,
           0x25a2ba720b19dULL}}},
        {{{0x1a84c778edc41ULL, 0x309bf385b2baaULL, 0x6499b3ef397c0ULL, 0x437eb48e878d3ULL,
           0x43c5aa20b3442ULL}},
         {{0x1c2cdbd38e68fULL, 0x1ca2a5b76f532ULL, 0x204fcc0ef31ccULL, 0x097909216fbabULL,
           0x4283f2d87da45ULL}},
         {{0x2a844f478fbfcULL, 0x73d0788740f43ULL, 0x02d324024a1a1ULL, 0x71de70a13be4cULL,
           0x7ecaf2c6cb50aULL}}},
        {{{0x50fa50937798dULL, 0x13e5ea869300dULL, 0x5d6c769779201ULL, 0x2e8e56b510b1eULL,
           0x3e392e20c7dd9ULL}},
         {{0x0de4450370df2ULL, 0x0c7ed728908b7ULL, 0x07163c1595631ULL, 0x5a3bee0b81d27ULL,
           0x279ae58a330bdULL}},
         {{0x72e17657140ecULL, 0x2fbf02a68c17eULL, 0x763d2f91e2f62ULL, 0x48ee0bc24bcf0ULL,
           0x11cc4af655b19ULL}}},
        {{{0x796d035557bc3ULL, 0x28888aa4ce022ULL, 0x6eeba2531f951ULL, 0x56506461835d0ULL,
           0x67bacb1d66663ULL}},
         {{0x2ce401df9f2deULL, 0x5cf1b6c70daaaULL, 0x3228ed5eff2deULL, 0x7f4eb38437d50ULL,
           0x62be7e83b3d1bULL}},
         {{0x7d41a15b03851ULL, 0x7919a95dffb84ULL, 0x0c5861154342dULL, 0x08b9b119650adULL,
           0x6b2519b3d034cULL}}},
    },
    {
        {{{0x304bfacad8ea2ULL, 0x502917d108b07ULL, 0x043176ca6dd0fULL, 0x5d5158f2c1d84ULL,
           0x2b5449e58eb3bULL}},
         {{0x27562eb3dbe47ULL, 0x291d7b4170be7ULL, 0x5d1ca67dfa8e1ULL, 0x2a88061f298a2ULL,
           0x1304e9e71627dULL}},
         {{0x014d26adc9cfeULL, 0x7f1691ba16f13ULL, 0x5e71828f06eacULL, 0x349ed07f0fffcULL,
           0x4468de2d7c2ddULL}}},
        {{{0x2d8c6f86307ceULL, 0x6286ba1850973ULL, 0x5e9dcb08444d4ULL, 0x1a96a543362b2ULL,
           0x5da6427e63247ULL}},
         {{0x3355e9419469eULL, 0x1847bb8ea8a37ULL, 0x1fe6588cf9b71ULL, 0x6b1c9d2db6b22ULL,
           0x6cce7c6ffb44bULL}},
         {{0x4c688deac22caULL, 0x6f775c3ff0352ULL, 0x565603ee419bbULL, 0x6544456c61c46ULL,
           0x58f29abfe79f2ULL}}},
        {{{0x264bf710ecdf6ULL, 0x708c58527896bULL, 0x42ceae6c53394ULL, 0x4381b21e82b6aULL,
           0x6af93724185b4ULL}},
         {{0x6cfab8de73e68ULL, 0x3e6efced4bd21ULL, 0x0056609500dbeULL, 0x71b7824ad85dfULL,
           0x577629c4a7f41ULL}},
         {{0x0024509c6a888ULL, 0x2696ab12e6644ULL, 0x0cca27f4b80d8ULL, 0x0c7c1f11b119eULL,
           0x701f25bb0caecULL}}},
        {{{0x0f6d97cbec113ULL, 0x4ce97fb7c93a3ULL, 0x139835a11281bULL, 0x728907ada9156ULL,
           0x720a5bc050955ULL}},
         {{0x0b0f8e4616cedULL, 0x1d3c4b50fb875ULL, 0x2f29673dc0198ULL, 0x5f4b0f1830ffaULL,
           0x2e0c92bfbdc40ULL}},
         {{0x709439b805a35ULL, 0x6ec48557f8187ULL, 0x08a4d1ba13a2cULL, 0x076348a0bf9aeULL,
           0x0e9b9cbb144efULL}}},
        {{{0x69bd55db1beeeULL, 0x6e14e47f731bdULL, 0x1a35e47270eacULL, 0x66f225478df8eULL,
           0x366d44191cfd3ULL}},
         {{0x2d48ffb5720adULL, 0x57b7f21a1df77ULL, 0x5550effba0645ULL, 0x5ec6a4098a931ULL,
           0x221104eb3f337ULL}},
         {{0x41743f2bc8c14ULL, 0x796b0ad8773c7ULL, 0x29fee5cbb689bULL, 0x122665c178734ULL,
           0x4167a4e6bc593ULL}}},
        {{{0x62665f8ce8feeULL, 0x29d101ac59857ULL, 0x4d93bbba59ffcULL, 0x17b7897373f17ULL,
           0x34b33370cb7edULL}},
         {{0x39d2876f62700ULL, 0x001cecd1d6c87ULL, 0x7f01a11747675ULL, 0x2350da5a18190ULL,
           0x7938bb7e22552ULL}},
         {{0x591ee8681d6ccULL, 0x39db0b4ea79b8ULL, 0x202220f380842ULL, 0x2f276ba42e0acULL,
           0x1176fc6e2dfe6ULL}}},
        {{{0x0e28949770eb8ULL, 0x5559e88147b72ULL, 0x35e1e6e63ef30ULL, 0x35b109aa7ff6fULL,
           0x1f6a3e54f2690ULL}},
         {{0x76cd05b9c619bULL, 0x69654b0901695ULL, 0x7a53710b77f27ULL, 0x79a1ea7d28175ULL,
           0x08fc3a4c677d5ULL}},
         {{0x4c199d30734eaULL, 0x6c622cb9acc14ULL, 0x5660a55030216ULL, 0x068f1199f11fbULL,
           0x4f2fad0116b90ULL}}},
        {{{0x4d91db73bb638ULL, 0x55f82538112c5ULL, 0x6d85a279815deULL, 0x740b7b0cd9cf9ULL,
           0x3451995f2944eULL}},
         {{0x6b24194ae4e54ULL, 0x2230afded8897ULL, 0x23412617d5071ULL, 0x3d5d30f35969bULL,
           0x445484a4972efULL}},
         {{0x2fcd09fea7d7cULL, 0x296126b9ed22aULL, 0x4a171012a05b2ULL, 0x1db92c74d5523ULL,
           0x10b89ca604289ULL}}},
        {{{0x27ef70e37c8cbULL, 0x2372e3f4f28f8ULL, 0x42f4cdb25caa8ULL, 0x039b3ed4963c3ULL,
           0x3bc6a10aa583bULL}},
         {{0x3c5db45dc2c78ULL, 0x0500dc0f475f9ULL, 0x4744178b59aadULL, 0x5001529064ca0ULL,
           0x3fd86de2aebd0ULL}},
         {{0x43d82f773aecbULL, 0x4c3f518d2a046ULL, 0x699683330c311ULL, 0x2162de70b6f90ULL,
           0x5326ccb694083ULL}}},
        {{{0x37cdbf04bff34ULL, 0x7eb1beb5e6b06ULL, 0x43f13773bbbeaULL, 0x6f7d2eb56cd61ULL,
           0x1af07b3608cfdULL}},
         {{0x1e121611d91d4ULL, 0x3bdc5786061d8ULL, 0x07b2ccd355596ULL, 0x10fe536e2b36fULL,
           0x08ff965e71540ULL}},
         {{0x09032b49c7257ULL, 0x66b52800f6ea9ULL, 0x6b5a0249fc605ULL, 0x462cd96117134ULL,
           0x2af93f3c0e564ULL}}},
        {{{0x7f192a0d2da41ULL, 0x68ddb03add844ULL, 0x71ec237d96975ULL, 0x19cd86a727660ULL,
           0x4d4ec054daefeULL}},
         {{0x21df92dcc5416ULL, 0x4fc27d07b53eaULL, 0x0758b12ec6b5cULL, 0x47ead8a3049e9ULL,
           0x336d296b4cdcaULL}},
         {{0x6fc516536cb46ULL, 0x46b1a1f65989aULL, 0x45ef0a45dbdc8ULL, 0x65c72795e27c1ULL,
           0x15e397726486fULL}}},
        {{{0x2dfbe60e27cd7ULL, 0x1e773ff35d53dULL, 0x1fe2f69207175ULL, 0x30bcbe93e7f60ULL,
           0x346f01acd2869ULL}},
         {{0x22120bf310f6eULL, 0x3042a9de9ca65ULL, 0x71dc4339ba054ULL, 0x6cdc06d26d950ULL,
           0x0ac2129186a49ULL}},
         {{0x700075cb01065ULL, 0x6b45020d65b10ULL, 0x788cdb108c1e5ULL, 0x6b4a3b4564c1fULL,
           0x0970c3f002e3fULL}}},
        {{{0x53e4ea7c67900ULL, 0x2635ba772b229ULL, 0x1383eaeb47e06ULL, 0x79562356c8dfeULL,
           0x22751f67f4f51ULL}},
         {{0x2b749181b45c7ULL, 0x306207459d2c9ULL, 0x485013397893cULL, 0x788153ad3db19ULL,
           0x306cf6d5c4b1bULL}},
         {{0x366fa22060ed4ULL, 0x5682d7c4b1586ULL, 0x54937b9980b67ULL, 0x617ec016868e7ULL,
           0x71bd6e5254388ULL}}},
        {{{0x152b1a2458dd6ULL, 0x7ad472402c738ULL, 0x3861eb790dbd9ULL, 0x19cf196f169fbULL,
           0x03254a9c67cb6ULL}},
         {{0x44cec0f08abe3ULL, 0x7a4b9ed71e4deULL, 0x2bd51c47efdfaULL, 0x1927de3b8c681ULL,
           0x5ac07c870d64dULL}},
         {{0x0d2e607e08acdULL, 0x24dc11399ec1aULL, 0x4df5d4010becbULL, 0x0afdf3b8a38a9ULL,
           0x77c433c1d0234ULL}}},
        {{{0x032923fa62600ULL, 0x324b28ff0708fULL, 0x5200f517d969eULL, 0x6ee59a06905bfULL,
           0x63585a3c041f3ULL}},
         {{0x08e93d9457638ULL, 0x075d2d13b014fULL, 0x7b9040f62eecdULL, 0x6dd3420e9a011ULL,
           0x0ff6d3f433920ULL}},
         {{0x34ee871911c90ULL, 0x319a82e7e09e4ULL, 0x41abcfc6b71e8ULL, 0x4c6c2668f8731ULL,
           0x311875e37124bULL}}},
    },
    {
        {{{0x0fcfa36048d13ULL, 0x66e7133bbb383ULL, 0x64b42a8a45676ULL, 0x4ea6e4f9a85cfULL,
           0x26f57eee878a1ULL}},
         {{0x20cc9782a0ddeULL, 0x65d4e3070aab3ULL, 0x7bc8e31547736ULL, 0x09ebfb1432d98ULL,
           0x504aa77679736ULL}},
         {{0x32cd55687efb1ULL, 0x4448f5e2f6195ULL, 0x568919d460345ULL, 0x034c2e0ad1a27ULL,
           0x4041943d9dba3ULL}}},
        {{{0x17743a26caaddULL, 0x48c9156f9c964ULL, 0x7ef278d1e9ad0ULL, 0x00ce58ea7bd01ULL,
           0x12d931429800dULL}},
         {{0x0eeba43ebcc96ULL, 0x384dd5395f878ULL, 0x1df331a35d272ULL, 0x207ecfd4af70eULL,
           0x1420a1d976843ULL}},
         {{0x67799d337594fULL, 0x01647548f6018ULL, 0x57fce5578f145ULL, 0x009220c142a71ULL,
           0x1b4f92314359aULL}}},
        {{{0x73030a49866b1ULL, 0x2442be90b2679ULL, 0x77bd3d8947dcfULL, 0x1fb55c1552028ULL,
           0x5ff191d56f9a2ULL}},
         {{0x4109d89150951ULL, 0x225bd2d2d47cbULL, 0x57cc080e73beaULL, 0x6d71075721fcbULL,
           0x239b572a7f132ULL}},
         {{0x6d433ac2d9068ULL, 0x72bf930a47033ULL, 0x64facf4a20eadULL, 0x365f7a2b9402aULL,
           0x020c526a758f3ULL}}},
        {{{0x1ef59f042cc89ULL, 0x3b1c24976dd26ULL, 0x31d665cb16272ULL, 0x28656e470c557ULL,
           0x452cfe0a5602cULL}},
         {{0x034f89ed8dbbcULL, 0x73b8f948d8ef3ULL, 0x786c1d323caabULL, 0x43bd4a9266e51ULL,
           0x02aacc4615313ULL}},
         {{0x0f7a0647877dfULL, 0x4e1cc0f93f0d4ULL, 0x7ec4726ef1190ULL, 0x3bdd58bf512f8ULL,
           0x4cfb7d7b304b8ULL}}},
        {{{0x699c29789ef12ULL, 0x63beae321bc50ULL, 0x325c340adbb35ULL, 0x562e1a1e42bf6ULL,
           0x5b1d4cbc434d3ULL}},
         {{0x43d6cb89b75feULL, 0x3338d5b900e56ULL, 0x38d327d531a53ULL, 0x1b25c61d51b9fULL,
           0x14b4622b39075ULL}},
         {{0x32615cc0a9f26ULL, 0x57711b99cb6dfULL, 0x5a69c14e93c38ULL, 0x6e88980a4c599ULL,
           0x2f98f71258592ULL}}},
        {{{0x2ae444f54a701ULL, 0x615397afbc5c2ULL, 0x60d7783f3f8fbULL, 0x2aa675fc486baULL,
           0x1d8062e9e7614ULL}},
         {{0x4a74cb50f9e56ULL, 0x531d1c2640192ULL, 0x0c03d9d6c7fd2ULL, 0x57ccd156610c1ULL,
           0x3a6ae249d806aULL}},
         {{0x2da85a9907c5aULL, 0x6b23721ec4cafULL, 0x4d2d3a4683aa2ULL, 0x7f9c6870efdefULL,
           0x298b8ce8aef25ULL}}},
        {{{0x272ea0a2165deULL, 0x68179ef3ed06fULL, 0x4e2b9c0feac1eULL, 0x3ee290b1b63bbULL,
           0x6ba6271803a7dULL}},
         {{0x27953eff70cb2ULL, 0x54f22ae0ec552ULL, 0x29f3da92e2724ULL, 0x242ca0c22bd18ULL,
           0x34b8a8404d5ceULL}},
         {{0x6ecb583693335ULL, 0x3ec76bfdfb84dULL, 0x2c895cf56a04fULL, 0x6355149d54d52ULL,
           0x71d62bdd465e1ULL}}},
        {{{0x5b5dab1f75ef5ULL, 0x1e2d60cbeb9a5ULL, 0x527c2175dfe57ULL, 0x59e8a2b8ff51fULL,
           0x1c333621262b2ULL}},
         {{0x3cc28d378df80ULL, 0x72141f4968ca6ULL, 0x407696bdb6d0dULL, 0x5d271b22ffcfbULL,
           0x74d5f317f3172ULL}},
         {{0x7e55467d9ca81ULL, 0x6a5653186f50dULL, 0x6b188ece62df1ULL, 0x4c66d36844971ULL,
           0x4aebcc4547e9dULL}}},
        {{{0x1ad36ed9a0b41ULL, 0x2000ed95b1892ULL, 0x4dc8db3fa9b58ULL, 0x6240d530e4c2eULL,
           0x3499c85415c2fULL}},
         {{0x6582fd579b33cULL, 0x29cebcc002e3bULL, 0x2f4026f67b52aULL, 0x5d403bb56ebd7ULL,
           0x495da247024b0ULL}},
         {{0x676baf6047579ULL, 0x21cee17a53b07ULL, 0x5e01474f4be02ULL, 0x0dcae395f3469ULL,
           0x36ca2598aee54ULL}}},
        {{{0x10def76712accULL, 0x17532c4bf0e25ULL, 0x76b2c81c42ca1ULL, 0x048ecbe961dbfULL,
           0x1d852dd67efdcULL}},
         {{0x26ecb4a34518fULL, 0x57dba8273b1dfULL, 0x52ffc010cc002ULL, 0x70875e53c90cdULL,
           0x13dd2127f378eULL}},
         {{0x2c5fb9c23cf32ULL, 0x2440b038a80e7ULL, 0x33377ce732422ULL, 0x4d03032ac240bULL,
           0x72c35c64555f3ULL}}},
        {{{0x7801fe0d6943fULL, 0x6940c0bcab510ULL, 0x7143d41c9c37fULL, 0x771c810c6460fULL,
           0x45401afaac8f1ULL}},
         {{0x1f07bb578a59bULL, 0x42df06f4aededULL, 0x1d803aa037020ULL, 0x3b5892a473323ULL,
           0x445065cfe0ca4ULL}},
         {{0x66ecdd8a5156fULL, 0x36219a3067bebULL, 0x26b95d67a55ebULL, 0x4731a37323b50ULL,
           0x6f68c1e9415b7ULL}}},
        {{{0x54ff3796e5750ULL, 0x5671f9ffedb22ULL, 0x5adbf57f86ac9ULL, 0x5e0abfab6436cULL,
           0x18e0c7c8d514eULL}},
         {{0x17a4ad0d98bf3ULL, 0x134b93d3046c5ULL, 0x0b804d47aa353ULL, 0x2b263828f9310ULL,
           0x795f074443608ULL}},
         {{0x2a4c6eccfb757ULL, 0x57c9a8f6c8c4aULL, 0x28b0b237800f7ULL, 0x788ba98a00969ULL,
           0x0417c6caac165ULL}}},
        {{{0x0de2b8532d8c7ULL, 0x71b404285999dULL, 0x47a41506247b7ULL, 0x719eaa7daa2adULL,
           0x77c5a3eeeb2b2ULL}},
         {{0x036c6b31d6645ULL, 0x26bcff59f6589ULL, 0x24802efb76e6bULL, 0x1ce5639692856ULL,
           0x2e0e0496aeca0ULL}},
         {{0x3c5777c502507ULL, 0x402f32ca4b5e2ULL, 0x1a1944e245e79ULL, 0x42f5f378b522aULL,
           0x4598e8cb60facULL}}},
        {{{0x077fa3bfd0e91ULL, 0x21bf7da97dd19ULL, 0x34b888facca14ULL, 0x7bf9e78ee29bdULL,
           0x6686301aa1118ULL}},
         {{0x3337e5c463d31ULL, 0x6808b21b725b5ULL, 0x38fbb6471c6e4ULL, 0x05b9ced303d25ULL,
           0x7e2bff5f8f998ULL}},
         {{0x65e0f7509a6e3ULL, 0x756593e57db6cULL, 0x02f32de8095f2ULL, 0x2d671f59efb86ULL,
           0x3867319753bbfULL}}},
        {{{0x6d89d5e7d08a5ULL, 0x635047cb1be83ULL, 0x5a4eb7609334fULL, 0x3d4117051838cULL,
           0x428ff2e634604ULL}},
         {{0x196518ca41d95ULL, 0x2d3512b8ccfcdULL, 0x24c27669714bdULL, 0x024e1f87cf168ULL,
           0x307dcec4fc9fcULL}},
         {{0x38f02acbf0857ULL, 0x63097769bd885ULL, 0x4e6a0d2ab31d2ULL, 0x2ba2d79773ed5ULL,
           0x7469dce8a0c29ULL}}},
    },
    {
        {{{0x6bffb305b2f51ULL, 0x5b112b2d712ddULL, 0x35774974fe4e2ULL, 0x04af87a96e3a3ULL,
           0x57968290bb3a0ULL}},
         {{0x7974e8c58aedcULL, 0x7757e083488c6ULL, 0x601c62ae7bc8bULL, 0x45370c2ecab74ULL,
           0x2f1b78fab143aULL}},
         {{0x2b8430a20e101ULL, 0x1a49e1d88fee3ULL, 0x38bbb47ce4d96ULL, 0x1f0e7ba84d437ULL,
           0x7dc43e35dc2aaULL}}},
        {{{0x02a5c273e9718ULL, 0x32bc9dfb28b4fULL, 0x48df4f8d5db1aULL, 0x54c87976c028fULL,
           0x044fb81d82d50ULL}},
         {{0x66665887dd9c3ULL, 0x629760a6ab0b2ULL, 0x481e6c7243e6cULL, 0x097e37046fc77ULL,
           0x7ef72016758ccULL}},
         {{0x718c5a907e3d9ULL, 0x3b9c98c6b383bULL, 0x006ed255eccdcULL, 0x6976538229a59ULL,
           0x7f79823f9c30dULL}}},
        {{{0x41ff068f587baULL, 0x1c00a191bcd53ULL, 0x7b56f9c209e25ULL, 0x3781e5fccaabeULL,
           0x64a9b0431c06dULL}},
         {{0x4d239a3b513e8ULL, 0x29723f51b1066ULL, 0x642f4cf04d9c3ULL, 0x4da095aa09b7aULL,
           0x0a4e0373d784dULL}},
         {{0x3d6a15b7d2919ULL, 0x41aa75046a5d6ULL, 0x691751ec2d3daULL, 0x23638ab6721c4ULL,
           0x071a7d0ace183ULL}}},
        {{{0x4355220e14431ULL, 0x0e1362a283981ULL, 0x2757cd8359654ULL, 0x2e9cd7ab10d90ULL,
           0x7c69bcf761775ULL}},
         {{0x72daac887ba0bULL, 0x0b7f4ac5dda60ULL, 0x3bdda2c0498a4ULL, 0x74e67aa180160ULL,
           0x2c3bcc7146ea7ULL}},
         {{0x0d7eb04e8295fULL, 0x4a5ea1e6fa0feULL, 0x45e635c436c60ULL, 0x28ef4a8d4d18bULL,
           0x6f5a9a7322acaULL}}},
        {{{0x1d4eba3d944beULL, 0x0100f15f3dce5ULL, 0x61a700e367825ULL, 0x5922292ab3d23ULL,
           0x02ab9680ee8d3ULL}},
         {{0x1000c2f41c6c5ULL, 0x0219fdf737174ULL, 0x314727f127de7ULL, 0x7e5277d23b81eULL,
           0x494e21a2e147aULL}},
         {{0x48a85dde50d9aULL, 0x1c1f734493df4ULL, 0x47bdb64866889ULL, 0x59a7d048f8eecULL,
           0x6b5d76cbea46bULL}}},
        {{{0x141171e782522ULL, 0x6806d26da7c1fULL, 0x3f31d1bc79ab9ULL, 0x09f20459f5168ULL,
           0x16fb869c03dd3ULL}},
         {{0x7556cec0cd994ULL, 0x5eb9a03b7510aULL, 0x50ad1dd91cb71ULL, 0x1aa5780b48a47ULL,
           0x0ae333f685277ULL}},
         {{0x6199733b60962ULL, 0x69b157c266511ULL, 0x64740f893f1caULL, 0x03aa408fbf684ULL,
           0x3f81e38b8f70dULL}}},
        {{{0x37f355f17c824ULL, 0x07ae85334815bULL, 0x7e3abddd2e48fULL, 0x61eeabe1f45e5ULL,
           0x0ad3e2d34cdedULL}},
         {{0x10fcc7ed9affeULL, 0x4248cb0e96ff2ULL, 0x4311c115172e2ULL, 0x4c9d41cbf6925ULL,
           0x50510fc104f50ULL}},
         {{0x40fc5336e249dULL, 0x3386639fb2de1ULL, 0x7bbf871d17b78ULL, 0x75f796b7e8004ULL,
           0x127c158bf0fa1ULL}}},
        {{{0x28fc4ae51b974ULL, 0x26e89bfd2dbd4ULL, 0x4e122a07665cfULL, 0x7cab1203405c3ULL,
           0x4ed82479d167dULL}},
         {{0x17c422e9879a2ULL, 0x28a5946c8fec3ULL, 0x53ab32e912b77ULL, 0x7b44da09fe0a5ULL,
           0x354ef87d07ef4ULL}},
         {{0x3b52260c5d975ULL, 0x79d6836171fdcULL, 0x7d994f140d4bbULL, 0x1b6c404561854ULL,
           0x302d92d205392ULL}}},
        {{{0x0883fc739dc86ULL, 0x33db3c2da5561ULL, 0x1f0901d4f966dULL, 0x4fad50ba78cedULL,
           0x1d7ad57afe99bULL}},
         {{0x73c1349d93ebeULL, 0x1c863c07ad9e8ULL, 0x798f006a737ffULL, 0x4ab3a173e0f05ULL,
           0x2406901582cb3ULL}},
         {{0x336c1053761bfULL, 0x14d678f6db7d4ULL, 0x6d1925f9f7fe2ULL, 0x26df5d519bffcULL,
           0x3042c5dbf294cULL}}},
        {{{0x11dddc83091f2ULL, 0x58774fa9de08cULL, 0x426d6b45099b9ULL, 0x671fa156e568bULL,
           0x5bc0b69970219ULL}},
         {{0x79235b5441414ULL, 0x3d5e8375014b5ULL, 0x7e40e78433454ULL, 0x647b6dfce035fULL,
           0x7db1b183cd0b2ULL}},
         {{0x7dba1789d8a7dULL, 0x70fd3c8b07dc6ULL, 0x4447ace39a7d5ULL, 0x710f76d36feddULL,
           0x32412583af023ULL}}},
        {{{0x3377d9ab0f2b5ULL, 0x76a2412691d8aULL, 0x5cf220a6e2327ULL, 0x5fd4b08e2c176ULL,
           0x3992d9fc84e2dULL}},
         {{0x5f4ac331504d2ULL, 0x002c14b986924ULL, 0x14ee1d76e9893ULL, 0x36d3cff00089aULL,
           0x0c3e22d0d60ddULL}},
         {{0x1f8c2ded92e03ULL, 0x3b52887586a1bULL, 0x0d982d0ea8ffbULL, 0x449c97661d887ULL,
           0x46ff1058eb86fULL}}},
        {{{0x03f03c31f7806ULL, 0x36279895ce203ULL, 0x6bd7d2cc33e02ULL, 0x7e4cdb1844a78ULL,
           0x7fdaa5f6e8a4fULL}},
         {{0x047ad483de24bULL, 0x2c486865cca6bULL, 0x51267ba177641ULL, 0x1d7e9adbdaf7dULL,
           0x56cb9275594d2ULL}},
         {{0x3e932ade672f3ULL, 0x022daed80423fULL, 0x0d4387cc1ef19ULL, 0x206cfb5fd077bULL,
           0x15414c1b8d9cbULL}}},
        {{{0x24fad67882fbbULL, 0x40d8ec6f62b99ULL, 0x4b011d586af7aULL, 0x0ae181d97841eULL,
           0x76f34ea3376faULL}},
         {{0x12202bfcc6d84ULL, 0x04427271ad841ULL, 0x58d56b82b11d8ULL, 0x610d8945d3a7dULL,
           0x453d54d2157a7ULL}},
         {{0x0169f8420bdd6ULL, 0x2638e8e5738d6ULL, 0x77eafdc662525ULL, 0x231afa7b2f7a9ULL,
           0x248e14cee8e19ULL}}},
        {{{0x32e1a8b07e155ULL, 0x0362b8f7da4a1ULL, 0x4bb5c8d11135cULL, 0x52015167ee773ULL,
           0x3802940f6bff5ULL}},
         {{0x527ce7c831666ULL, 0x6ff3712952a6cULL, 0x013c01300f3f2ULL, 0x1e08c48fea7d7ULL,
           0x7aca19657268dULL}},
         {{0x3ea164eb08890ULL, 0x02c7ae9d702dbULL, 0x19e4fdb3766b3ULL, 0x2c2e50492a9fdULL,
           0x269611ba5c0f6ULL}}},
        {{{0x4465b71b0a016ULL, 0x23e50c2faca3bULL, 0x55ba91ff5dafeULL, 0x4ecfcf9905cf1ULL,
           0x4faf5f03202d2ULL}},
         {{0x19ba7522de4edULL, 0x7abcc0b73ec37ULL, 0x4fbb990dae6aeULL, 0x25071ff7841daULL,
           0x7ae310cf2a359ULL}},
         {{0x34ce2adc14f6aULL, 0x2f5865be2ef34ULL, 0x1aa8a9d4abe20ULL, 0x589a6834e52adULL,
           0x509eb2eed9bb3ULL}}},
    },
    {
        {{{0x4dae0b5511c9aULL, 0x5257fffe0d456ULL, 0x54108d1eb2180ULL, 0x096cc0f9baefaULL,
           0x3f6bd725da4eaULL}},
         {{0x0b9ab7f5745c6ULL, 0x5caf0f8d21d63ULL, 0x7debea408ea2bULL, 0x09edb93896d16ULL,
           0x36597d25ea5c0ULL}},
         {{0x58d7b106058acULL, 0x3cdf8d20bee69ULL, 0x00a4cb765015eULL, 0x36832337c7cc9ULL,
           0x7b7ecc19da60dULL}}},
        {{{0x64a51a77cfa9bULL, 0x29cf470ca0db5ULL, 0x4b60b6e0898d9ULL, 0x55d04ddffe6c7ULL,
           0x03bedc661bf5cULL}},
         {{0x2373c695c690dULL, 0x4c0c8520dcf18ULL, 0x384af4b7494b9ULL, 0x4ab4a8ea22225ULL,
           0x4235ad7601743ULL}},
         {{0x0cb0d078975f5ULL, 0x292313e530c4bULL, 0x38dbb9124a509ULL, 0x350d0655a11f1ULL,
           0x0e7ce2b0cdf06ULL}}},
        {{{0x6fedfd94b70f9ULL, 0x2383f9745bfd4ULL, 0x4beae27c4c301ULL, 0x75aa4416a3f3fULL,
           0x615256138aeceULL}},
         {{0x4643ac48c85a3ULL, 0x6878c2735b892ULL, 0x3a53523f4d877ULL, 0x3a504ed8bee9dULL,
           0x666e0a5d8fb46ULL}},
         {{0x3f64e4870cb0dULL, 0x61548b16d6557ULL, 0x7a261773596f3ULL, 0x7724d5f275d3aULL,
           0x7f0bc810d514dULL}}},
        {{{0x49dad737213a0ULL, 0x745dee5d31075ULL, 0x7b1a55e7fdbe2ULL, 0x5ba988f176ea1ULL,
           0x1d3a907ddec5aULL}},
         {{0x06ba426f4136fULL, 0x3cafc0606b720ULL, 0x518f0a2359cdaULL, 0x5fae5e46feca7ULL,
           0x0d1f8dbcf8eedULL}},
         {{0x693313ed081dcULL, 0x5b0a366901742ULL, 0x40c872ca4ca7eULL, 0x6f18094009e01ULL,
           0x00011b44a31bfULL}}},
        {{{0x61f696a0aa75cULL, 0x38b0a57ad42caULL, 0x1e59ab706fdc9ULL, 0x01308d46ebfcdULL,
           0x63d988a2d2851ULL}},
         {{0x7a06c3fc66c0cULL, 0x1c9bac1ba47fbULL, 0x23935c575038eULL, 0x3f0bd71c59c13ULL,
           0x3ac48d916e835ULL}},
         {{0x20753afbd232eULL, 0x71fbb1ed06002ULL, 0x39cae47a4af3aULL, 0x0337c0b34d9c2ULL,
           0x33fad52b2368aULL}}},
        {{{0x4c8d0c422cfe8ULL, 0x760b4275971a5ULL, 0x3da95bc1cad3dULL, 0x0f151ff5b7376ULL,
           0x3cc355ccb90a7ULL}},
         {{0x649c6c5e41e16ULL, 0x60667eee6aa80ULL, 0x4179d182be190ULL, 0x653d9567e6979ULL,
           0x16c0f429a256dULL}},
         {{0x69443903e9131ULL, 0x16f4ac6f9dd36ULL, 0x2ea4912e29253ULL, 0x2b4643e68d25dULL,
           0x631eaf426bae7ULL}}},
        {{{0x175b9a3700de8ULL, 0x77c5f00aa48fbULL, 0x3917785ca0317ULL, 0x05aa9b2c79399ULL,
           0x431f2c7f665f8ULL}},
         {{0x10410da66fe9fULL, 0x24d82dcb4d67dULL, 0x3e6fe0e17752dULL, 0x4dade1ecbb08fULL,
           0x5599648b1ea91ULL}},
         {{0x26344858f7b19ULL, 0x5f43d4a295ac0ULL, 0x242a75c52acd4ULL, 0x5934480220d10ULL,
           0x7b04715f91253ULL}}},
        {{{0x6c280c4e6bac6ULL, 0x3ada3b361766eULL, 0x42fe5125c3b4fULL, 0x111d84d4aac22ULL,
           0x48d0acfa57cdeULL}},
         {{0x5bd28acf6ae43ULL, 0x16fab8f56907dULL, 0x7acb11218d5f2ULL, 0x41fe02023b4dbULL,
           0x59b37bf5c2f65ULL}},
         {{0x726e47dabe671ULL, 0x2ec45e746f6c1ULL, 0x6580e53c74686ULL, 0x5eda104673f74ULL,
           0x16234191336d3ULL}}},
        {{{0x303be0f861166ULL, 0x56df2f9af4015ULL, 0x30a93cd7b1bc7ULL, 0x42e0e4c155414ULL,
           0x0c6d6b0baa0acULL}},
         {{0x2420c5adc23d7ULL, 0x7fb729c84b850ULL, 0x4170d2e253351ULL, 0x4850efb8db086ULL,
           0x162223e79bab5ULL}},
         {{0x51d66442f1ceeULL, 0x73667397ede0bULL, 0x4b764028fe31aULL, 0x059d28f241427ULL,
           0x78bd122f9428aULL}}},
        {{{0x61c1f6d3287f0ULL, 0x5da8d3b106bfaULL, 0x4a86af206b5f5ULL, 0x6141ff4349133ULL,
           0x26e7b59046b75ULL}},
         {{0x202eb006d54c4ULL, 0x72b55b143936aULL, 0x4670db0a8ab07ULL, 0x2685a28cc271cULL,
           0x287118bb0d4e6ULL}},
         {{0x23cfd0f72ed63ULL, 0x6ada0aabe4527ULL, 0x68ac65c0b0a70ULL, 0x07f2b94f3b54dULL,
           0x521eebf4cd723ULL}}},
        {{{0x1b7cd5cb9ec3dULL, 0x2ca7d1c7c5b2aULL, 0x284afbea29b84ULL, 0x3fe7826f5aefbULL,
           0x09d08d8982a67ULL}},
         {{0x6cc115d7d6974ULL, 0x629ad1ca6353aULL, 0x7ed02aa8b6056ULL, 0x45a7c250a6670ULL,
           0x58ac014cf090fULL}},
         {{0x6032e020ca710ULL, 0x4bf536dd97f3cULL, 0x1ad76bdadc512ULL, 0x19316251714d6ULL,
           0x31303d8c415eaULL}}},
        {{{0x6e4e4456521a5ULL, 0x7d4b39b75d02fULL, 0x1183239ba4f3bULL, 0x468679e57789cULL,
           0x3313c9450d223ULL}},
         {{0x4baf029a6a3f3ULL, 0x7b4e93ee4ba4eULL, 0x3bbce386312afULL, 0x11dadeba87a2cULL,
           0x5aa1b7e1bfe55ULL}},
         {{0x379ca2bced734ULL, 0x0ebb3a28c3409ULL, 0x71988263ad8c6ULL, 0x316559da23edcULL,
           0x1df0cb04b8065ULL}}},
        {{{0x0dd89f396eb7dULL, 0x0fc31107b8e30ULL, 0x332cb8523cd10ULL, 0x19cc8b29b287fULL,
           0x558d7e73ff61dULL}},
         {{0x65da67fa50eeeULL, 0x50acb370b1591ULL, 0x3a742d59ca641ULL, 0x5ddd0f2fde191ULL,
           0x09981a61f2216ULL}},
         {{0x00292d522d174ULL, 0x452429d172182ULL, 0x4cdd4d40646a1ULL, 0x4c5da16f5f74fULL,
           0x5f6f290fcbf78ULL}}},
        {{{0x3728110908194ULL, 0x68b2f89661b63ULL, 0x2bda261648a41ULL, 0x2a450bd21248cULL,
           0x4e8a57784abbfULL}},
         {{0x7da76825e5701ULL, 0x145af12af7388ULL, 0x64db4b9ecb845ULL, 0x0332c3de6aa7dULL,
           0x6b70e3731751cULL}},
         {{0x2f669287a2e9cULL, 0x291272089e37aULL, 0x4ec4366e29e37ULL, 0x6eb416e5d0f1dULL,
           0x0d79e09dcdba9ULL}}},
        {{{0x2747095a0add5ULL, 0x128af8eb9a49dULL, 0x1ef6f865260c6ULL, 0x292620d76bc72ULL,
           0x775a5e08a9089ULL}},
         {{0x1875e28c60790ULL, 0x09773d41e0834ULL, 0x168ee0b398373ULL, 0x66842ee7e32d0ULL,
           0x73e23e24e5c09ULL}},
         {{0x19bf3eb95e684ULL, 0x2fa2ef64cf3dfULL, 0x197ba070b93eaULL, 0x16e690b70df71ULL,
           0x281317fc2b8abULL}}},
    },
    {
        {{{0x5cc9dc80c1ac0ULL, 0x683671486d4cdULL, 0x76f5f1a5e8173ULL, 0x6d5d3f5f9df4aULL,
           0x7da0b8f68d7e7ULL}},
         {{0x02014385675a6ULL, 0x6155fb53d1defULL, 0x37ea32e89927cULL, 0x059a668f5a82eULL,
           0x46115aba1d4dcULL}},
         {{0x71953c3b5da76ULL, 0x6642233d37a81ULL, 0x2c9658076b1bdULL, 0x5a581e63010ffULL,
           0x5a5f887e83674ULL}}},
        {{{0x628d3a0a643b9ULL, 0x01cd8640c93d2ULL, 0x0b7b0cad70f2cULL, 0x3864da98144beULL,
           0x43e37ae2d5d1cULL}},
         {{0x301cf70a13d11ULL, 0x2a6a1ba1891ecULL, 0x2f291fb3f3ae0ULL, 0x21a7b814bea52ULL,
           0x3669b656e44d1ULL}},
         {{0x63f06eda6e133ULL, 0x233342758070fULL, 0x098e0459cc075ULL, 0x4df5ead6c7c1bULL,
           0x6a21e6cd4fd5eULL}}},
        {{{0x129126699b2e3ULL, 0x0ee11a2603de8ULL, 0x60ac2f5c74c21ULL, 0x59b192a196808ULL,
           0x45371b07001e8ULL}},
         {{0x6170a3046e65fULL, 0x5401a46a49e38ULL, 0x20add5561c4a8ULL, 0x7abb4edde9e46ULL,
           0x586bf9f1a195fULL}},
         {{0x3088d5ef8790bULL, 0x38c2126fcb4dbULL, 0x685bae149e3c3ULL, 0x0bcd601a4e930ULL,
           0x0eafb03790e52ULL}}},
        {{{0x0805e0f75ae1dULL, 0x464cc59860a28ULL, 0x248e5b7b00befULL, 0x5d99675ef8f75ULL,
           0x44ae3344c5435ULL}},
         {{0x555c13748042fULL, 0x4d041754232c0ULL, 0x521b430866907ULL, 0x3308e40fb9c39ULL,
           0x309acc675a02cULL}},
         {{0x289b9bba543eeULL, 0x3ab592e28539eULL, 0x64d82abcdd83aULL, 0x3c78ec172e327ULL,
           0x62d5221b7f946ULL}}},
        {{{0x5d4263af77a3cULL, 0x23fdd2289aeb0ULL, 0x7dc64f77eb9ecULL, 0x01bd28338402cULL,
           0x14f29a5383922ULL}},
         {{0x4299c18d0936dULL, 0x5914183418a49ULL, 0x52a18c721aed5ULL, 0x2b151ba82976dULL,
           0x5c0efde4bc754ULL}},
         {{0x17edc25b2d7f5ULL, 0x37336a6081beeULL, 0x7b5318887e5c3ULL, 0x49f6d491a5be1ULL,
           0x5e72365c7bee0ULL}}},
        {{{0x339062f08b33eULL, 0x4bbf3e657cfb2ULL, 0x67af7f56e5967ULL, 0x4dbd67f9ed68fULL,
           0x70b20555cb734ULL}},
         {{0x3fc074571217fULL, 0x3a0d29b2b6aebULL, 0x06478ccdde59dULL, 0x55e4d051bddfaULL,
           0x77f1104c47b4eULL}},
         {{0x113c555112c4cULL, 0x7535103f9b7caULL, 0x140ed1d9a2108ULL, 0x02522333bc2afULL,
           0x0e34398f4a064ULL}}},
        {{{0x30b093e4b1928ULL, 0x1ce7e7ec80312ULL, 0x4e575bdf78f84ULL, 0x61f7a190bed39ULL,
           0x6f8aded6ca379ULL}},
         {{0x522d93ecebde8ULL, 0x024f045e0f6cfULL, 0x16db63426cfa1ULL, 0x1b93a1fd30fd8ULL,
           0x5e5405368a362ULL}},
         {{0x0123dfdb7b29aULL, 0x4344356523c68ULL, 0x79a527921ee5fULL, 0x74bfccb3e817eULL,
           0x780de72ec8d3dULL}}},
        {{{0x7eaf300f42772ULL, 0x5455188354ce3ULL, 0x4dcca4a3dcbacULL, 0x3d314d0bfebcbULL,
           0x1defc6ad32b58ULL}},
         {{0x28545089ae7bcULL, 0x1e38fe9a0c15cULL, 0x12046e0e2377bULL, 0x6721c560aa885ULL,
           0x0eb28bf671928ULL}},
         {{0x3be1aef5195a7ULL, 0x6f22f62bdb5ebULL, 0x39768b8523049ULL, 0x43394c8fbfdbdULL,
           0x467d201bf8dd2ULL}}},
        {{{0x74bf772ec328bULL, 0x63d126d1a6996ULL, 0x2193c4fffb643ULL, 0x707b4db2011baULL,
           0x3ef7c1ab7acbcULL}},
         {{0x4b4ab471cbcedULL, 0x472e38d06fa23ULL, 0x3ad6ffd73a808ULL, 0x6458a0840efe4ULL,
           0x166f19391a11cULL}},
         {{0x5a3e049ea16baULL, 0x45980ebc3f30cULL, 0x1539eda5fbe0aULL, 0x29b3db214de32ULL,
           0x14ccd4a191222ULL}}},
        {{{0x28b84478f3d3bULL, 0x418ad51f728b4ULL, 0x1efe05a460c92ULL, 0x40fbaad50e056ULL,
           0x72cba38cb7bc5ULL}},
         {{0x17c934b338da5ULL, 0x32144cd2eaad0ULL, 0x3eb9ca1c482c4ULL, 0x1f359008c53a0ULL,
           0x7c8453d2e47b3ULL}},
         {{0x5a48708eddde8ULL, 0x3514d5b6d1c13ULL, 0x2996fb9488e9fULL, 0x271f2fc84af5fULL,
           0x2443e70425ebaULL}}},
        {{{0x177bf5e83617fULL, 0x09da83c4825a3ULL, 0x6a7931f8ce5a2ULL, 0x3325201b72571ULL,
           0x445c94fb3866bULL}},
         {{0x6fb64e7ed26b4ULL, 0x78a9c42d7e7d8ULL, 0x3767eea87e557ULL, 0x1f21d06a92349ULL,
           0x3349ed00b559dULL}},
         {{0x2f2f238cf2986ULL, 0x4369d2176f314ULL, 0x5677f0070c91cULL, 0x479c79f206f93ULL,
           0x29c89a29b62caULL}}},
        {{{0x218ef737a150aULL, 0x2789d6bf7487aULL, 0x19d6abf62e433ULL, 0x28e34ac055eddULL,
           0x0af04c893de7aULL}},
         {{0x39878e73666c5ULL, 0x475e70f00affdULL, 0x77abff3eb3d1cULL, 0x2a1d1e96ce079ULL,
           0x43c258dc825a3ULL}},
         {{0x4f5cdc698fed2ULL, 0x7eadb0c6d358eULL, 0x22c0ca7a3a5f7ULL, 0x5e7f602056902ULL,
           0x3d56f36c55476ULL}}},
        {{{0x2492390bf4ca8ULL, 0x3342d85d5e356ULL, 0x23eccdfa76f40ULL, 0x6ab4ab08846b4ULL,
           0x3fe46cb74f448ULL}},
         {{0x599bc36f7bea5ULL, 0x466de115180baULL, 0x50166d51f7f51ULL, 0x33dc56ce2050dULL,
           0x7aa56c3659784ULL}},
         {{0x4704de6f4834fULL, 0x444b8daee3aa6ULL, 0x4794292b1e425ULL, 0x2131929da80e9ULL,
           0x42fdb9014fb9dULL}}},
        {{{0x258efdab4eb18ULL, 0x5cfc787500e74ULL, 0x2d3a3044b4e91ULL, 0x78571f9a74d2cULL,
           0x19122ceebb625ULL}},
         {{0x0c0bb4b17c37dULL, 0x75d5b37529b86ULL, 0x6fd05c7e4b638ULL, 0x657cceef12029ULL,
           0x0018c51cd1170ULL}},
         {{0x5e1129dc87b7bULL, 0x2b9e001e6ac10ULL, 0x1b01554288a58ULL, 0x06a5983233d13ULL,
           0x057b8f648a95cULL}}},
        {{{0x650aeb74f4a44ULL, 0x559812ee97e45ULL, 0x23084d44fe7c7ULL, 0x6fe90a091cf1bULL,
           0x3df041ab3b6deULL}},
         {{0x4985ef74c6addULL, 0x1d71a1cb742ebULL, 0x1b0383988243cULL, 0x538e5d783eab6ULL,
           0x69590f15ef2f0ULL}},
         {{0x2f638987e0f96ULL, 0x24d225b22fe16ULL, 0x208b39c295e1dULL, 0x16dbd57016a67ULL,
           0x766ba4cc1b424ULL}}},
    },
    {
        {{{0x257a22796bb14ULL, 0x6f360fb443e75ULL, 0x680e47220eaeaULL, 0x2fcf2a5f10c18ULL,
           0x5ee7fb38d8320ULL}},
         {{0x40ff9ce5ec54bULL, 0x57185e261b35bULL, 0x3e254540e70a9ULL, 0x1b5814003e3f8ULL,
           0x78968314ac04bULL}},
         {{0x5fdcb41446a8eULL, 0x5286926ff2a71ULL, 0x0f231e296b3f6ULL, 0x684a357c84693ULL,
           0x61d0633c9bca0ULL}}},
        {{{0x328bcf8fc73dfULL, 0x3b4de06ff95b4ULL, 0x30aa427ba11a5ULL, 0x5ee31bfda6d9cULL,
           0x5b23ac2df8067ULL}},
         {{0x44935ffdb2566ULL, 0x12f016d176c6eULL, 0x4fbb00f16f5aeULL, 0x3fab78d99402aULL,
           0x6e965fd847aedULL}},
         {{0x2b953ee80527bULL, 0x55f5bcdb1b35aULL, 0x43a0b3fa23c66ULL, 0x76e07388b820aULL,
           0x79b9bbb9dd95dULL}}},
        {{{0x17dae8e9f7374ULL, 0x719f76102da33ULL, 0x5117c2a80ca8bULL, 0x41a66b65d0936ULL,
           0x1ba811460accbULL}},
         {{0x355406a3126c2ULL, 0x50d1918727d76ULL, 0x6e5ea0b498e0eULL, 0x0a3b6063214f2ULL,
           0x5065f158c9fd2ULL}},
         {{0x169fb0c429954ULL, 0x59aedd9ecee10ULL, 0x39916eb851802ULL, 0x57917555cc538ULL,
           0x3981f39e58a4fULL}}},
        {{{0x5dfa56de66fdeULL, 0x0058809075908ULL, 0x6d3d8cb854a94ULL, 0x5b2f4e970b1e3ULL,
           0x30f4452edcbc1ULL}},
         {{0x38a7559230a93ULL, 0x52c1cde8ba31fULL, 0x2a4f2d4745a3dULL, 0x07e9d42d4a28aULL,
           0x38dc083705acdULL}},
         {{0x52782c5759740ULL, 0x53f3397d990adULL, 0x3a939c7e84d15ULL, 0x234c4227e39e0ULL,
           0x632d9a1a593f2ULL}}},
        {{{0x1fd11ed0c84a7ULL, 0x021b3ed2757e1ULL, 0x73e1de58fc1c6ULL, 0x5d110c84616abULL,
           0x3a5a7df28af64ULL}},
         {{0x36b15b807cba6ULL, 0x3f78a9e1afed7ULL, 0x0a59c2c608f1fULL, 0x52bdd8ecb81b7ULL,
           0x0b24f48847ed4ULL}},
         {{0x2d4be511beac7ULL, 0x6bda4d99e5b9bULL, 0x17e6996914e01ULL, 0x7b1f0ce7fcf80ULL,
           0x34fcf74475481ULL}}},
        {{{0x31dab78cfaa98ULL, 0x4e3216e5e54b7ULL, 0x249823973b689ULL, 0x2584984e48885ULL,
           0x0119a3042fb37ULL}},
         {{0x7e04c789767caULL, 0x1671b28cfb832ULL, 0x7e57ea2e1c537ULL, 0x1fbaaef444141ULL,
           0x3d3bdc164dfa6ULL}},
         {{0x2d89ce8c2177dULL, 0x6cd12ba182cf4ULL, 0x20a8ac19a7697ULL, 0x539fab2cc72d9ULL,
           0x56c088f1ede20ULL}}},
        {{{0x35fac24f38f02ULL, 0x7d75c6197ab03ULL, 0x33e4bc2a42fa7ULL, 0x1c7cd10b48145ULL,
           0x038b7ea483590ULL}},
         {{0x53d1110a86e17ULL, 0x6416eb65f466dULL, 0x41ca6235fce20ULL, 0x5c3fc8a99bb12ULL,
           0x09674c6b99108ULL}},
         {{0x6f82199316ff8ULL, 0x05d54f1a9f3e9ULL, 0x3bcc5d0bd274aULL, 0x5b284b8d2d5adULL,
           0x6e5e31025969eULL}}},
        {{{0x4fb0e63066222ULL, 0x130f59747e660ULL, 0x041868fecd41aULL, 0x3105e8c923bc6ULL,
           0x3058ad43d1838ULL}},
         {{0x462f587e593fbULL, 0x3d94ba7ce362dULL, 0x330f9b52667b7ULL, 0x5d45a48e0f00aULL,
           0x08f5114789a8dULL}},
         {{0x40ffde57663d0ULL, 0x71445d4c20647ULL, 0x2653e68170f7cULL, 0x64cdee3c55ed6ULL,
           0x26549fa4efe3dULL}}},
        {{{0x71c6ebfd13533ULL, 0x54e3ae3cb6979ULL, 0x6e851e2558887ULL, 0x58178f3a6ed9aULL,
           0x73ad2c21de82dULL}},
         {{0x2a5f7a05c1017ULL, 0x78c6220bef3f9ULL, 0x272dace33455bULL, 0x5c869172c2c2cULL,
           0x09a904fd55067ULL}},
         {{0x6787db453af58ULL, 0x4a0372aa432edULL, 0x67a7e7a554d35ULL, 0x53fb6621951f9ULL,
           0x4772156a84badULL}}},
        {{{0x5101c30c0892bULL, 0x1ab8808f2024fULL, 0x6ecf5056c7900ULL, 0x753d194bcb7cbULL,
           0x6816b75674124ULL}},
         {{0x58f2613abdae3ULL, 0x7351d16cbbb61ULL, 0x3cec51ef0786cULL, 0x74ad2bd32d2d3ULL,
           0x32f4cf5a48832ULL}},
         {{0x3e730c54a3722ULL, 0x1b458418468b3ULL, 0x02d9776cee7adULL, 0x65ee4a3e3129bULL,
           0x366f8c027a68dULL}}},
        {{{0x5fddad887c045ULL, 0x26941f54c818fULL, 0x0fa5acccfeed8ULL, 0x6ad506a913f83ULL,
           0x095e321519441ULL}},
         {{0x3fbe007b49dd4ULL, 0x4e55b1d957e8fULL, 0x2f646f454b789ULL, 0x3fbf2de32da38ULL,
           0x56c8ffd47e95eULL}},
         {{0x6f1dd76b96559ULL, 0x64f710e8d9768ULL, 0x3d0acdc91d21dULL, 0x0729a31c57cdcULL,
           0x1f53b8a96786dULL}}},
        {{{0x68d5ffebb50a7ULL, 0x56a99cc818d30ULL, 0x67e7f53c1d0f9ULL, 0x641c0ad04c5ddULL,
           0x16e05886620c8ULL}},
         {{0x4d462de864067ULL, 0x1d0c280910d7aULL, 0x463d3d45855baULL, 0x06e7e77f03e7eULL,
           0x2aab4cdeb6afaULL}},
         {{0x7b012ea8a685aULL, 0x66e0c172e364bULL, 0x45b7ba9ba8336ULL, 0x005f94a69c4f8ULL,
           0x121d162bda6feULL}}},
        {{{0x3f38c6e685e4aULL, 0x4cd918495d952ULL, 0x2accc79cbacfaULL, 0x5d0836382f26cULL,
           0x6c9ed3b36caceULL}},
         {{0x2943a607fa1b2ULL, 0x549a81a425154ULL, 0x4e4090fac478eULL, 0x205bd7ca92e60ULL,
           0x52f460aab73b8ULL}},
         {{0x40cc07840752fULL, 0x38431f4ab3d1cULL, 0x58d49379a3adfULL, 0x52d7ad9bcc9c4ULL,
           0x33bba9a3b34caULL}}},
        {{{0x0a2fc5f309bf8ULL, 0x5b1e7ae01e53cULL, 0x3a10c2fef9e1aULL, 0x408506f39f590ULL,
           0x56b5b261b6f18ULL}},
         {{0x2cdd3e8ec1103ULL, 0x5f32dea905f12ULL, 0x04c17497ccca6ULL, 0x2c4a078ff60c5ULL,
           0x0f8f874ee6007ULL}},
         {{0x10d1d48f4b38aULL, 0x4b59ef06ff706ULL, 0x264da509a6d36ULL, 0x22596f17a6decULL,
           0x1b9a1656564eaULL}}},
        {{{0x4a255d12b7033ULL, 0x6421f80403feaULL, 0x22413889609f0ULL, 0x6bcc7beef1229ULL,
           0x2536b4582c969ULL}},
         {{0x579cbf290b917ULL, 0x78b07907c2f48ULL, 0x745705b9ef650ULL, 0x4bdf201ce5067ULL,
           0x10098214ec5a2ULL}},
         {{0x07f4b71592f6dULL, 0x7fb7d4455e839ULL, 0x0253368040c2eULL, 0x57252abee13e9ULL,
           0x3aaf251704502ULL}}},
    },
    {
        {{{0x600c9193b877fULL, 0x21c1b8a0d7765ULL, 0x379927fb38ea2ULL, 0x70d7679dbe01bULL,
           0x5f46040898de9ULL}},
         {{0x58845832fcedbULL, 0x135cd7f0c6e73ULL, 0x53ffbdfe8e35bULL, 0x22f195e06e55bULL,
           0x73937e8814bceULL}},
         {{0x37116297bf48dULL, 0x45a9e0d069720ULL, 0x25af71aa744ecULL, 0x41af0cb8aaba3ULL,
           0x2cf8a4e891d5eULL}}},
        {{{0x5487e17d06ba2ULL, 0x3872a032d6596ULL, 0x65e28c09348e0ULL, 0x27b6bb2ce40c2ULL,
           0x7a6f7f2891d6aULL}},
         {{0x3fd8707110f67ULL, 0x26f8716a92db2ULL, 0x1cdaa1b753027ULL, 0x504be58b52661ULL,
           0x2049bd6e58252ULL}},
         {{0x1fd8d6a9aef49ULL, 0x7cb67b7216fa1ULL, 0x67aff53c3b982ULL, 0x20ea610da9628ULL,
           0x6011aadfc5459ULL}}},
        {{{0x6d0c802cbf890ULL, 0x141bfed554c7bULL, 0x6dbb667ef4263ULL, 0x58f3126857edcULL,
           0x69ce18b779340ULL}},
         {{0x7926dcf95f83cULL, 0x42e25120e2becULL, 0x63de96df1fa15ULL, 0x4f06b50f3f9ccULL,
           0x6fc5cc1b0b62fULL}},
         {{0x75528b29879cbULL, 0x79a8fd2125a3dULL, 0x27c8d4b746ab8ULL, 0x0f8893f02210cULL,
           0x15596b3ae5710ULL}}},
        {{{0x731167e5124caULL, 0x17b38e8bbe13fULL, 0x3d55b942f9056ULL, 0x09c1495be913fULL,
           0x3aa4e241afb6dULL}},
         {{0x739d23f9179a2ULL, 0x632fadbb9e8c4ULL, 0x7c8522bfe0c48ULL, 0x6ed0983ef5aa9ULL,
           0x0d2237687b5f4ULL}},
         {{0x138bf2a3305f5ULL, 0x1f45d24d86598ULL, 0x5274bad2160feULL, 0x1b6041d58d12aULL,
           0x32fcaa6e4687aULL}}},
        {{{0x7a4732787ccdfULL, 0x11e427c7f0640ULL, 0x03659385f8c64ULL, 0x5f4ead9766bfbULL,
           0x746f6336c2600ULL}},
         {{0x56e8dc57d9af5ULL, 0x5b3be17be4f78ULL, 0x3bf928cf82f4bULL, 0x52e55600a6f11ULL,
           0x4627e9cefebd6ULL}},
         {{0x2f345ab6c971cULL, 0x653286e63e7e9ULL, 0x51061b78a23adULL, 0x14999acb54501ULL,
           0x7b4917007ed66ULL}}},
        {{{0x41b28dd53a2ddULL, 0x37be85f87ea86ULL, 0x74be3d2a85e41ULL, 0x1be87fac96ca6ULL,
           0x1d03620fe08cdULL}},
         {{0x5fb5cab84b064ULL, 0x2513e778285b0ULL, 0x457383125e043ULL, 0x6bda3b56e223dULL,
           0x122ba376f844fULL}},
         {{0x232cda2b4e554ULL, 0x0422ba30ff840ULL, 0x751e7667b43f5ULL, 0x6261755da5f3eULL,
           0x02c70bf52b68eULL}}},
        {{{0x532bf458d72e1ULL, 0x40f96e796b59cULL, 0x22ef79d6f9da3ULL, 0x501ab67beca77ULL,
           0x6b0697e3feb43ULL}},
         {{0x7ec4b5d0b2fbbULL, 0x200e910595450ULL, 0x742057105715eULL, 0x2f07022530f60ULL,
           0x26334f0a409efULL}},
         {{0x0f04adf62a3c0ULL, 0x5e0edb48bb6d9ULL, 0x7c34aa4fbc003ULL, 0x7d74e4e5cac24ULL,
           0x1cc37f43441b2ULL}}},
        {{{0x656f1c9ceaeb9ULL, 0x7031cacad5aecULL, 0x1308cd0716c57ULL, 0x41c1373941942ULL,
           0x3a346f772f196ULL}},
         {{0x7565a5cc7324fULL, 0x01ca0d5244a11ULL, 0x116b067418713ULL, 0x0a57d8c55edaeULL,
           0x6c6809c103803ULL}},
         {{0x55112e2da6ac8ULL, 0x6363d0a3dba5aULL, 0x319c98ba6f40cULL, 0x2e84b03a36ec7ULL,
           0x05911b9f6ef7cULL}}},
        {{{0x746c73c3002b9ULL, 0x7b098f5fcec3eULL, 0x70f4816034a28ULL, 0x526f8619b609aULL,
           0x46f5fb3408dfbULL}},
         {{0x5adbe5c067b31ULL, 0x53e1241c568b7ULL, 0x57dbf1d13102fULL, 0x740a79b77e50dULL,
           0x00b7c294893fbULL}},
         {{0x5648a107d1a26ULL, 0x4f0caae6d47cfULL, 0x1b576f0a73736ULL, 0x1a5e57d95ffbfULL,
           0x5912c4c514176ULL}}},
        {{{0x1583bfce4b850ULL, 0x749bf1c1906e6ULL, 0x79866676ce927ULL, 0x22dd6d704b2faULL,
           0x7c203d2443cbbULL}},
         {{0x6f282b45756d4ULL, 0x7c576a17e3c40ULL, 0x6f95dd3689466ULL, 0x5bb887dd02bf0ULL,
           0x60a4d07554644ULL}},
         {{0x0e43ce377cea3ULL, 0x77dbcf52e415dULL, 0x69a0d067eb616ULL, 0x0a7c5cdcbab4cULL,
           0x4d3ac9024d2c0ULL}}},
        {{{0x4d7c9aac4f6c4ULL, 0x72ccb8c873071ULL, 0x2541355512f1eULL, 0x21142904df086ULL,
           0x051fd653ad273ULL}},
         {{0x1092d91c31ae4ULL, 0x4a2e91471815bULL, 0x7d148b65a5e4dULL, 0x66f9883a34755ULL,
           0x77ad86d758675ULL}},
         {{0x651f9ab1f4810ULL, 0x4b85ce83b8327ULL, 0x4227ea6ce7eb7ULL, 0x39f11039ca66eULL,
           0x2f33e9d7d305aULL}}},
        {{{0x32a6537dbdacaULL, 0x1c5a4d9d274d2ULL, 0x2bf8a5f2b9ca2ULL, 0x2516614893602ULL,
           0x40f9e4812b8f5ULL}},
         {{0x51ae799dd139aULL, 0x0349022b165f3ULL, 0x46dadd98a302aULL, 0x7e8926c3e1d41ULL,
           0x5f87c486c741aULL}},
         {{0x33ea0370902beULL, 0x13c148aa72e19ULL, 0x05a9754a5ae6dULL, 0x5289e7835eeadULL,
           0x7dc3ec667ff9fULL}}},
        {{{0x0ab8175bbbcdcULL, 0x629c0517a168fULL, 0x0cdbf292d07fbULL, 0x2c31814275c71ULL,
           0x4b3325566afbeULL}},
         {{0x2e4d49e68193dULL, 0x19e6d39c1e513ULL, 0x47438353e159aULL, 0x3c55f55561209ULL,
           0x36b369dd1d1c8ULL}},
         {{0x479b18e86875dULL, 0x2dbf73139be72ULL, 0x7a0fad2dea5abULL, 0x0e54fd30f9037ULL,
           0x7fb772e4e9096ULL}}},
        {{{0x230ad3a72b96cULL, 0x16358c86353a4ULL, 0x4bdd51c4dc6feULL, 0x7361efb4a1a0bULL,
           0x1ff13cf867befULL}},
         {{0x05aaaa4e8c601ULL, 0x7308a37561928ULL, 0x033460174420fULL, 0x2ecb834a4c1ddULL,
           0x15b4f930a890fULL}},
         {{0x4a507dbfb2197ULL, 0x3c8cd8e8dfb11ULL, 0x60855603e0a5aULL, 0x771ed65cab77cULL,
           0x272919bfb49a4ULL}}},
        {{{0x580aedabd2adeULL, 0x55df08801d078ULL, 0x030696eda3eddULL, 0x3fb123362eb08ULL,
           0x1c13e998218b4ULL}},
         {{0x6a294d3a84204ULL, 0x2621a6ee20fe0ULL, 0x768fcbd715c9dULL, 0x457b503cda9afULL,
           0x396971efe3f9fULL}},
         {{0x3686046ac9a8cULL, 0x6d2324e03c652ULL, 0x3cb2933ff7236ULL, 0x3063b445dd118ULL,
           0x7bf8f7d051d45ULL}}},
    },
    {
        {{{0x7f29362730383ULL, 0x7fd7951459c36ULL, 0x7504c512d49e7ULL, 0x087ed7e3bc55fULL,
           0x7deb10149c726ULL}},
         {{0x048478f387475ULL, 0x69397d9678a3eULL, 0x67c8156c976f3ULL, 0x2eb4d5589226cULL,
           0x2c709e6c1c10aULL}},
         {{0x2af6a8766ee7aULL, 0x08aaa79a1d96cULL, 0x42f92d59b2fb0ULL, 0x1752c40009c07ULL,
           0x08e68e9ff62ceULL}}},
        {{{0x509d50ab8f2f9ULL, 0x1b8ab247be5e5ULL, 0x5d9b2e6b2e486ULL, 0x4faa5479a1339ULL,
           0x4cb13bd738f71ULL}},
         {{0x5500a4bc130adULL, 0x127a17a938695ULL, 0x02a26fa34e36dULL, 0x584d12e1ecc28ULL,
           0x2f1f3f87eeba3ULL}},
         {{0x48c75e515b64aULL, 0x75b6952071ef0ULL, 0x5d46d42965406ULL, 0x7746106989f9fULL,
           0x19a1e353c0ae2ULL}}},
        {{{0x172cdd596bdbdULL, 0x0731ddf881684ULL, 0x10426d64f8115ULL, 0x71a4fd8a9a3daULL,
           0x736bd3990266aULL}},
         {{0x47560bafa05c3ULL, 0x418dcabcc2fa3ULL, 0x35991cecf8682ULL, 0x24371a94b8c60ULL,
           0x41546b11c20c3ULL}},
         {{0x32d509334b3b4ULL, 0x16c102cae70aaULL, 0x1720dd51bf445ULL, 0x5ae662faf9821ULL,
           0x412295a2b87faULL}}},
        {{{0x55261e293eac6ULL, 0x06426759b65ccULL, 0x40265ae116a48ULL, 0x6c02304bae5bcULL,
           0x0760bb8d195adULL}},
         {{0x19b88f57ed6e9ULL, 0x4cdbf1904a339ULL, 0x42b49cd4e4f2cULL, 0x71a2e771909d9ULL,
           0x14e153ebb52d2ULL}},
         {{0x61a17cde6818aULL, 0x53dad34108827ULL, 0x32b32c55c55b6ULL, 0x2f9165f9347a3ULL,
           0x6b34be9bc33acULL}}},
        {{{0x469656571f2d3ULL, 0x0aa61ce6f423fULL, 0x3f940d71b27a1ULL, 0x185f19d73d16aULL,
           0x01b9c7b62e6ddULL}},
         {{0x72f643a78c0b2ULL, 0x3de45c04f9e7bULL, 0x706d68d30fa5cULL, 0x696f63e8e2f24ULL,
           0x2012c18f0922dULL}},
         {{0x355e55ac89d29ULL, 0x3e8b414ec7101ULL, 0x39db07c520c90ULL, 0x6f41e9b77efe1ULL,
           0x08af5b784e4baULL}}},
        {{{0x314d289cc2c4bULL, 0x23450e2f1bc4eULL, 0x0cd93392f92f4ULL, 0x1370c6a946b7dULL,
           0x6423c1d5afd98ULL}},
         {{0x499dc881f2533ULL, 0x34ef26476c506ULL, 0x4d107d2741497ULL, 0x346c4bd6efdb3ULL,
           0x32b79d71163a1ULL}},
         {{0x5f8d9edfcb36aULL, 0x1e6e8dcbf3990ULL, 0x7974f348af30aULL, 0x6e6724ef19c7cULL,
           0x480a5efbc13e2ULL}}},
        {{{0x14ce442ce221fULL, 0x18980a72516ccULL, 0x072f80db86677ULL, 0x703331fda526eULL,
           0x24b31d47691c8ULL}},
         {{0x1e70b01622071ULL, 0x1f163b5f8a16aULL, 0x56aaf341ad417ULL, 0x7989635d830f7ULL,
           0x47aa27600cb7bULL}},
         {{0x41eedc015f8c3ULL, 0x7cf8d27ef854aULL, 0x289e3584693f9ULL, 0x04a7857b309a7ULL,
           0x545b585d14ddaULL}}},
        {{{0x4e4d0e3b321e1ULL, 0x7451fe3d2ac40ULL, 0x666f678eea98dULL, 0x038858667feadULL,
           0x4d22dc3e64c8dULL}},
         {{0x7275ea0d43a0fULL, 0x681137dd7ccf7ULL, 0x1e79cbab79a38ULL, 0x22a214489a66aULL,
           0x0f62f9c332ba5ULL}},
         {{0x46589d63b5f39ULL, 0x7eaf979ec3f96ULL, 0x4ebe81572b9a8ULL, 0x21b7f5d61694aULL,
           0x1c0fa01a36371ULL}}},
        {{{0x525cc3814ec1fULL, 0x72c6bafda9accULL, 0x2fb8fcf33228eULL, 0x363b2fa9b5e38ULL,
           0x227098525cc4eULL}},
         {{0x7c0785d132cb1ULL, 0x538cb9834be30ULL, 0x1c2b049db4301ULL, 0x196a1819561a4ULL,
           0x2877f9a0e4422ULL}},
         {{0x73765d745ef15ULL, 0x35c953003874aULL, 0x52db93b865fa3ULL, 0x45844a35e839fULL,
           0x5b875f2667ba2ULL}}},
        {{{0x5312b48b972a3ULL, 0x611a4d7d12e63ULL, 0x51ec005a75d3cULL, 0x798d6a2425e29ULL,
           0x7d8e4a3588018ULL}},
         {{0x6c995f8ac8311ULL, 0x0ddd487ca83bbULL, 0x3418e063d8486ULL, 0x29ee6d26584d9ULL,
           0x0871258a9aee2ULL}},
         {{0x2a3ea284b370eULL, 0x44c830c10ada4ULL, 0x49d5ed7ab2e61ULL, 0x7f705d6e482c7ULL,
           0x1224c304f6334ULL}}},
        {{{0x064010c450bd9ULL, 0x5ed4aa57deb6aULL, 0x64c514878625dULL, 0x7c6a2dc264c2cULL,
           0x701d31686b1f9ULL}},
         {{0x0c0b2ceccb06fULL, 0x110287e731984ULL, 0x58b380899cea6ULL, 0x2c359a72af647ULL,
           0x5b951b54e5addULL}},
         {{0x7e787a513025bULL, 0x1a17a77213f8eULL, 0x3085ff9913b3cULL, 0x026cd1b52985eULL,
           0x5132d1e91054cULL}}},
        {{{0x6b57d88ac5d88ULL, 0x3889f6808574fULL, 0x74771202ac9a8ULL, 0x17c8591beef47ULL,
           0x7b9906e88feccULL}},
         {{0x4e10ba7db2ca3ULL, 0x37b441ffecd77ULL, 0x3de8701711673ULL, 0x0d8195727f34eULL,
           0x3891c02063d12ULL}},
         {{0x6a0949e185020ULL, 0x23aada2df03d8ULL, 0x084db6e8aeecbULL, 0x608bf2b0bbf4aULL,
           0x7281471bb4839ULL}}},
        {{{0x17ceff2238316ULL, 0x16bc3c98601a5ULL, 0x01e36b029b8daULL, 0x7ea2ddffc4e41ULL,
           0x5338333f2b2a0ULL}},
         {{0x3dceb0c24a9acULL, 0x5335fae1fa779ULL, 0x172e1edf6f8a7ULL, 0x6ede46e6ac260ULL,
           0x3d13a782285c5ULL}},
         {{0x66afa6c14eaddULL, 0x1ea065b51d736ULL, 0x1d28bdea5dcd7ULL, 0x6e8e7cfc40d4eULL,
           0x3cd13f5c96468ULL}}},
        {{{0x1372c3fceb682ULL, 0x08f6523a20c5dULL, 0x7603d259ac889ULL, 0x7ba6ceeba0801ULL,
           0x6add899bdc503ULL}},
         {{0x15c4c7a4a71aaULL, 0x143b38520b6cbULL, 0x18257acbb2bf0ULL, 0x7c475f715f443ULL,
           0x501363db6764bULL}},
         {{0x1725af0892aebULL, 0x76b729c65c633ULL, 0x780b8eac18217ULL, 0x5cb9b9cf043f0ULL,
           0x3d170bc4477a8ULL}}},
        {{{0x1c8ee652e4e4eULL, 0x77f5f22971173ULL, 0x0fcb7ef1b7e08ULL, 0x1d4cb043796cbULL,
           0x051d4cbb6f2d1ULL}},
         {{0x78f4e25942853ULL, 0x6bc54dea94246ULL, 0x5788225946c85ULL, 0x59c2b8c8ba018ULL,
           0x37b9d0188c877ULL}},
         {{0x57f0144ec87c3ULL, 0x2300d44ba906fULL, 0x1b99a5a6ae378ULL, 0x5642be57c02fbULL,
           0x1a031e6df8015ULL}}},
    },
};

static void ge_add_stored(ge *r, const ge *p, const fe *sum, const fe *diff, const fe *td2)
{
    fe a, b, c, d, e, f, g, h;

    cced25519_fe_sub(&a, &p->Y, &p->X);
    cced25519_fe_mul(&a, &a, diff);
    cced25519_fe_add(&b, &p->Y, &p->X);
    cced25519_fe_mul(&b, &b, sum);
    cced25519_fe_mul(&c, &p->T, td2);
    cced25519_fe_add(&d, &p->Z, &p->Z);
    cced25519_fe_sub(&e, &b, &a);
    cced25519_fe_sub(&f, &d, &c);
    cced25519_fe_add(&g, &d, &c);
    cced25519_fe_add(&h, &b, &a);
    cced25519_fe_mul(&r->X, &e, &f);
    cced25519_fe_mul(&r->Y, &g, &h);
    cced25519_fe_mul(&r->T, &e, &h);
    cced25519_fe_mul(&r->Z, &f, &g);
}

void cced25519_ge_scalarmult_base(ge *r, const unsigned char s[32])
{
    ge q;
    fe sum, diff, td2;

    ge_identity(&q);
    for (int lane = CCED25519_BASE_STRIDE - 1; lane >= 0; lane--) {
        if (lane != CCED25519_BASE_STRIDE - 1) {
            ge_double(&q, &q);
            ge_double(&q, &q);
            ge_double(&q, &q);
            ge_double(&q, &q);
        }
        for (int i = 0; i < CCED25519_BASE_WINDOWS; i++) {
            const unsigned nibble = (unsigned)(CCED25519_BASE_STRIDE * i + lane);
            const uint64_t digit = (uint64_t)(s[nibble >> 1] >> (4 * (nibble & 1))) & 15;

            fe_1(&sum);
            fe_1(&diff);
            fe_0(&td2);
            for (uint64_t e = 1; e <= CCED25519_BASE_ENTRIES; e++) {
                const uint64_t hit = ((e ^ digit) - 1) >> 63;

                fe_cmov(&sum, &cced25519_base_table[i][e - 1][0], hit);
                fe_cmov(&diff, &cced25519_base_table[i][e - 1][1], hit);
                fe_cmov(&td2, &cced25519_base_table[i][e - 1][2], hit);
            }
            ge_add_stored(&q, &q, &sum, &diff, &td2);
        }
    }
    *r = q;
    cc_clear(sizeof(q), &q);
    cc_clear(sizeof(sum), &sum);
    cc_clear(sizeof(diff), &diff);
    cc_clear(sizeof(td2), &td2);
}

int cced25519_ge_is_small_order(const ge *h)
{
    static const unsigned char identity[32] = {1};
    ge q;
    unsigned char enc[32];

    q = *h;
    ge_double(&q, &q);
    ge_double(&q, &q);
    ge_double(&q, &q);
    cced25519_ge_encode(enc, &q);
    return cc_cmp_safe(sizeof(enc), enc, identity) == 0;
}

/*
 * Scalars, modulo L = 2^252 + 27742317777372353535851937790883648493.
 * Reduction is a fixed 512-iteration shift-and-subtract: the remainder stays
 * below L, so it always fits the eight limbs, and the conditional subtraction
 * is a mask, not a branch.
 */
static const uint32_t SC_L[8] = {
    0x5cf5d3edU, 0x5812631aU, 0xa2f79cd6U, 0x14def9deU,
    0x00000000U, 0x00000000U, 0x00000000U, 0x10000000U,
};

static void sc_reduce_limbs(unsigned char out[32], const uint32_t w[16])
{
    uint32_t r[8] = {0, 0, 0, 0, 0, 0, 0, 0};

    for (int bit = 511; bit >= 0; bit--) {
        uint32_t carry = (w[(unsigned)bit >> 5] >> ((unsigned)bit & 31)) & 1U;

        for (int j = 0; j < 8; j++) {
            uint32_t next = r[j] >> 31;

            r[j] = (r[j] << 1) | carry;
            carry = next;
        }

        uint32_t d[8];
        uint64_t borrow = 0;

        for (int j = 0; j < 8; j++) {
            uint64_t t = (uint64_t)r[j] - (uint64_t)SC_L[j] - borrow;

            d[j] = (uint32_t)t;
            borrow = (t >> 63) & 1U;
        }
        uint32_t sel = (uint32_t)(borrow - 1U); /* all ones when r >= L */
        for (int j = 0; j < 8; j++) {
            r[j] = (d[j] & sel) | (r[j] & ~sel);
        }
    }

    for (int j = 0; j < 8; j++) {
        out[4 * j] = (unsigned char)(r[j] & 0xffU);
        out[4 * j + 1] = (unsigned char)((r[j] >> 8) & 0xffU);
        out[4 * j + 2] = (unsigned char)((r[j] >> 16) & 0xffU);
        out[4 * j + 3] = (unsigned char)((r[j] >> 24) & 0xffU);
    }
}

void cced25519_sc_reduce(unsigned char out[32], const unsigned char *in, size_t len)
{
    uint32_t w[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    size_t n = len < 64 ? len : 64;

    for (size_t i = 0; i < n; i++) {
        w[i >> 2] |= (uint32_t)in[i] << (8 * (i & 3));
    }
    sc_reduce_limbs(out, w);
}

void cced25519_sc_muladd(unsigned char out[32], const unsigned char a[32],
                         const unsigned char b[32], const unsigned char c[32])
{
    uint32_t al[8], bl[8], cl[8], w[16];
    uint32_t p[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    uint64_t carry;
    int i, j;

    for (j = 0; j < 8; j++) {
        al[j] = (uint32_t)a[4 * j] | (uint32_t)a[4 * j + 1] << 8 | (uint32_t)a[4 * j + 2] << 16 |
                (uint32_t)a[4 * j + 3] << 24;
        bl[j] = (uint32_t)b[4 * j] | (uint32_t)b[4 * j + 1] << 8 | (uint32_t)b[4 * j + 2] << 16 |
                (uint32_t)b[4 * j + 3] << 24;
        cl[j] = (uint32_t)c[4 * j] | (uint32_t)c[4 * j + 1] << 8 | (uint32_t)c[4 * j + 2] << 16 |
                (uint32_t)c[4 * j + 3] << 24;
    }

    for (i = 0; i < 8; i++) {
        carry = 0;
        for (j = 0; j < 8; j++) {
            uint64_t t = (uint64_t)p[i + j] + (uint64_t)al[i] * (uint64_t)bl[j] + carry;

            p[i + j] = (uint32_t)t;
            carry = t >> 32;
        }
        p[i + 8] = (uint32_t)carry;
    }

    carry = 0;
    for (j = 0; j < 8; j++) {
        uint64_t t = (uint64_t)p[j] + (uint64_t)cl[j] + carry;

        p[j] = (uint32_t)t;
        carry = t >> 32;
    }
    for (j = 8; j < 16; j++) {
        uint64_t t = (uint64_t)p[j] + carry;

        p[j] = (uint32_t)t;
        carry = t >> 32;
    }

    for (j = 0; j < 16; j++) {
        w[j] = p[j];
    }
    sc_reduce_limbs(out, w);
    cc_clear(sizeof(al), al);
    cc_clear(sizeof(bl), bl);
    cc_clear(sizeof(cl), cl);
    cc_clear(sizeof(p), p);
    cc_clear(sizeof(w), w);
}

int cced25519_sc_is_canonical(const unsigned char s[32])
{
    for (int j = 7; j >= 0; j--) {
        uint32_t limb = (uint32_t)s[4 * j] | (uint32_t)s[4 * j + 1] << 8 |
                        (uint32_t)s[4 * j + 2] << 16 | (uint32_t)s[4 * j + 3] << 24;

        if (limb != SC_L[j]) {
            return limb < SC_L[j];
        }
    }
    return 0;
}
