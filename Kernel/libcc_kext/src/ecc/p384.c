/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NIST P-384 (secp384r1): ECDH and ECDSA with an RFC 6979 nonce, against
 * the contract in <corecrypto/ccp384.h>.
 *
 * Arithmetic is six 64-bit limbs, little-endian, held in Montgomery form
 * for both the field modulus p and the group order n. A product and its
 * Montgomery reduction are fixed carry chains, so a field or scalar multiply
 * runs the same instructions whatever its operands hold. The scalar multiply
 * walks signed 5-bit windows with a masked table lookup, and the group law resolves its exceptional
 * cases (P = Q, P = -Q and the point at infinity) by selecting between a general addition and a
 * doubling instead of branching on the operands.
 *
 * The constants are the ones FIPS 186-5 and SEC 2 publish; the suite checks
 * them against the curve equation and the RFC 6979 vectors.
 */

#include <corecrypto/cc.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccp384.h>
#include <corecrypto/ccsha.h>

#include <corecrypto/ccmem.h>
#include <stdint.h>

#include "p384_priv.h"

typedef uint64_t u64;
typedef unsigned __int128 u128;

#define LIMBS 6

typedef struct {
    u64 l[LIMBS];
} fe;

static const fe p_mod = {{
    0x00000000FFFFFFFFULL,
    0xFFFFFFFF00000000ULL,
    0xFFFFFFFFFFFFFFFEULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
}};

static const fe n_mod = {{
    0xECEC196ACCC52973ULL,
    0x581A0DB248B0A77AULL,
    0xC7634D81F4372DDFULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
}};

static const fe curve_b = {{
    0x2A85C8EDD3EC2AEFULL,
    0xC656398D8A2ED19DULL,
    0x0314088F5013875AULL,
    0x181D9C6EFE814112ULL,
    0x988E056BE3F82D19ULL,
    0xB3312FA7E23EE7E4ULL,
}};

static const fe gen_x = {{
    0x3A545E3872760AB7ULL,
    0x5502F25DBF55296CULL,
    0x59F741E082542A38ULL,
    0x6E1D3B628BA79B98ULL,
    0x8EB1C71EF320AD74ULL,
    0xAA87CA22BE8B0537ULL,
}};

static const fe gen_y = {{
    0x7A431D7C90EA0E5FULL,
    0x0A60B1CE1D7E819DULL,
    0xE9DA3113B5F0B8C0ULL,
    0xF8F41DBD289A147CULL,
    0x5D9E98BF9292DC29ULL,
    0x3617DE4A96262C6FULL,
}};

/* R^2 mod m with R = 2^384, the constant that converts into Montgomery form. */
static const fe rr_p = {{
    0xFFFFFFFE00000001ULL,
    0x0000000200000000ULL,
    0xFFFFFFFE00000000ULL,
    0x0000000200000000ULL,
    0x0000000000000001ULL,
    0x0000000000000000ULL,
}};

static const fe rr_n = {{
    0x2D319B2419B409A9ULL,
    0xFF3D81E5DF1AA419ULL,
    0xBC3E483AFCB82947ULL,
    0xD40D49174AAB1CC5ULL,
    0x3FB05B7A28266895ULL,
    0x0C84EE012B39BF21ULL,
}};

/* p - 2 and n - 2: the exponents of the two inversions (both moduli prime). */
static const fe p_minus_2 = {{
    0x00000000FFFFFFFDULL,
    0xFFFFFFFF00000000ULL,
    0xFFFFFFFFFFFFFFFEULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
}};

static const fe n_minus_2 = {{
    0xECEC196ACCC52971ULL,
    0x581A0DB248B0A77AULL,
    0xC7634D81F4372DDFULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
}};

/* -m^-1 mod 2^64 for the CIOS reduction. */
#define P_M0INV 0x0000000100000001ULL
#define N_M0INV 0x6ED46089E88FDC45ULL

/* All-ones when v is non-zero, zero otherwise. */
static u64 mask_nonzero(u64 v)
{
    return (u64)0 - ((v | ((u64)0 - v)) >> 63);
}

/* All-ones when a is zero, for use as a selection mask. */
static u64 mask_zero(const fe *a)
{
    u64 acc = 0;

    for (int i = 0; i < LIMBS; i++) {
        acc |= a->l[i];
    }
    return ~mask_nonzero(acc);
}

static int fe_is_zero(const fe *a)
{
    return (int)(mask_zero(a) & 1);
}

static void fe_copy(fe *r, const fe *a)
{
    for (int i = 0; i < LIMBS; i++) {
        r->l[i] = a->l[i];
    }
}

/* mask all-ones takes a, mask zero takes b. */
static void fe_select(fe *r, const fe *a, const fe *b, u64 mask)
{
    for (int i = 0; i < LIMBS; i++) {
        r->l[i] = (a->l[i] & mask) | (b->l[i] & ~mask);
    }
}

/* r = a * b * R^-1 mod m: the CIOS method, one pass, fixed trip counts. */
static void mont_mul_ref(fe *r, const fe *a, const fe *b, const fe *m, u64 m0inv)
{
    u64 t[LIMBS + 2];

    memset(t, 0, sizeof(t));

    for (int i = 0; i < LIMBS; i++) {
        u128 c = 0;

        for (int j = 0; j < LIMBS; j++) {
            u128 s = (u128)a->l[j] * b->l[i] + t[j] + c;

            t[j] = (u64)s;
            c = s >> 64;
        }

        u128 s = (u128)t[LIMBS] + c;

        t[LIMBS] = (u64)s;
        t[LIMBS + 1] = (u64)(s >> 64);

        u64 mi = t[0] * m0inv;

        c = ((u128)mi * m->l[0] + t[0]) >> 64;
        for (int j = 1; j < LIMBS; j++) {
            u128 s2 = (u128)mi * m->l[j] + t[j] + c;

            t[j - 1] = (u64)s2;
            c = s2 >> 64;
        }
        s = (u128)t[LIMBS] + c;
        t[LIMBS - 1] = (u64)s;
        t[LIMBS] = t[LIMBS + 1] + (u64)(s >> 64);
    }

    /*
     * t[0..LIMBS] is below 2m. Subtract m once and keep the difference when
     * there was no borrow, or when the top limb is set: a value above R is
     * brought back below m by that same subtraction.
     */
    u64 d[LIMBS];
    u64 borrow = 0;

    for (int i = 0; i < LIMBS; i++) {
        u128 s = (u128)t[i] - m->l[i] - borrow;

        d[i] = (u64)s;
        borrow = (u64)((s >> 64) & 1);
    }

    u64 take = mask_nonzero(t[LIMBS] | (borrow ^ 1));

    for (int i = 0; i < LIMBS; i++) {
        r->l[i] = (d[i] & take) | (t[i] & ~take);
    }
}

/* r = a + b mod m for a, b < m. */
static void mod_add_ref(fe *r, const fe *a, const fe *b, const fe *m)
{
    u64 s[LIMBS];
    u64 carry = 0;

    for (int i = 0; i < LIMBS; i++) {
        u128 t = (u128)a->l[i] + b->l[i] + carry;

        s[i] = (u64)t;
        carry = (u64)(t >> 64);
    }

    u64 d[LIMBS];
    u64 borrow = 0;

    for (int i = 0; i < LIMBS; i++) {
        u128 t = (u128)s[i] - m->l[i] - borrow;

        d[i] = (u64)t;
        borrow = (u64)((t >> 64) & 1);
    }

    u64 take = mask_nonzero(carry | (borrow ^ 1));

    for (int i = 0; i < LIMBS; i++) {
        r->l[i] = (d[i] & take) | (s[i] & ~take);
    }
}

/* r = a - b mod m for a, b < m. */
static void mod_sub_ref(fe *r, const fe *a, const fe *b, const fe *m)
{
    u64 s[LIMBS];
    u64 borrow = 0;

    for (int i = 0; i < LIMBS; i++) {
        u128 t = (u128)a->l[i] - b->l[i] - borrow;

        s[i] = (u64)t;
        borrow = (u64)((t >> 64) & 1);
    }

    u64 mask = (u64)0 - borrow;
    u64 carry = 0;

    for (int i = 0; i < LIMBS; i++) {
        u128 t = (u128)s[i] + (m->l[i] & mask) + carry;

        r->l[i] = (u64)t;
        carry = (u64)(t >> 64);
    }
}

static inline u64 adc(u64 a, u64 b, u64 *carry)
{
    u64 s;
    const u64 c1 = (u64)__builtin_add_overflow(a, b, &s);
    const u64 c2 = (u64)__builtin_add_overflow(s, *carry, &s);

    *carry = c1 | c2;
    return s;
}

static inline u64 sbb(u64 a, u64 b, u64 *borrow)
{
    u64 d;
    const u64 b1 = (u64)__builtin_sub_overflow(a, b, &d);
    const u64 b2 = (u64)__builtin_sub_overflow(d, *borrow, &d);

    *borrow = b1 | b2;
    return d;
}

static inline void fe_product(u64 t[2 * LIMBS], const fe *a, const fe *b)
{
    u64 c;
    u64 f;
    u128 p0, p1, p2, p3, p4, p5;

    f = b->l[0];
    p0 = (u128)a->l[0] * f;
    p1 = (u128)a->l[1] * f;
    p2 = (u128)a->l[2] * f;
    p3 = (u128)a->l[3] * f;
    p4 = (u128)a->l[4] * f;
    p5 = (u128)a->l[5] * f;
    c = 0;
    t[0] = (u64)p0;
    t[1] = adc((u64)p1, (u64)(p0 >> 64), &c);
    t[2] = adc((u64)p2, (u64)(p1 >> 64), &c);
    t[3] = adc((u64)p3, (u64)(p2 >> 64), &c);
    t[4] = adc((u64)p4, (u64)(p3 >> 64), &c);
    t[5] = adc((u64)p5, (u64)(p4 >> 64), &c);
    t[6] = (u64)(p5 >> 64) + c;

    f = b->l[1];
    p0 = (u128)a->l[0] * f;
    p1 = (u128)a->l[1] * f;
    p2 = (u128)a->l[2] * f;
    p3 = (u128)a->l[3] * f;
    p4 = (u128)a->l[4] * f;
    p5 = (u128)a->l[5] * f;
    c = 0;
    t[1] = adc(t[1], (u64)p0, &c);
    t[2] = adc(t[2], (u64)p1, &c);
    t[3] = adc(t[3], (u64)p2, &c);
    t[4] = adc(t[4], (u64)p3, &c);
    t[5] = adc(t[5], (u64)p4, &c);
    t[6] = adc(t[6], (u64)p5, &c);
    t[7] = c;
    c = 0;
    t[2] = adc(t[2], (u64)(p0 >> 64), &c);
    t[3] = adc(t[3], (u64)(p1 >> 64), &c);
    t[4] = adc(t[4], (u64)(p2 >> 64), &c);
    t[5] = adc(t[5], (u64)(p3 >> 64), &c);
    t[6] = adc(t[6], (u64)(p4 >> 64), &c);
    t[7] = adc(t[7], (u64)(p5 >> 64), &c);

    f = b->l[2];
    p0 = (u128)a->l[0] * f;
    p1 = (u128)a->l[1] * f;
    p2 = (u128)a->l[2] * f;
    p3 = (u128)a->l[3] * f;
    p4 = (u128)a->l[4] * f;
    p5 = (u128)a->l[5] * f;
    c = 0;
    t[2] = adc(t[2], (u64)p0, &c);
    t[3] = adc(t[3], (u64)p1, &c);
    t[4] = adc(t[4], (u64)p2, &c);
    t[5] = adc(t[5], (u64)p3, &c);
    t[6] = adc(t[6], (u64)p4, &c);
    t[7] = adc(t[7], (u64)p5, &c);
    t[8] = c;
    c = 0;
    t[3] = adc(t[3], (u64)(p0 >> 64), &c);
    t[4] = adc(t[4], (u64)(p1 >> 64), &c);
    t[5] = adc(t[5], (u64)(p2 >> 64), &c);
    t[6] = adc(t[6], (u64)(p3 >> 64), &c);
    t[7] = adc(t[7], (u64)(p4 >> 64), &c);
    t[8] = adc(t[8], (u64)(p5 >> 64), &c);

    f = b->l[3];
    p0 = (u128)a->l[0] * f;
    p1 = (u128)a->l[1] * f;
    p2 = (u128)a->l[2] * f;
    p3 = (u128)a->l[3] * f;
    p4 = (u128)a->l[4] * f;
    p5 = (u128)a->l[5] * f;
    c = 0;
    t[3] = adc(t[3], (u64)p0, &c);
    t[4] = adc(t[4], (u64)p1, &c);
    t[5] = adc(t[5], (u64)p2, &c);
    t[6] = adc(t[6], (u64)p3, &c);
    t[7] = adc(t[7], (u64)p4, &c);
    t[8] = adc(t[8], (u64)p5, &c);
    t[9] = c;
    c = 0;
    t[4] = adc(t[4], (u64)(p0 >> 64), &c);
    t[5] = adc(t[5], (u64)(p1 >> 64), &c);
    t[6] = adc(t[6], (u64)(p2 >> 64), &c);
    t[7] = adc(t[7], (u64)(p3 >> 64), &c);
    t[8] = adc(t[8], (u64)(p4 >> 64), &c);
    t[9] = adc(t[9], (u64)(p5 >> 64), &c);

    f = b->l[4];
    p0 = (u128)a->l[0] * f;
    p1 = (u128)a->l[1] * f;
    p2 = (u128)a->l[2] * f;
    p3 = (u128)a->l[3] * f;
    p4 = (u128)a->l[4] * f;
    p5 = (u128)a->l[5] * f;
    c = 0;
    t[4] = adc(t[4], (u64)p0, &c);
    t[5] = adc(t[5], (u64)p1, &c);
    t[6] = adc(t[6], (u64)p2, &c);
    t[7] = adc(t[7], (u64)p3, &c);
    t[8] = adc(t[8], (u64)p4, &c);
    t[9] = adc(t[9], (u64)p5, &c);
    t[10] = c;
    c = 0;
    t[5] = adc(t[5], (u64)(p0 >> 64), &c);
    t[6] = adc(t[6], (u64)(p1 >> 64), &c);
    t[7] = adc(t[7], (u64)(p2 >> 64), &c);
    t[8] = adc(t[8], (u64)(p3 >> 64), &c);
    t[9] = adc(t[9], (u64)(p4 >> 64), &c);
    t[10] = adc(t[10], (u64)(p5 >> 64), &c);

    f = b->l[5];
    p0 = (u128)a->l[0] * f;
    p1 = (u128)a->l[1] * f;
    p2 = (u128)a->l[2] * f;
    p3 = (u128)a->l[3] * f;
    p4 = (u128)a->l[4] * f;
    p5 = (u128)a->l[5] * f;
    c = 0;
    t[5] = adc(t[5], (u64)p0, &c);
    t[6] = adc(t[6], (u64)p1, &c);
    t[7] = adc(t[7], (u64)p2, &c);
    t[8] = adc(t[8], (u64)p3, &c);
    t[9] = adc(t[9], (u64)p4, &c);
    t[10] = adc(t[10], (u64)p5, &c);
    t[11] = c;
    c = 0;
    t[6] = adc(t[6], (u64)(p0 >> 64), &c);
    t[7] = adc(t[7], (u64)(p1 >> 64), &c);
    t[8] = adc(t[8], (u64)(p2 >> 64), &c);
    t[9] = adc(t[9], (u64)(p3 >> 64), &c);
    t[10] = adc(t[10], (u64)(p4 >> 64), &c);
    t[11] = adc(t[11], (u64)(p5 >> 64), &c);
}

static inline void reduce_finish(fe *r, const u64 t[2 * LIMBS], u64 carry, const fe *m)
{
    u64 d[LIMBS];
    u64 borrow = 0;
    u64 take;

    for (int i = 0; i < LIMBS; i++) {
        d[i] = sbb(t[LIMBS + i], m->l[i], &borrow);
    }
    take = mask_nonzero(carry | (borrow ^ 1));
    for (int i = 0; i < LIMBS; i++) {
        r->l[i] = (d[i] & take) | (t[LIMBS + i] & ~take);
    }
}

static inline void reduce_any(fe *r, u64 t[2 * LIMBS], const fe *m, u64 m0inv)
{
    u64 carry = 0;
    u64 c;
    u64 low;
    u64 high;
    u64 f;
    u128 p0, p1, p2, p3, p4, p5;

    f = t[0] * m0inv;
    p0 = (u128)m->l[0] * f;
    p1 = (u128)m->l[1] * f;
    p2 = (u128)m->l[2] * f;
    p3 = (u128)m->l[3] * f;
    p4 = (u128)m->l[4] * f;
    p5 = (u128)m->l[5] * f;
    c = 0;
    t[0] = adc(t[0], (u64)p0, &c);
    t[1] = adc(t[1], (u64)p1, &c);
    t[2] = adc(t[2], (u64)p2, &c);
    t[3] = adc(t[3], (u64)p3, &c);
    t[4] = adc(t[4], (u64)p4, &c);
    t[5] = adc(t[5], (u64)p5, &c);
    low = c;
    c = 0;
    t[1] = adc(t[1], (u64)(p0 >> 64), &c);
    t[2] = adc(t[2], (u64)(p1 >> 64), &c);
    t[3] = adc(t[3], (u64)(p2 >> 64), &c);
    t[4] = adc(t[4], (u64)(p3 >> 64), &c);
    t[5] = adc(t[5], (u64)(p4 >> 64), &c);
    t[6] = adc(t[6], (u64)(p5 >> 64), &c);
    high = c;
    c = 0;
    t[6] = adc(t[6], low + carry, &c);
    carry = high + c;

    f = t[1] * m0inv;
    p0 = (u128)m->l[0] * f;
    p1 = (u128)m->l[1] * f;
    p2 = (u128)m->l[2] * f;
    p3 = (u128)m->l[3] * f;
    p4 = (u128)m->l[4] * f;
    p5 = (u128)m->l[5] * f;
    c = 0;
    t[1] = adc(t[1], (u64)p0, &c);
    t[2] = adc(t[2], (u64)p1, &c);
    t[3] = adc(t[3], (u64)p2, &c);
    t[4] = adc(t[4], (u64)p3, &c);
    t[5] = adc(t[5], (u64)p4, &c);
    t[6] = adc(t[6], (u64)p5, &c);
    low = c;
    c = 0;
    t[2] = adc(t[2], (u64)(p0 >> 64), &c);
    t[3] = adc(t[3], (u64)(p1 >> 64), &c);
    t[4] = adc(t[4], (u64)(p2 >> 64), &c);
    t[5] = adc(t[5], (u64)(p3 >> 64), &c);
    t[6] = adc(t[6], (u64)(p4 >> 64), &c);
    t[7] = adc(t[7], (u64)(p5 >> 64), &c);
    high = c;
    c = 0;
    t[7] = adc(t[7], low + carry, &c);
    carry = high + c;

    f = t[2] * m0inv;
    p0 = (u128)m->l[0] * f;
    p1 = (u128)m->l[1] * f;
    p2 = (u128)m->l[2] * f;
    p3 = (u128)m->l[3] * f;
    p4 = (u128)m->l[4] * f;
    p5 = (u128)m->l[5] * f;
    c = 0;
    t[2] = adc(t[2], (u64)p0, &c);
    t[3] = adc(t[3], (u64)p1, &c);
    t[4] = adc(t[4], (u64)p2, &c);
    t[5] = adc(t[5], (u64)p3, &c);
    t[6] = adc(t[6], (u64)p4, &c);
    t[7] = adc(t[7], (u64)p5, &c);
    low = c;
    c = 0;
    t[3] = adc(t[3], (u64)(p0 >> 64), &c);
    t[4] = adc(t[4], (u64)(p1 >> 64), &c);
    t[5] = adc(t[5], (u64)(p2 >> 64), &c);
    t[6] = adc(t[6], (u64)(p3 >> 64), &c);
    t[7] = adc(t[7], (u64)(p4 >> 64), &c);
    t[8] = adc(t[8], (u64)(p5 >> 64), &c);
    high = c;
    c = 0;
    t[8] = adc(t[8], low + carry, &c);
    carry = high + c;

    f = t[3] * m0inv;
    p0 = (u128)m->l[0] * f;
    p1 = (u128)m->l[1] * f;
    p2 = (u128)m->l[2] * f;
    p3 = (u128)m->l[3] * f;
    p4 = (u128)m->l[4] * f;
    p5 = (u128)m->l[5] * f;
    c = 0;
    t[3] = adc(t[3], (u64)p0, &c);
    t[4] = adc(t[4], (u64)p1, &c);
    t[5] = adc(t[5], (u64)p2, &c);
    t[6] = adc(t[6], (u64)p3, &c);
    t[7] = adc(t[7], (u64)p4, &c);
    t[8] = adc(t[8], (u64)p5, &c);
    low = c;
    c = 0;
    t[4] = adc(t[4], (u64)(p0 >> 64), &c);
    t[5] = adc(t[5], (u64)(p1 >> 64), &c);
    t[6] = adc(t[6], (u64)(p2 >> 64), &c);
    t[7] = adc(t[7], (u64)(p3 >> 64), &c);
    t[8] = adc(t[8], (u64)(p4 >> 64), &c);
    t[9] = adc(t[9], (u64)(p5 >> 64), &c);
    high = c;
    c = 0;
    t[9] = adc(t[9], low + carry, &c);
    carry = high + c;

    f = t[4] * m0inv;
    p0 = (u128)m->l[0] * f;
    p1 = (u128)m->l[1] * f;
    p2 = (u128)m->l[2] * f;
    p3 = (u128)m->l[3] * f;
    p4 = (u128)m->l[4] * f;
    p5 = (u128)m->l[5] * f;
    c = 0;
    t[4] = adc(t[4], (u64)p0, &c);
    t[5] = adc(t[5], (u64)p1, &c);
    t[6] = adc(t[6], (u64)p2, &c);
    t[7] = adc(t[7], (u64)p3, &c);
    t[8] = adc(t[8], (u64)p4, &c);
    t[9] = adc(t[9], (u64)p5, &c);
    low = c;
    c = 0;
    t[5] = adc(t[5], (u64)(p0 >> 64), &c);
    t[6] = adc(t[6], (u64)(p1 >> 64), &c);
    t[7] = adc(t[7], (u64)(p2 >> 64), &c);
    t[8] = adc(t[8], (u64)(p3 >> 64), &c);
    t[9] = adc(t[9], (u64)(p4 >> 64), &c);
    t[10] = adc(t[10], (u64)(p5 >> 64), &c);
    high = c;
    c = 0;
    t[10] = adc(t[10], low + carry, &c);
    carry = high + c;

    f = t[5] * m0inv;
    p0 = (u128)m->l[0] * f;
    p1 = (u128)m->l[1] * f;
    p2 = (u128)m->l[2] * f;
    p3 = (u128)m->l[3] * f;
    p4 = (u128)m->l[4] * f;
    p5 = (u128)m->l[5] * f;
    c = 0;
    t[5] = adc(t[5], (u64)p0, &c);
    t[6] = adc(t[6], (u64)p1, &c);
    t[7] = adc(t[7], (u64)p2, &c);
    t[8] = adc(t[8], (u64)p3, &c);
    t[9] = adc(t[9], (u64)p4, &c);
    t[10] = adc(t[10], (u64)p5, &c);
    low = c;
    c = 0;
    t[6] = adc(t[6], (u64)(p0 >> 64), &c);
    t[7] = adc(t[7], (u64)(p1 >> 64), &c);
    t[8] = adc(t[8], (u64)(p2 >> 64), &c);
    t[9] = adc(t[9], (u64)(p3 >> 64), &c);
    t[10] = adc(t[10], (u64)(p4 >> 64), &c);
    t[11] = adc(t[11], (u64)(p5 >> 64), &c);
    high = c;
    c = 0;
    t[11] = adc(t[11], low + carry, &c);
    carry = high + c;
    reduce_finish(r, t, carry, m);
}

static void mont_mul(fe *r, const fe *a, const fe *b, const fe *m, u64 m0inv)
{
    u64 t[2 * LIMBS];

    fe_product(t, a, b);
    reduce_any(r, t, m, m0inv);
}

static void mod_add(fe *r, const fe *a, const fe *b, const fe *m)
{
    u64 s[LIMBS];
    u64 d[LIMBS];
    u64 carry = 0;
    u64 borrow = 0;
    u64 take;

    for (int i = 0; i < LIMBS; i++) {
        s[i] = adc(a->l[i], b->l[i], &carry);
    }
    for (int i = 0; i < LIMBS; i++) {
        d[i] = sbb(s[i], m->l[i], &borrow);
    }
    take = mask_nonzero(carry | (borrow ^ 1));
    for (int i = 0; i < LIMBS; i++) {
        r->l[i] = (d[i] & take) | (s[i] & ~take);
    }
}

static void mod_sub(fe *r, const fe *a, const fe *b, const fe *m)
{
    u64 d[LIMBS];
    u64 borrow = 0;
    u64 carry = 0;
    u64 mask;

    for (int i = 0; i < LIMBS; i++) {
        d[i] = sbb(a->l[i], b->l[i], &borrow);
    }
    mask = (u64)0 - borrow;
    for (int i = 0; i < LIMBS; i++) {
        r->l[i] = adc(d[i], m->l[i] & mask, &carry);
    }
}

int ccp384_field_matches(const uint64_t a[6], const uint64_t b[6])
{
    static const struct {
        const fe *m;
        u64 m0inv;
    } fields[2] = {{&p_mod, P_M0INV}, {&n_mod, N_M0INV}};
    u64 diff = 0;

    for (int f = 0; f < 2; f++) {
        const fe *m = fields[f].m;
        fe x, y, want, got;

        for (int i = 0; i < LIMBS; i++) {
            x.l[i] = a[i];
            y.l[i] = b[i];
        }
        mod_sub_ref(&x, &x, m, m);
        mod_sub_ref(&y, &y, m, m);
        mont_mul_ref(&want, &x, &y, m, fields[f].m0inv);
        mont_mul(&got, &x, &y, m, fields[f].m0inv);
        for (int i = 0; i < LIMBS; i++) {
            diff |= want.l[i] ^ got.l[i];
        }
        mont_mul_ref(&want, &x, &x, m, fields[f].m0inv);
        mont_mul(&got, &x, &x, m, fields[f].m0inv);
        for (int i = 0; i < LIMBS; i++) {
            diff |= want.l[i] ^ got.l[i];
        }
        mod_add_ref(&want, &x, &y, m);
        mod_add(&got, &x, &y, m);
        for (int i = 0; i < LIMBS; i++) {
            diff |= want.l[i] ^ got.l[i];
        }
        mod_sub_ref(&want, &x, &y, m);
        mod_sub(&got, &x, &y, m);
        for (int i = 0; i < LIMBS; i++) {
            diff |= want.l[i] ^ got.l[i];
        }
    }
    return diff == 0;
}

/* r = a^e in the Montgomery domain. The exponent is a public constant. */
static void mod_pow(fe *r, const fe *a, const fe *e, const fe *m, u64 m0inv)
{
    fe table[16], acc;

    fe_copy(&table[0], a);
    fe_copy(&table[1], a);
    for (int i = 2; i < 16; i++) {
        mont_mul(&table[i], &table[i - 1], a, m, m0inv);
    }

    fe_copy(&acc, &table[(e->l[LIMBS - 1] >> 60) & 15]);
    for (int i = 384 / 4 - 2; i >= 0; i--) {
        const u64 digit = (e->l[i >> 4] >> (4 * (i & 15))) & 15;

        for (int j = 0; j < 4; j++) {
            mont_mul(&acc, &acc, &acc, m, m0inv);
        }
        if (digit != 0) {
            mont_mul(&acc, &acc, &table[digit], m, m0inv);
        }
    }
    fe_copy(r, &acc);
    cc_clear(sizeof(table), table);
    cc_clear(sizeof(acc), &acc);
}

static void fe_mul(fe *r, const fe *a, const fe *b)
{
    mont_mul(r, a, b, &p_mod, P_M0INV);
}

static void fe_sqr(fe *r, const fe *a)
{
    mont_mul(r, a, a, &p_mod, P_M0INV);
}

static void fe_add(fe *r, const fe *a, const fe *b)
{
    mod_add(r, a, b, &p_mod);
}

static void fe_sub(fe *r, const fe *a, const fe *b)
{
    mod_sub(r, a, b, &p_mod);
}

static void fe_double(fe *r, const fe *a)
{
    mod_add(r, a, a, &p_mod);
}

static void fe_triple(fe *r, const fe *a)
{
    fe d;

    fe_double(&d, a);
    mod_add(r, &d, a, &p_mod);
}

static void fe_to_mont(fe *r, const fe *a)
{
    mont_mul(r, a, &rr_p, &p_mod, P_M0INV);
}

static void fe_from_mont(fe *r, const fe *a)
{
    static const fe one = {{1}};

    mont_mul(r, a, &one, &p_mod, P_M0INV);
}

static void fe_inv(fe *r, const fe *a)
{
    mod_pow(r, a, &p_minus_2, &p_mod, P_M0INV);
}

static void sc_mul(fe *r, const fe *a, const fe *b)
{
    mont_mul(r, a, b, &n_mod, N_M0INV);
}

static void sc_add(fe *r, const fe *a, const fe *b)
{
    mod_add(r, a, b, &n_mod);
}

static void sc_to_mont(fe *r, const fe *a)
{
    mont_mul(r, a, &rr_n, &n_mod, N_M0INV);
}

static void sc_from_mont(fe *r, const fe *a)
{
    static const fe one = {{1}};

    mont_mul(r, a, &one, &n_mod, N_M0INV);
}

/* r = a^-1 mod n for 0 < a < n, by Fermat: a^(n-2). */
static void sc_inv(fe *r, const fe *a)
{
    fe am, rm;

    sc_to_mont(&am, a);
    mod_pow(&rm, &am, &n_minus_2, &n_mod, N_M0INV);
    sc_from_mont(r, &rm);
    cc_clear(sizeof(am), &am);
    cc_clear(sizeof(rm), &rm);
}

/* 1 when a >= b. */
static int limbs_ge(const fe *a, const fe *b)
{
    u64 borrow = 0;

    for (int i = 0; i < LIMBS; i++) {
        u128 t = (u128)a->l[i] - b->l[i] - borrow;

        borrow = (u64)((t >> 64) & 1);
    }
    return (int)(borrow ^ 1);
}

/* Big-endian nbytes in, little-endian limbs out; nbytes <= LIMBS * 8. */
static void bytes_to_fe(fe *r, const unsigned char *in, size_t nbytes)
{
    memset(r, 0, sizeof(*r));
    for (size_t i = 0; i < nbytes; i++) {
        size_t pos = nbytes - 1 - i;

        r->l[pos / 8] |= (u64)in[i] << ((pos % 8) * 8);
    }
}

/* Big-endian nbytes out; nbytes <= LIMBS * 8. */
static void fe_to_bytes(unsigned char *out, size_t nbytes, const fe *a)
{
    for (size_t i = 0; i < nbytes; i++) {
        size_t pos = nbytes - 1 - i;

        out[i] = (unsigned char)(a->l[pos / 8] >> ((pos % 8) * 8));
    }
}

/* Jacobian point: (X : Y : Z) is (X/Z^2, Y/Z^3), and Z = 0 is infinity. */
typedef struct {
    fe x, y, z;
} pj;

static void pj_set_infinity(pj *r)
{
    memset(r, 0, sizeof(*r));
}

static int pj_is_infinity(const pj *a)
{
    return (int)fe_is_zero(&a->z);
}

static void pj_mont_one(fe *r)
{
    static const fe one = {{1}};

    fe_to_mont(r, &one);
}

/* Doubling for a = -3: delta = Z^2, gamma = Y^2, beta = X gamma,
 * alpha = 3 (X - delta)(X + delta). */
static void pj_double(pj *r, const pj *a)
{
    fe delta, gamma, beta, alpha, t, u, x3, y3, z3, b2, b4, b8, g2, g4;

    fe_sqr(&delta, &a->z);
    fe_sqr(&gamma, &a->y);
    fe_mul(&beta, &a->x, &gamma);
    fe_sub(&t, &a->x, &delta);
    fe_add(&u, &a->x, &delta);
    fe_mul(&alpha, &t, &u);
    fe_triple(&alpha, &alpha);

    fe_double(&b2, &beta);
    fe_double(&b4, &b2);
    fe_double(&b8, &b4);
    fe_sqr(&x3, &alpha);
    fe_sub(&x3, &x3, &b8);

    fe_add(&t, &a->y, &a->z);
    fe_sqr(&z3, &t);
    fe_sub(&z3, &z3, &gamma);
    fe_sub(&z3, &z3, &delta);

    fe_sqr(&g2, &gamma);
    fe_double(&g4, &g2);
    fe_double(&g4, &g4);
    fe_double(&g4, &g4);
    fe_sub(&t, &b4, &x3);
    fe_mul(&t, &alpha, &t);
    fe_sub(&y3, &t, &g4);

    fe_copy(&r->x, &x3);
    fe_copy(&r->y, &y3);
    fe_copy(&r->z, &z3);
}

/* General addition (add-2007-bl), correct when P != Q and when P = -Q. */
static void pj_add_general(pj *r, const pj *a, const pj *b)
{
    fe z1z1, z2z2, u1, u2, s1, s2, h, i, j, rr, v, t, x3, y3, z3;

    fe_sqr(&z1z1, &a->z);
    fe_sqr(&z2z2, &b->z);
    fe_mul(&u1, &a->x, &z2z2);
    fe_mul(&u2, &b->x, &z1z1);
    fe_mul(&s1, &a->y, &b->z);
    fe_mul(&s1, &s1, &z2z2);
    fe_mul(&s2, &b->y, &a->z);
    fe_mul(&s2, &s2, &z1z1);

    fe_sub(&h, &u2, &u1);
    fe_double(&t, &h);
    fe_sqr(&i, &t);
    fe_mul(&j, &h, &i);
    fe_sub(&rr, &s2, &s1);
    fe_double(&rr, &rr);
    fe_mul(&v, &u1, &i);

    fe_sqr(&x3, &rr);
    fe_sub(&x3, &x3, &j);
    fe_double(&t, &v);
    fe_sub(&x3, &x3, &t);

    fe_sub(&t, &v, &x3);
    fe_mul(&t, &rr, &t);
    fe_mul(&s1, &s1, &j);
    fe_double(&s1, &s1);
    fe_sub(&y3, &t, &s1);

    fe_add(&t, &a->z, &b->z);
    fe_sqr(&z3, &t);
    fe_sub(&z3, &z3, &z1z1);
    fe_sub(&z3, &z3, &z2z2);
    fe_mul(&z3, &z3, &h);

    fe_copy(&r->x, &x3);
    fe_copy(&r->y, &y3);
    fe_copy(&r->z, &z3);
}

/* 1 when a and b are the same affine point. */
static u64 pj_equal(const pj *a, const pj *b)
{
    fe z1z1, z2z2, u1, u2, s1, s2, t;
    u64 eq;

    fe_sqr(&z1z1, &a->z);
    fe_sqr(&z2z2, &b->z);
    fe_mul(&u1, &a->x, &z2z2);
    fe_mul(&u2, &b->x, &z1z1);
    fe_mul(&s1, &a->y, &b->z);
    fe_mul(&s1, &s1, &z2z2);
    fe_mul(&s2, &b->y, &a->z);
    fe_mul(&s2, &s2, &z1z1);

    fe_sub(&t, &u1, &u2);
    eq = mask_zero(&t);
    fe_sub(&t, &s1, &s2);
    eq &= mask_zero(&t);
    return eq;
}

/*
 * r = a + b with every exceptional case handled by selection: the general
 * addition wins when the points differ, the doubling when they do not, and an
 * infinity operand hands the result to the other point.
 */
static void pj_add(pj *r, const pj *a, const pj *b)
{
    pj sum, dbl;
    u64 eq, inf_a, inf_b;

    pj_add_general(&sum, a, b);
    pj_double(&dbl, a);
    eq = pj_equal(a, b);
    inf_a = mask_zero(&a->z);
    inf_b = mask_zero(&b->z);

    fe_select(&sum.x, &dbl.x, &sum.x, eq);
    fe_select(&sum.y, &dbl.y, &sum.y, eq);
    fe_select(&sum.z, &dbl.z, &sum.z, eq);

    fe_select(&sum.x, &b->x, &sum.x, inf_a);
    fe_select(&sum.y, &b->y, &sum.y, inf_a);
    fe_select(&sum.z, &b->z, &sum.z, inf_a);

    fe_select(&sum.x, &a->x, &sum.x, inf_b);
    fe_select(&sum.y, &a->y, &sum.y, inf_b);
    fe_select(&sum.z, &a->z, &sum.z, inf_b);

    *r = sum;
}

static void pj_add_distinct(pj *r, const pj *a, const pj *b)
{
    pj sum;
    const u64 inf_a = mask_zero(&a->z);
    const u64 inf_b = mask_zero(&b->z);

    pj_add_general(&sum, a, b);
    fe_select(&sum.x, &b->x, &sum.x, inf_a);
    fe_select(&sum.y, &b->y, &sum.y, inf_a);
    fe_select(&sum.z, &b->z, &sum.z, inf_a);
    fe_select(&sum.x, &a->x, &sum.x, inf_b);
    fe_select(&sum.y, &a->y, &sum.y, inf_b);
    fe_select(&sum.z, &a->z, &sum.z, inf_b);
    *r = sum;
}

#define P384_WINDOW 5
#define P384_TABLE 17
#define P384_WINDOWS 77

static void p384_mul(pj *r, const fe *scalar, const pj *p)
{
    pj table[P384_TABLE], acc, pick;
    fe k, zero, neg;

    mod_sub(&k, scalar, &n_mod, &n_mod);
    memset(&zero, 0, sizeof(zero));
    pj_set_infinity(&table[0]);
    table[1] = *p;
    for (int i = 2; i < P384_TABLE - 1; i += 2) {
        pj_double(&table[i], &table[i / 2]);
        pj_add_distinct(&table[i + 1], &table[i], p);
    }
    pj_double(&table[P384_TABLE - 1], &table[(P384_TABLE - 1) / 2]);

    pj_set_infinity(&acc);
    for (int i = P384_WINDOWS - 1; i >= 0; i--) {
        const int pos = P384_WINDOW * i - 1;
        u64 bits, sign, digit;

        if (pos < 0) {
            bits = k.l[0] << 1;
        }
        else {
            const unsigned word = (unsigned)pos / 64;
            const unsigned shift = (unsigned)pos % 64;

            bits = k.l[word] >> shift;
            if (shift > 58 && word + 1 < LIMBS) {
                bits |= k.l[word + 1] << (64 - shift);
            }
        }
        bits &= 63;
        sign = (u64)0 - (bits >> 5);
        digit = ((63 - bits) & sign) | (bits & ~sign);
        digit = (digit + 1) >> 1;

        if (i != P384_WINDOWS - 1) {
            for (int j = 0; j < P384_WINDOW; j++) {
                pj_double(&acc, &acc);
            }
        }
        memset(&pick, 0, sizeof(pick));
        for (u64 e = 0; e < P384_TABLE; e++) {
            const u64 mask = (u64)0 - (((e ^ digit) - 1) >> 63);

            for (int w = 0; w < LIMBS; w++) {
                pick.x.l[w] |= table[e].x.l[w] & mask;
                pick.y.l[w] |= table[e].y.l[w] & mask;
                pick.z.l[w] |= table[e].z.l[w] & mask;
            }
        }
        fe_sub(&neg, &zero, &pick.y);
        fe_select(&pick.y, &neg, &pick.y, sign);
        if (i == 0) {
            pj_add(&acc, &acc, &pick);
        }
        else {
            pj_add_distinct(&acc, &acc, &pick);
        }
    }

    *r = acc;
    cc_clear(sizeof(k), &k);
    cc_clear(sizeof(table), table);
    cc_clear(sizeof(acc), &acc);
    cc_clear(sizeof(pick), &pick);
    cc_clear(sizeof(neg), &neg);
}

static void pj_add_affine(pj *r, const pj *a, const fe *x2, const fe *y2, u64 skip)
{
    fe z1z1, u2, s2, h, hh, i, j, rr, v, t, x3, y3, z3, one;
    const u64 inf_a = mask_zero(&a->z);

    fe_sqr(&z1z1, &a->z);
    fe_mul(&u2, x2, &z1z1);
    fe_mul(&s2, y2, &a->z);
    fe_mul(&s2, &s2, &z1z1);

    fe_sub(&h, &u2, &a->x);
    fe_sqr(&hh, &h);
    fe_double(&i, &hh);
    fe_double(&i, &i);
    fe_mul(&j, &h, &i);
    fe_sub(&rr, &s2, &a->y);
    fe_double(&rr, &rr);
    fe_mul(&v, &a->x, &i);

    fe_sqr(&x3, &rr);
    fe_sub(&x3, &x3, &j);
    fe_double(&t, &v);
    fe_sub(&x3, &x3, &t);

    fe_sub(&t, &v, &x3);
    fe_mul(&t, &rr, &t);
    fe_mul(&y3, &a->y, &j);
    fe_double(&y3, &y3);
    fe_sub(&y3, &t, &y3);

    fe_add(&t, &a->z, &h);
    fe_sqr(&z3, &t);
    fe_sub(&z3, &z3, &z1z1);
    fe_sub(&z3, &z3, &hh);

    pj_mont_one(&one);
    fe_select(&x3, x2, &x3, inf_a);
    fe_select(&y3, y2, &y3, inf_a);
    fe_select(&z3, &one, &z3, inf_a);

    fe_select(&r->x, &a->x, &x3, skip);
    fe_select(&r->y, &a->y, &y3, skip);
    fe_select(&r->z, &a->z, &z3, skip);
}

static void p384_mul_base(pj *r, const fe *k)
{
    pj acc;
    fe s, x, y;

    mod_sub(&s, k, &n_mod, &n_mod);
    pj_set_infinity(&acc);
    for (int lane = CCP384_BASE_STRIDE - 1; lane >= 0; lane--) {
        if (lane != CCP384_BASE_STRIDE - 1) {
            for (int j = 0; j < 4; j++) {
                pj_double(&acc, &acc);
            }
        }
        for (int i = 0; i < CCP384_BASE_WINDOWS; i++) {
            const int nibble = CCP384_BASE_STRIDE * i + lane;
            const u64 digit = (s.l[nibble >> 4] >> (4 * (nibble & 15))) & 15;

            memset(&x, 0, sizeof(x));
            memset(&y, 0, sizeof(y));
            for (u64 e = 1; e <= CCP384_BASE_ENTRIES; e++) {
                const u64 mask = (u64)0 - (((e ^ digit) - 1) >> 63);
                const uint64_t *entry = ccp384_base_table[i][e - 1];

                for (int w = 0; w < LIMBS; w++) {
                    x.l[w] |= entry[w] & mask;
                    y.l[w] |= entry[LIMBS + w] & mask;
                }
            }
            pj_add_affine(&acc, &acc, &x, &y, (u64)0 - ((digit - 1) >> 63));
        }
    }

    *r = acc;
    cc_clear(sizeof(acc), &acc);
    cc_clear(sizeof(s), &s);
    cc_clear(sizeof(x), &x);
    cc_clear(sizeof(y), &y);
}

static void pj_base(pj *g)
{
    fe one;

    pj_mont_one(&one);
    fe_to_mont(&g->x, &gen_x);
    fe_to_mont(&g->y, &gen_y);
    fe_copy(&g->z, &one);
}

/* Affine coordinates of a finite point, in the Montgomery domain. */
static void pj_affine(fe *x, fe *y, const pj *a)
{
    fe zi, zi2, zi3;

    fe_inv(&zi, &a->z);
    fe_sqr(&zi2, &zi);
    fe_mul(&zi3, &zi2, &zi);
    fe_mul(x, &a->x, &zi2);
    fe_mul(y, &a->y, &zi3);
    cc_clear(sizeof(zi), &zi);
    cc_clear(sizeof(zi2), &zi2);
    cc_clear(sizeof(zi3), &zi3);
}

/* Decodes X || Y into a point, rejecting a coordinate >= p or an off-curve pair. */
static int pub_decode(pj *q, const unsigned char pub[CCP384_PUBKEY_BYTES])
{
    fe x, y, lhs, rhs, t, u, bm;

    bytes_to_fe(&x, pub, CCP384_COORD_BYTES);
    bytes_to_fe(&y, pub + CCP384_COORD_BYTES, CCP384_COORD_BYTES);
    if (limbs_ge(&x, &p_mod) != 0 || limbs_ge(&y, &p_mod) != 0) {
        return -1;
    }

    fe_to_mont(&q->x, &x);
    fe_to_mont(&q->y, &y);
    pj_mont_one(&q->z);

    /* y^2 == x^3 - 3x + b */
    fe_sqr(&lhs, &q->y);
    fe_sqr(&t, &q->x);
    fe_mul(&rhs, &t, &q->x);
    fe_triple(&u, &q->x);
    fe_sub(&rhs, &rhs, &u);
    fe_to_mont(&bm, &curve_b);
    fe_add(&rhs, &rhs, &bm);

    fe_sub(&t, &lhs, &rhs);
    if (fe_is_zero(&t) == 0) {
        return -1;
    }
    return 0;
}

/*
 * h mod n for a 48-byte big-endian hash: h < 2^384 < 2n, so one
 * conditional subtraction reduces it.
 */
static void hash_to_scalar(fe *r, const unsigned char h[CCP384_HASH_BYTES])
{
    fe t;

    bytes_to_fe(&t, h, CCP384_HASH_BYTES);
    mod_sub(r, &t, &n_mod, &n_mod);
}

static void hmac_hash(unsigned char *out, const unsigned char *key, size_t key_len,
                      const unsigned char *data, size_t data_len)
{
    const struct ccdigest_info *di = ccsha384_di();

    cchmac(di, key_len, key, data_len, data, out);
}

/*
 * RFC 6979 section 3.2: the deterministic nonce for key d and hash h. The
 * digest is 48 bytes and qlen is 384 bits, so T is accumulated until it
 * holds qlen bits and bits2int keeps the leftmost qlen of them.
 */
static void rfc6979_nonce(fe *k, const fe *d, const fe *h)
{
    unsigned char v[48], kk[48], buf[48 + 1 + 2 * CCP384_SCALAR_BYTES];
    unsigned char t[2 * 48 + 1];
    unsigned char dx[CCP384_SCALAR_BYTES], hx[CCP384_SCALAR_BYTES];

    fe_to_bytes(dx, CCP384_SCALAR_BYTES, d);
    fe_to_bytes(hx, CCP384_SCALAR_BYTES, h);

    memset(v, 0x01, sizeof(v));
    memset(kk, 0x00, sizeof(kk));

    for (int round = 0; round < 2; round++) {
        size_t n = 0;

        memcpy(buf + n, v, 48);
        n += 48;
        buf[n] = (unsigned char)(round == 0 ? 0x00 : 0x01);
        n += 1;
        memcpy(buf + n, dx, CCP384_SCALAR_BYTES);
        n += CCP384_SCALAR_BYTES;
        memcpy(buf + n, hx, CCP384_SCALAR_BYTES);
        n += CCP384_SCALAR_BYTES;

        hmac_hash(kk, kk, sizeof(kk), buf, n);
        hmac_hash(v, kk, sizeof(kk), v, sizeof(v));
    }

    for (int tries = 0; tries < 64; tries++) {
        size_t tlen = 0;
        size_t shift;

        memset(t, 0, sizeof(t));
        while (tlen < 384) {
            hmac_hash(v, kk, sizeof(kk), v, sizeof(v));
            memcpy(t + tlen / 8, v, 48);
            tlen += 48 * 8;
        }

        /* k = bits2int(T): the leftmost 384 bits, as a scalar-sized integer. */
        shift = tlen - 384;
        memset(hx, 0, sizeof(hx));
        for (size_t b = 0; b < 384; b++) {
            size_t p = shift + b;
            unsigned char bit = (unsigned char)((t[(tlen / 8 - 1) - p / 8] >> (p % 8)) & 1);

            hx[CCP384_SCALAR_BYTES - 1 - b / 8] |= (unsigned char)(bit << (b % 8));
        }

        bytes_to_fe(k, hx, CCP384_SCALAR_BYTES);
        if (fe_is_zero(k) == 0 && limbs_ge(k, &n_mod) == 0) {
            break;
        }
        buf[0] = 0x00;
        memcpy(buf + 1, v, 48);
        hmac_hash(kk, kk, sizeof(kk), buf, 48 + 1);
        hmac_hash(v, kk, sizeof(kk), v, sizeof(v));
    }

    cc_clear(sizeof(v), v);
    cc_clear(sizeof(kk), kk);
    cc_clear(sizeof(buf), buf);
    cc_clear(sizeof(t), t);
    cc_clear(sizeof(dx), dx);
    cc_clear(sizeof(hx), hx);
}

int ccp384_base_matches(const unsigned char scalar[CCP384_SCALAR_BYTES])
{
    pj g, fixed, general;
    fe k, x1, y1, x2, y2;
    u64 diff = 0;

    bytes_to_fe(&k, scalar, CCP384_SCALAR_BYTES);
    pj_base(&g);
    p384_mul_base(&fixed, &k);
    p384_mul(&general, &k, &g);
    if (pj_is_infinity(&fixed) != 0 || pj_is_infinity(&general) != 0) {
        return pj_is_infinity(&fixed) == pj_is_infinity(&general);
    }
    pj_affine(&x1, &y1, &fixed);
    pj_affine(&x2, &y2, &general);
    for (int i = 0; i < LIMBS; i++) {
        diff |= (x1.l[i] ^ x2.l[i]) | (y1.l[i] ^ y2.l[i]);
    }
    return diff == 0;
}

int ccp384_keygen(unsigned char pub[CCP384_PUBKEY_BYTES], unsigned char priv[CCP384_KEY_BYTES],
                  const unsigned char random[CCP384_KEY_BYTES])
{
    fe d, x, y;
    pj q;

    if (pub == NULL || priv == NULL || random == NULL) {
        return -1;
    }

    /*
     * The input is exactly 48 bytes, up to 1 times n, so a fixed
     * number of conditional subtractions reduces it without a data-dependent
     * loop count.
     */
    bytes_to_fe(&d, random, CCP384_SCALAR_BYTES);
    for (int i = 0; i < 1; i++) {
        mod_sub(&d, &d, &n_mod, &n_mod);
    }
    if (fe_is_zero(&d) != 0) {
        d.l[0] = 1;
    }

    p384_mul_base(&q, &d);
    if (pj_is_infinity(&q) != 0) {
        return -1;
    }

    pj_affine(&x, &y, &q);
    fe_from_mont(&x, &x);
    fe_from_mont(&y, &y);
    fe_to_bytes(priv, CCP384_SCALAR_BYTES, &d);
    fe_to_bytes(pub, CCP384_COORD_BYTES, &x);
    fe_to_bytes(pub + CCP384_COORD_BYTES, CCP384_COORD_BYTES, &y);

    cc_clear(sizeof(d), &d);
    return 0;
}

int ccp384_ecdh(unsigned char out[CCP384_COORD_BYTES], const unsigned char pub[CCP384_PUBKEY_BYTES],
                const unsigned char priv[CCP384_KEY_BYTES])
{
    fe d, x, y;
    pj q, r;
    int rc = -1;

    if (out == NULL || pub == NULL || priv == NULL) {
        return -1;
    }

    bytes_to_fe(&d, priv, CCP384_SCALAR_BYTES);
    if (fe_is_zero(&d) != 0 || limbs_ge(&d, &n_mod) != 0) {
        goto out;
    }
    if (pub_decode(&q, pub) != 0) {
        goto out;
    }

    p384_mul(&r, &d, &q);
    if (pj_is_infinity(&r) != 0) {
        goto out;
    }

    pj_affine(&x, &y, &r);
    fe_from_mont(&x, &x);
    fe_to_bytes(out, CCP384_COORD_BYTES, &x);
    rc = 0;

out:
    cc_clear(sizeof(d), &d);
    cc_clear(sizeof(x), &x);
    cc_clear(sizeof(y), &y);
    cc_clear(sizeof(r), &r);
    return rc;
}

int ccp384_ecdsa_sign(unsigned char r[CCP384_SCALAR_BYTES], unsigned char s[CCP384_SCALAR_BYTES],
                      const unsigned char msg_hash[CCP384_HASH_BYTES],
                      const unsigned char priv[CCP384_KEY_BYTES])
{
    fe d, h, k, rp, sp, t, kinv, dm, hm, rm, tm, x, y;
    pj R;
    int rc = -1;

    if (r == NULL || s == NULL || msg_hash == NULL || priv == NULL) {
        return -1;
    }

    bytes_to_fe(&d, priv, CCP384_SCALAR_BYTES);
    if (fe_is_zero(&d) != 0 || limbs_ge(&d, &n_mod) != 0) {
        goto out;
    }
    hash_to_scalar(&h, msg_hash);
    rfc6979_nonce(&k, &d, &h);

    p384_mul_base(&R, &k);
    if (pj_is_infinity(&R) != 0) {
        goto out;
    }

    pj_affine(&x, &y, &R);
    fe_from_mont(&x, &x);
    mod_sub(&rp, &x, &n_mod, &n_mod);
    if (fe_is_zero(&rp) != 0) {
        goto out;
    }

    /* s = k^-1 (h + r d) mod n, all of it in the Montgomery domain. */
    sc_to_mont(&dm, &d);
    sc_to_mont(&hm, &h);
    sc_to_mont(&rm, &rp);
    sc_to_mont(&tm, &k);

    sc_mul(&t, &rm, &dm);
    sc_add(&t, &t, &hm);
    mod_pow(&kinv, &tm, &n_minus_2, &n_mod, N_M0INV);
    sc_mul(&sp, &kinv, &t);
    sc_from_mont(&sp, &sp);
    if (fe_is_zero(&sp) != 0) {
        goto out;
    }

    fe_to_bytes(r, CCP384_SCALAR_BYTES, &rp);
    fe_to_bytes(s, CCP384_SCALAR_BYTES, &sp);
    rc = 0;

out:
    cc_clear(sizeof(d), &d);
    cc_clear(sizeof(k), &k);
    cc_clear(sizeof(kinv), &kinv);
    cc_clear(sizeof(dm), &dm);
    cc_clear(sizeof(hm), &hm);
    cc_clear(sizeof(rm), &rm);
    cc_clear(sizeof(tm), &tm);
    cc_clear(sizeof(t), &t);
    cc_clear(sizeof(x), &x);
    cc_clear(sizeof(y), &y);
    cc_clear(sizeof(R), &R);
    return rc;
}

int ccp384_ecdsa_verify(const unsigned char r[CCP384_SCALAR_BYTES],
                        const unsigned char s[CCP384_SCALAR_BYTES],
                        const unsigned char msg_hash[CCP384_HASH_BYTES],
                        const unsigned char pub[CCP384_PUBKEY_BYTES])
{
    fe rp, sp, h, w, u1m, u2m, u1, u2, x, y, hm, wm, t;
    pj q, a, b, sum;

    if (r == NULL || s == NULL || msg_hash == NULL || pub == NULL) {
        return -1;
    }

    bytes_to_fe(&rp, r, CCP384_SCALAR_BYTES);
    bytes_to_fe(&sp, s, CCP384_SCALAR_BYTES);
    if (fe_is_zero(&rp) != 0 || limbs_ge(&rp, &n_mod) != 0) {
        return -1;
    }
    if (fe_is_zero(&sp) != 0 || limbs_ge(&sp, &n_mod) != 0) {
        return -1;
    }
    if (pub_decode(&q, pub) != 0) {
        return -1;
    }
    hash_to_scalar(&h, msg_hash);

    sc_inv(&w, &sp);
    sc_to_mont(&hm, &h);
    sc_to_mont(&wm, &w);
    sc_mul(&u1m, &hm, &wm);
    sc_from_mont(&u1, &u1m);
    sc_to_mont(&t, &rp);
    sc_mul(&u2m, &t, &wm);
    sc_from_mont(&u2, &u2m);

    p384_mul_base(&a, &u1);
    p384_mul(&b, &u2, &q);
    pj_add(&sum, &a, &b);
    if (pj_is_infinity(&sum) != 0) {
        return -1;
    }

    pj_affine(&x, &y, &sum);
    fe_from_mont(&x, &x);
    mod_sub(&x, &x, &n_mod, &n_mod);

    fe_sub(&t, &x, &rp);
    return (fe_is_zero(&t) != 0) ? 0 : -1;
}
