/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NIST P-521 (secp521r1): ECDH and ECDSA with an RFC 6979 nonce, against
 * the contract in <corecrypto/ccp384.h>.
 *
 * Field elements are nine 58-bit limbs, little-endian, reduced with
 * 2^521 = 1; scalars are nine 64-bit limbs in Montgomery form for the group
 * order n. Products and reductions are fixed carry chains, so a field or
 * scalar multiply runs the same instructions whatever its operands hold. The
 * scalar multiply walks signed 5-bit windows (a stored table for the base
 * point) with a masked table lookup, and the group law resolves its exceptional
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

#include "p521_priv.h"

typedef uint64_t u64;
typedef unsigned __int128 u128;

#define LIMBS 9

typedef struct {
    u64 l[LIMBS];
} fe;

static const fe p_mod = {{
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
    0x00000000000001FFULL,
}};

static const fe n_mod = {{
    0xBB6FB71E91386409ULL,
    0x3BB5C9B8899C47AEULL,
    0x7FCC0148F709A5D0ULL,
    0x51868783BF2F966BULL,
    0xFFFFFFFFFFFFFFFAULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
    0x00000000000001FFULL,
}};

static const fe curve_b = {{
    0xEF451FD46B503F00ULL,
    0x3573DF883D2C34F1ULL,
    0x1652C0BD3BB1BF07ULL,
    0x56193951EC7E937BULL,
    0xB8B489918EF109E1ULL,
    0xA2DA725B99B315F3ULL,
    0x929A21A0B68540EEULL,
    0x953EB9618E1C9A1FULL,
    0x0000000000000051ULL,
}};

static const fe gen_x = {{
    0xF97E7E31C2E5BD66ULL,
    0x3348B3C1856A429BULL,
    0xFE1DC127A2FFA8DEULL,
    0xA14B5E77EFE75928ULL,
    0xF828AF606B4D3DBAULL,
    0x9C648139053FB521ULL,
    0x9E3ECB662395B442ULL,
    0x858E06B70404E9CDULL,
    0x00000000000000C6ULL,
}};

static const fe gen_y = {{
    0x88BE94769FD16650ULL,
    0x353C7086A272C240ULL,
    0xC550B9013FAD0761ULL,
    0x97EE72995EF42640ULL,
    0x17AFBD17273E662CULL,
    0x98F54449579B4468ULL,
    0x5C8A5FB42C7D1BD9ULL,
    0x39296A789A3BC004ULL,
    0x0000000000000118ULL,
}};

/* R^2 mod m with R = 2^576, the constant that converts into Montgomery form. */
static const fe rr_p = {{
    0x0000000000000000ULL,
    0x0000400000000000ULL,
    0x0000000000000000ULL,
    0x0000000000000000ULL,
    0x0000000000000000ULL,
    0x0000000000000000ULL,
    0x0000000000000000ULL,
    0x0000000000000000ULL,
    0x0000000000000000ULL,
}};

static const fe rr_n = {{
    0x137CD04DCF15DD04ULL,
    0xF707BADCE5547EA3ULL,
    0x12A78D38794573FFULL,
    0xD3721EF557F75E06ULL,
    0xDD6E23D82E49C7DBULL,
    0xCFF3D142B7756E3EULL,
    0x5BCC6D61A8E567BCULL,
    0x2D8E03D1492D0D45ULL,
    0x000000000000003DULL,
}};

/* n - 2: the exponent of the scalar inversion (n is prime). */
static const fe n_minus_2 = {{
    0xBB6FB71E91386407ULL,
    0x3BB5C9B8899C47AEULL,
    0x7FCC0148F709A5D0ULL,
    0x51868783BF2F966BULL,
    0xFFFFFFFFFFFFFFFAULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFFULL,
    0x00000000000001FFULL,
}};

/* -m^-1 mod 2^64 for the CIOS reduction. */
#define P_M0INV 0x0000000000000001ULL
#define N_M0INV 0x1D2F5CCD79A995C7ULL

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
    u128 p0, p1, p2, p3, p4, p5, p6, p7, p8;

    f = b->l[0];
    p0 = (u128)a->l[0] * f;
    p1 = (u128)a->l[1] * f;
    p2 = (u128)a->l[2] * f;
    p3 = (u128)a->l[3] * f;
    p4 = (u128)a->l[4] * f;
    p5 = (u128)a->l[5] * f;
    p6 = (u128)a->l[6] * f;
    p7 = (u128)a->l[7] * f;
    p8 = (u128)a->l[8] * f;
    c = 0;
    t[0] = (u64)p0;
    t[1] = adc((u64)p1, (u64)(p0 >> 64), &c);
    t[2] = adc((u64)p2, (u64)(p1 >> 64), &c);
    t[3] = adc((u64)p3, (u64)(p2 >> 64), &c);
    t[4] = adc((u64)p4, (u64)(p3 >> 64), &c);
    t[5] = adc((u64)p5, (u64)(p4 >> 64), &c);
    t[6] = adc((u64)p6, (u64)(p5 >> 64), &c);
    t[7] = adc((u64)p7, (u64)(p6 >> 64), &c);
    t[8] = adc((u64)p8, (u64)(p7 >> 64), &c);
    t[9] = (u64)(p8 >> 64) + c;

    f = b->l[1];
    p0 = (u128)a->l[0] * f;
    p1 = (u128)a->l[1] * f;
    p2 = (u128)a->l[2] * f;
    p3 = (u128)a->l[3] * f;
    p4 = (u128)a->l[4] * f;
    p5 = (u128)a->l[5] * f;
    p6 = (u128)a->l[6] * f;
    p7 = (u128)a->l[7] * f;
    p8 = (u128)a->l[8] * f;
    c = 0;
    t[1] = adc(t[1], (u64)p0, &c);
    t[2] = adc(t[2], (u64)p1, &c);
    t[3] = adc(t[3], (u64)p2, &c);
    t[4] = adc(t[4], (u64)p3, &c);
    t[5] = adc(t[5], (u64)p4, &c);
    t[6] = adc(t[6], (u64)p5, &c);
    t[7] = adc(t[7], (u64)p6, &c);
    t[8] = adc(t[8], (u64)p7, &c);
    t[9] = adc(t[9], (u64)p8, &c);
    t[10] = c;
    c = 0;
    t[2] = adc(t[2], (u64)(p0 >> 64), &c);
    t[3] = adc(t[3], (u64)(p1 >> 64), &c);
    t[4] = adc(t[4], (u64)(p2 >> 64), &c);
    t[5] = adc(t[5], (u64)(p3 >> 64), &c);
    t[6] = adc(t[6], (u64)(p4 >> 64), &c);
    t[7] = adc(t[7], (u64)(p5 >> 64), &c);
    t[8] = adc(t[8], (u64)(p6 >> 64), &c);
    t[9] = adc(t[9], (u64)(p7 >> 64), &c);
    t[10] = adc(t[10], (u64)(p8 >> 64), &c);

    f = b->l[2];
    p0 = (u128)a->l[0] * f;
    p1 = (u128)a->l[1] * f;
    p2 = (u128)a->l[2] * f;
    p3 = (u128)a->l[3] * f;
    p4 = (u128)a->l[4] * f;
    p5 = (u128)a->l[5] * f;
    p6 = (u128)a->l[6] * f;
    p7 = (u128)a->l[7] * f;
    p8 = (u128)a->l[8] * f;
    c = 0;
    t[2] = adc(t[2], (u64)p0, &c);
    t[3] = adc(t[3], (u64)p1, &c);
    t[4] = adc(t[4], (u64)p2, &c);
    t[5] = adc(t[5], (u64)p3, &c);
    t[6] = adc(t[6], (u64)p4, &c);
    t[7] = adc(t[7], (u64)p5, &c);
    t[8] = adc(t[8], (u64)p6, &c);
    t[9] = adc(t[9], (u64)p7, &c);
    t[10] = adc(t[10], (u64)p8, &c);
    t[11] = c;
    c = 0;
    t[3] = adc(t[3], (u64)(p0 >> 64), &c);
    t[4] = adc(t[4], (u64)(p1 >> 64), &c);
    t[5] = adc(t[5], (u64)(p2 >> 64), &c);
    t[6] = adc(t[6], (u64)(p3 >> 64), &c);
    t[7] = adc(t[7], (u64)(p4 >> 64), &c);
    t[8] = adc(t[8], (u64)(p5 >> 64), &c);
    t[9] = adc(t[9], (u64)(p6 >> 64), &c);
    t[10] = adc(t[10], (u64)(p7 >> 64), &c);
    t[11] = adc(t[11], (u64)(p8 >> 64), &c);

    f = b->l[3];
    p0 = (u128)a->l[0] * f;
    p1 = (u128)a->l[1] * f;
    p2 = (u128)a->l[2] * f;
    p3 = (u128)a->l[3] * f;
    p4 = (u128)a->l[4] * f;
    p5 = (u128)a->l[5] * f;
    p6 = (u128)a->l[6] * f;
    p7 = (u128)a->l[7] * f;
    p8 = (u128)a->l[8] * f;
    c = 0;
    t[3] = adc(t[3], (u64)p0, &c);
    t[4] = adc(t[4], (u64)p1, &c);
    t[5] = adc(t[5], (u64)p2, &c);
    t[6] = adc(t[6], (u64)p3, &c);
    t[7] = adc(t[7], (u64)p4, &c);
    t[8] = adc(t[8], (u64)p5, &c);
    t[9] = adc(t[9], (u64)p6, &c);
    t[10] = adc(t[10], (u64)p7, &c);
    t[11] = adc(t[11], (u64)p8, &c);
    t[12] = c;
    c = 0;
    t[4] = adc(t[4], (u64)(p0 >> 64), &c);
    t[5] = adc(t[5], (u64)(p1 >> 64), &c);
    t[6] = adc(t[6], (u64)(p2 >> 64), &c);
    t[7] = adc(t[7], (u64)(p3 >> 64), &c);
    t[8] = adc(t[8], (u64)(p4 >> 64), &c);
    t[9] = adc(t[9], (u64)(p5 >> 64), &c);
    t[10] = adc(t[10], (u64)(p6 >> 64), &c);
    t[11] = adc(t[11], (u64)(p7 >> 64), &c);
    t[12] = adc(t[12], (u64)(p8 >> 64), &c);

    f = b->l[4];
    p0 = (u128)a->l[0] * f;
    p1 = (u128)a->l[1] * f;
    p2 = (u128)a->l[2] * f;
    p3 = (u128)a->l[3] * f;
    p4 = (u128)a->l[4] * f;
    p5 = (u128)a->l[5] * f;
    p6 = (u128)a->l[6] * f;
    p7 = (u128)a->l[7] * f;
    p8 = (u128)a->l[8] * f;
    c = 0;
    t[4] = adc(t[4], (u64)p0, &c);
    t[5] = adc(t[5], (u64)p1, &c);
    t[6] = adc(t[6], (u64)p2, &c);
    t[7] = adc(t[7], (u64)p3, &c);
    t[8] = adc(t[8], (u64)p4, &c);
    t[9] = adc(t[9], (u64)p5, &c);
    t[10] = adc(t[10], (u64)p6, &c);
    t[11] = adc(t[11], (u64)p7, &c);
    t[12] = adc(t[12], (u64)p8, &c);
    t[13] = c;
    c = 0;
    t[5] = adc(t[5], (u64)(p0 >> 64), &c);
    t[6] = adc(t[6], (u64)(p1 >> 64), &c);
    t[7] = adc(t[7], (u64)(p2 >> 64), &c);
    t[8] = adc(t[8], (u64)(p3 >> 64), &c);
    t[9] = adc(t[9], (u64)(p4 >> 64), &c);
    t[10] = adc(t[10], (u64)(p5 >> 64), &c);
    t[11] = adc(t[11], (u64)(p6 >> 64), &c);
    t[12] = adc(t[12], (u64)(p7 >> 64), &c);
    t[13] = adc(t[13], (u64)(p8 >> 64), &c);

    f = b->l[5];
    p0 = (u128)a->l[0] * f;
    p1 = (u128)a->l[1] * f;
    p2 = (u128)a->l[2] * f;
    p3 = (u128)a->l[3] * f;
    p4 = (u128)a->l[4] * f;
    p5 = (u128)a->l[5] * f;
    p6 = (u128)a->l[6] * f;
    p7 = (u128)a->l[7] * f;
    p8 = (u128)a->l[8] * f;
    c = 0;
    t[5] = adc(t[5], (u64)p0, &c);
    t[6] = adc(t[6], (u64)p1, &c);
    t[7] = adc(t[7], (u64)p2, &c);
    t[8] = adc(t[8], (u64)p3, &c);
    t[9] = adc(t[9], (u64)p4, &c);
    t[10] = adc(t[10], (u64)p5, &c);
    t[11] = adc(t[11], (u64)p6, &c);
    t[12] = adc(t[12], (u64)p7, &c);
    t[13] = adc(t[13], (u64)p8, &c);
    t[14] = c;
    c = 0;
    t[6] = adc(t[6], (u64)(p0 >> 64), &c);
    t[7] = adc(t[7], (u64)(p1 >> 64), &c);
    t[8] = adc(t[8], (u64)(p2 >> 64), &c);
    t[9] = adc(t[9], (u64)(p3 >> 64), &c);
    t[10] = adc(t[10], (u64)(p4 >> 64), &c);
    t[11] = adc(t[11], (u64)(p5 >> 64), &c);
    t[12] = adc(t[12], (u64)(p6 >> 64), &c);
    t[13] = adc(t[13], (u64)(p7 >> 64), &c);
    t[14] = adc(t[14], (u64)(p8 >> 64), &c);

    f = b->l[6];
    p0 = (u128)a->l[0] * f;
    p1 = (u128)a->l[1] * f;
    p2 = (u128)a->l[2] * f;
    p3 = (u128)a->l[3] * f;
    p4 = (u128)a->l[4] * f;
    p5 = (u128)a->l[5] * f;
    p6 = (u128)a->l[6] * f;
    p7 = (u128)a->l[7] * f;
    p8 = (u128)a->l[8] * f;
    c = 0;
    t[6] = adc(t[6], (u64)p0, &c);
    t[7] = adc(t[7], (u64)p1, &c);
    t[8] = adc(t[8], (u64)p2, &c);
    t[9] = adc(t[9], (u64)p3, &c);
    t[10] = adc(t[10], (u64)p4, &c);
    t[11] = adc(t[11], (u64)p5, &c);
    t[12] = adc(t[12], (u64)p6, &c);
    t[13] = adc(t[13], (u64)p7, &c);
    t[14] = adc(t[14], (u64)p8, &c);
    t[15] = c;
    c = 0;
    t[7] = adc(t[7], (u64)(p0 >> 64), &c);
    t[8] = adc(t[8], (u64)(p1 >> 64), &c);
    t[9] = adc(t[9], (u64)(p2 >> 64), &c);
    t[10] = adc(t[10], (u64)(p3 >> 64), &c);
    t[11] = adc(t[11], (u64)(p4 >> 64), &c);
    t[12] = adc(t[12], (u64)(p5 >> 64), &c);
    t[13] = adc(t[13], (u64)(p6 >> 64), &c);
    t[14] = adc(t[14], (u64)(p7 >> 64), &c);
    t[15] = adc(t[15], (u64)(p8 >> 64), &c);

    f = b->l[7];
    p0 = (u128)a->l[0] * f;
    p1 = (u128)a->l[1] * f;
    p2 = (u128)a->l[2] * f;
    p3 = (u128)a->l[3] * f;
    p4 = (u128)a->l[4] * f;
    p5 = (u128)a->l[5] * f;
    p6 = (u128)a->l[6] * f;
    p7 = (u128)a->l[7] * f;
    p8 = (u128)a->l[8] * f;
    c = 0;
    t[7] = adc(t[7], (u64)p0, &c);
    t[8] = adc(t[8], (u64)p1, &c);
    t[9] = adc(t[9], (u64)p2, &c);
    t[10] = adc(t[10], (u64)p3, &c);
    t[11] = adc(t[11], (u64)p4, &c);
    t[12] = adc(t[12], (u64)p5, &c);
    t[13] = adc(t[13], (u64)p6, &c);
    t[14] = adc(t[14], (u64)p7, &c);
    t[15] = adc(t[15], (u64)p8, &c);
    t[16] = c;
    c = 0;
    t[8] = adc(t[8], (u64)(p0 >> 64), &c);
    t[9] = adc(t[9], (u64)(p1 >> 64), &c);
    t[10] = adc(t[10], (u64)(p2 >> 64), &c);
    t[11] = adc(t[11], (u64)(p3 >> 64), &c);
    t[12] = adc(t[12], (u64)(p4 >> 64), &c);
    t[13] = adc(t[13], (u64)(p5 >> 64), &c);
    t[14] = adc(t[14], (u64)(p6 >> 64), &c);
    t[15] = adc(t[15], (u64)(p7 >> 64), &c);
    t[16] = adc(t[16], (u64)(p8 >> 64), &c);

    f = b->l[8];
    p0 = (u128)a->l[0] * f;
    p1 = (u128)a->l[1] * f;
    p2 = (u128)a->l[2] * f;
    p3 = (u128)a->l[3] * f;
    p4 = (u128)a->l[4] * f;
    p5 = (u128)a->l[5] * f;
    p6 = (u128)a->l[6] * f;
    p7 = (u128)a->l[7] * f;
    p8 = (u128)a->l[8] * f;
    c = 0;
    t[8] = adc(t[8], (u64)p0, &c);
    t[9] = adc(t[9], (u64)p1, &c);
    t[10] = adc(t[10], (u64)p2, &c);
    t[11] = adc(t[11], (u64)p3, &c);
    t[12] = adc(t[12], (u64)p4, &c);
    t[13] = adc(t[13], (u64)p5, &c);
    t[14] = adc(t[14], (u64)p6, &c);
    t[15] = adc(t[15], (u64)p7, &c);
    t[16] = adc(t[16], (u64)p8, &c);
    t[17] = c;
    c = 0;
    t[9] = adc(t[9], (u64)(p0 >> 64), &c);
    t[10] = adc(t[10], (u64)(p1 >> 64), &c);
    t[11] = adc(t[11], (u64)(p2 >> 64), &c);
    t[12] = adc(t[12], (u64)(p3 >> 64), &c);
    t[13] = adc(t[13], (u64)(p4 >> 64), &c);
    t[14] = adc(t[14], (u64)(p5 >> 64), &c);
    t[15] = adc(t[15], (u64)(p6 >> 64), &c);
    t[16] = adc(t[16], (u64)(p7 >> 64), &c);
    t[17] = adc(t[17], (u64)(p8 >> 64), &c);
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
    u128 p0, p1, p2, p3, p4, p5, p6, p7, p8;

    f = t[0] * m0inv;
    p0 = (u128)m->l[0] * f;
    p1 = (u128)m->l[1] * f;
    p2 = (u128)m->l[2] * f;
    p3 = (u128)m->l[3] * f;
    p4 = (u128)m->l[4] * f;
    p5 = (u128)m->l[5] * f;
    p6 = (u128)m->l[6] * f;
    p7 = (u128)m->l[7] * f;
    p8 = (u128)m->l[8] * f;
    c = 0;
    t[0] = adc(t[0], (u64)p0, &c);
    t[1] = adc(t[1], (u64)p1, &c);
    t[2] = adc(t[2], (u64)p2, &c);
    t[3] = adc(t[3], (u64)p3, &c);
    t[4] = adc(t[4], (u64)p4, &c);
    t[5] = adc(t[5], (u64)p5, &c);
    t[6] = adc(t[6], (u64)p6, &c);
    t[7] = adc(t[7], (u64)p7, &c);
    t[8] = adc(t[8], (u64)p8, &c);
    low = c;
    c = 0;
    t[1] = adc(t[1], (u64)(p0 >> 64), &c);
    t[2] = adc(t[2], (u64)(p1 >> 64), &c);
    t[3] = adc(t[3], (u64)(p2 >> 64), &c);
    t[4] = adc(t[4], (u64)(p3 >> 64), &c);
    t[5] = adc(t[5], (u64)(p4 >> 64), &c);
    t[6] = adc(t[6], (u64)(p5 >> 64), &c);
    t[7] = adc(t[7], (u64)(p6 >> 64), &c);
    t[8] = adc(t[8], (u64)(p7 >> 64), &c);
    t[9] = adc(t[9], (u64)(p8 >> 64), &c);
    high = c;
    c = 0;
    t[9] = adc(t[9], low + carry, &c);
    carry = high + c;

    f = t[1] * m0inv;
    p0 = (u128)m->l[0] * f;
    p1 = (u128)m->l[1] * f;
    p2 = (u128)m->l[2] * f;
    p3 = (u128)m->l[3] * f;
    p4 = (u128)m->l[4] * f;
    p5 = (u128)m->l[5] * f;
    p6 = (u128)m->l[6] * f;
    p7 = (u128)m->l[7] * f;
    p8 = (u128)m->l[8] * f;
    c = 0;
    t[1] = adc(t[1], (u64)p0, &c);
    t[2] = adc(t[2], (u64)p1, &c);
    t[3] = adc(t[3], (u64)p2, &c);
    t[4] = adc(t[4], (u64)p3, &c);
    t[5] = adc(t[5], (u64)p4, &c);
    t[6] = adc(t[6], (u64)p5, &c);
    t[7] = adc(t[7], (u64)p6, &c);
    t[8] = adc(t[8], (u64)p7, &c);
    t[9] = adc(t[9], (u64)p8, &c);
    low = c;
    c = 0;
    t[2] = adc(t[2], (u64)(p0 >> 64), &c);
    t[3] = adc(t[3], (u64)(p1 >> 64), &c);
    t[4] = adc(t[4], (u64)(p2 >> 64), &c);
    t[5] = adc(t[5], (u64)(p3 >> 64), &c);
    t[6] = adc(t[6], (u64)(p4 >> 64), &c);
    t[7] = adc(t[7], (u64)(p5 >> 64), &c);
    t[8] = adc(t[8], (u64)(p6 >> 64), &c);
    t[9] = adc(t[9], (u64)(p7 >> 64), &c);
    t[10] = adc(t[10], (u64)(p8 >> 64), &c);
    high = c;
    c = 0;
    t[10] = adc(t[10], low + carry, &c);
    carry = high + c;

    f = t[2] * m0inv;
    p0 = (u128)m->l[0] * f;
    p1 = (u128)m->l[1] * f;
    p2 = (u128)m->l[2] * f;
    p3 = (u128)m->l[3] * f;
    p4 = (u128)m->l[4] * f;
    p5 = (u128)m->l[5] * f;
    p6 = (u128)m->l[6] * f;
    p7 = (u128)m->l[7] * f;
    p8 = (u128)m->l[8] * f;
    c = 0;
    t[2] = adc(t[2], (u64)p0, &c);
    t[3] = adc(t[3], (u64)p1, &c);
    t[4] = adc(t[4], (u64)p2, &c);
    t[5] = adc(t[5], (u64)p3, &c);
    t[6] = adc(t[6], (u64)p4, &c);
    t[7] = adc(t[7], (u64)p5, &c);
    t[8] = adc(t[8], (u64)p6, &c);
    t[9] = adc(t[9], (u64)p7, &c);
    t[10] = adc(t[10], (u64)p8, &c);
    low = c;
    c = 0;
    t[3] = adc(t[3], (u64)(p0 >> 64), &c);
    t[4] = adc(t[4], (u64)(p1 >> 64), &c);
    t[5] = adc(t[5], (u64)(p2 >> 64), &c);
    t[6] = adc(t[6], (u64)(p3 >> 64), &c);
    t[7] = adc(t[7], (u64)(p4 >> 64), &c);
    t[8] = adc(t[8], (u64)(p5 >> 64), &c);
    t[9] = adc(t[9], (u64)(p6 >> 64), &c);
    t[10] = adc(t[10], (u64)(p7 >> 64), &c);
    t[11] = adc(t[11], (u64)(p8 >> 64), &c);
    high = c;
    c = 0;
    t[11] = adc(t[11], low + carry, &c);
    carry = high + c;

    f = t[3] * m0inv;
    p0 = (u128)m->l[0] * f;
    p1 = (u128)m->l[1] * f;
    p2 = (u128)m->l[2] * f;
    p3 = (u128)m->l[3] * f;
    p4 = (u128)m->l[4] * f;
    p5 = (u128)m->l[5] * f;
    p6 = (u128)m->l[6] * f;
    p7 = (u128)m->l[7] * f;
    p8 = (u128)m->l[8] * f;
    c = 0;
    t[3] = adc(t[3], (u64)p0, &c);
    t[4] = adc(t[4], (u64)p1, &c);
    t[5] = adc(t[5], (u64)p2, &c);
    t[6] = adc(t[6], (u64)p3, &c);
    t[7] = adc(t[7], (u64)p4, &c);
    t[8] = adc(t[8], (u64)p5, &c);
    t[9] = adc(t[9], (u64)p6, &c);
    t[10] = adc(t[10], (u64)p7, &c);
    t[11] = adc(t[11], (u64)p8, &c);
    low = c;
    c = 0;
    t[4] = adc(t[4], (u64)(p0 >> 64), &c);
    t[5] = adc(t[5], (u64)(p1 >> 64), &c);
    t[6] = adc(t[6], (u64)(p2 >> 64), &c);
    t[7] = adc(t[7], (u64)(p3 >> 64), &c);
    t[8] = adc(t[8], (u64)(p4 >> 64), &c);
    t[9] = adc(t[9], (u64)(p5 >> 64), &c);
    t[10] = adc(t[10], (u64)(p6 >> 64), &c);
    t[11] = adc(t[11], (u64)(p7 >> 64), &c);
    t[12] = adc(t[12], (u64)(p8 >> 64), &c);
    high = c;
    c = 0;
    t[12] = adc(t[12], low + carry, &c);
    carry = high + c;

    f = t[4] * m0inv;
    p0 = (u128)m->l[0] * f;
    p1 = (u128)m->l[1] * f;
    p2 = (u128)m->l[2] * f;
    p3 = (u128)m->l[3] * f;
    p4 = (u128)m->l[4] * f;
    p5 = (u128)m->l[5] * f;
    p6 = (u128)m->l[6] * f;
    p7 = (u128)m->l[7] * f;
    p8 = (u128)m->l[8] * f;
    c = 0;
    t[4] = adc(t[4], (u64)p0, &c);
    t[5] = adc(t[5], (u64)p1, &c);
    t[6] = adc(t[6], (u64)p2, &c);
    t[7] = adc(t[7], (u64)p3, &c);
    t[8] = adc(t[8], (u64)p4, &c);
    t[9] = adc(t[9], (u64)p5, &c);
    t[10] = adc(t[10], (u64)p6, &c);
    t[11] = adc(t[11], (u64)p7, &c);
    t[12] = adc(t[12], (u64)p8, &c);
    low = c;
    c = 0;
    t[5] = adc(t[5], (u64)(p0 >> 64), &c);
    t[6] = adc(t[6], (u64)(p1 >> 64), &c);
    t[7] = adc(t[7], (u64)(p2 >> 64), &c);
    t[8] = adc(t[8], (u64)(p3 >> 64), &c);
    t[9] = adc(t[9], (u64)(p4 >> 64), &c);
    t[10] = adc(t[10], (u64)(p5 >> 64), &c);
    t[11] = adc(t[11], (u64)(p6 >> 64), &c);
    t[12] = adc(t[12], (u64)(p7 >> 64), &c);
    t[13] = adc(t[13], (u64)(p8 >> 64), &c);
    high = c;
    c = 0;
    t[13] = adc(t[13], low + carry, &c);
    carry = high + c;

    f = t[5] * m0inv;
    p0 = (u128)m->l[0] * f;
    p1 = (u128)m->l[1] * f;
    p2 = (u128)m->l[2] * f;
    p3 = (u128)m->l[3] * f;
    p4 = (u128)m->l[4] * f;
    p5 = (u128)m->l[5] * f;
    p6 = (u128)m->l[6] * f;
    p7 = (u128)m->l[7] * f;
    p8 = (u128)m->l[8] * f;
    c = 0;
    t[5] = adc(t[5], (u64)p0, &c);
    t[6] = adc(t[6], (u64)p1, &c);
    t[7] = adc(t[7], (u64)p2, &c);
    t[8] = adc(t[8], (u64)p3, &c);
    t[9] = adc(t[9], (u64)p4, &c);
    t[10] = adc(t[10], (u64)p5, &c);
    t[11] = adc(t[11], (u64)p6, &c);
    t[12] = adc(t[12], (u64)p7, &c);
    t[13] = adc(t[13], (u64)p8, &c);
    low = c;
    c = 0;
    t[6] = adc(t[6], (u64)(p0 >> 64), &c);
    t[7] = adc(t[7], (u64)(p1 >> 64), &c);
    t[8] = adc(t[8], (u64)(p2 >> 64), &c);
    t[9] = adc(t[9], (u64)(p3 >> 64), &c);
    t[10] = adc(t[10], (u64)(p4 >> 64), &c);
    t[11] = adc(t[11], (u64)(p5 >> 64), &c);
    t[12] = adc(t[12], (u64)(p6 >> 64), &c);
    t[13] = adc(t[13], (u64)(p7 >> 64), &c);
    t[14] = adc(t[14], (u64)(p8 >> 64), &c);
    high = c;
    c = 0;
    t[14] = adc(t[14], low + carry, &c);
    carry = high + c;

    f = t[6] * m0inv;
    p0 = (u128)m->l[0] * f;
    p1 = (u128)m->l[1] * f;
    p2 = (u128)m->l[2] * f;
    p3 = (u128)m->l[3] * f;
    p4 = (u128)m->l[4] * f;
    p5 = (u128)m->l[5] * f;
    p6 = (u128)m->l[6] * f;
    p7 = (u128)m->l[7] * f;
    p8 = (u128)m->l[8] * f;
    c = 0;
    t[6] = adc(t[6], (u64)p0, &c);
    t[7] = adc(t[7], (u64)p1, &c);
    t[8] = adc(t[8], (u64)p2, &c);
    t[9] = adc(t[9], (u64)p3, &c);
    t[10] = adc(t[10], (u64)p4, &c);
    t[11] = adc(t[11], (u64)p5, &c);
    t[12] = adc(t[12], (u64)p6, &c);
    t[13] = adc(t[13], (u64)p7, &c);
    t[14] = adc(t[14], (u64)p8, &c);
    low = c;
    c = 0;
    t[7] = adc(t[7], (u64)(p0 >> 64), &c);
    t[8] = adc(t[8], (u64)(p1 >> 64), &c);
    t[9] = adc(t[9], (u64)(p2 >> 64), &c);
    t[10] = adc(t[10], (u64)(p3 >> 64), &c);
    t[11] = adc(t[11], (u64)(p4 >> 64), &c);
    t[12] = adc(t[12], (u64)(p5 >> 64), &c);
    t[13] = adc(t[13], (u64)(p6 >> 64), &c);
    t[14] = adc(t[14], (u64)(p7 >> 64), &c);
    t[15] = adc(t[15], (u64)(p8 >> 64), &c);
    high = c;
    c = 0;
    t[15] = adc(t[15], low + carry, &c);
    carry = high + c;

    f = t[7] * m0inv;
    p0 = (u128)m->l[0] * f;
    p1 = (u128)m->l[1] * f;
    p2 = (u128)m->l[2] * f;
    p3 = (u128)m->l[3] * f;
    p4 = (u128)m->l[4] * f;
    p5 = (u128)m->l[5] * f;
    p6 = (u128)m->l[6] * f;
    p7 = (u128)m->l[7] * f;
    p8 = (u128)m->l[8] * f;
    c = 0;
    t[7] = adc(t[7], (u64)p0, &c);
    t[8] = adc(t[8], (u64)p1, &c);
    t[9] = adc(t[9], (u64)p2, &c);
    t[10] = adc(t[10], (u64)p3, &c);
    t[11] = adc(t[11], (u64)p4, &c);
    t[12] = adc(t[12], (u64)p5, &c);
    t[13] = adc(t[13], (u64)p6, &c);
    t[14] = adc(t[14], (u64)p7, &c);
    t[15] = adc(t[15], (u64)p8, &c);
    low = c;
    c = 0;
    t[8] = adc(t[8], (u64)(p0 >> 64), &c);
    t[9] = adc(t[9], (u64)(p1 >> 64), &c);
    t[10] = adc(t[10], (u64)(p2 >> 64), &c);
    t[11] = adc(t[11], (u64)(p3 >> 64), &c);
    t[12] = adc(t[12], (u64)(p4 >> 64), &c);
    t[13] = adc(t[13], (u64)(p5 >> 64), &c);
    t[14] = adc(t[14], (u64)(p6 >> 64), &c);
    t[15] = adc(t[15], (u64)(p7 >> 64), &c);
    t[16] = adc(t[16], (u64)(p8 >> 64), &c);
    high = c;
    c = 0;
    t[16] = adc(t[16], low + carry, &c);
    carry = high + c;

    f = t[8] * m0inv;
    p0 = (u128)m->l[0] * f;
    p1 = (u128)m->l[1] * f;
    p2 = (u128)m->l[2] * f;
    p3 = (u128)m->l[3] * f;
    p4 = (u128)m->l[4] * f;
    p5 = (u128)m->l[5] * f;
    p6 = (u128)m->l[6] * f;
    p7 = (u128)m->l[7] * f;
    p8 = (u128)m->l[8] * f;
    c = 0;
    t[8] = adc(t[8], (u64)p0, &c);
    t[9] = adc(t[9], (u64)p1, &c);
    t[10] = adc(t[10], (u64)p2, &c);
    t[11] = adc(t[11], (u64)p3, &c);
    t[12] = adc(t[12], (u64)p4, &c);
    t[13] = adc(t[13], (u64)p5, &c);
    t[14] = adc(t[14], (u64)p6, &c);
    t[15] = adc(t[15], (u64)p7, &c);
    t[16] = adc(t[16], (u64)p8, &c);
    low = c;
    c = 0;
    t[9] = adc(t[9], (u64)(p0 >> 64), &c);
    t[10] = adc(t[10], (u64)(p1 >> 64), &c);
    t[11] = adc(t[11], (u64)(p2 >> 64), &c);
    t[12] = adc(t[12], (u64)(p3 >> 64), &c);
    t[13] = adc(t[13], (u64)(p4 >> 64), &c);
    t[14] = adc(t[14], (u64)(p5 >> 64), &c);
    t[15] = adc(t[15], (u64)(p6 >> 64), &c);
    t[16] = adc(t[16], (u64)(p7 >> 64), &c);
    t[17] = adc(t[17], (u64)(p8 >> 64), &c);
    high = c;
    c = 0;
    t[17] = adc(t[17], low + carry, &c);
    carry = high + c;
    reduce_finish(r, t, carry, m);
}

static inline void reduce_p(fe *r, u64 t[2 * LIMBS])
{
    u64 carry = 0;

    for (int i = 0; i < LIMBS; i++) {
        const u64 f = t[i];
        u64 c = 0;
        u64 c2 = 0;

        t[i + 8] = adc(t[i + 8], f << 9, &c);
        t[i + 9] = adc(t[i + 9], f >> 55, &c);
        t[i + 9] = adc(t[i + 9], carry, &c2);
        carry = c + c2;
    }
    reduce_finish(r, t, carry, &p_mod);
}

static void mont_mul(fe *r, const fe *a, const fe *b, const fe *m, u64 m0inv)
{
    u64 t[2 * LIMBS];

    fe_product(t, a, b);
    if (m == &p_mod) {
        reduce_p(r, t);
    }
    else {
        reduce_any(r, t, m, m0inv);
    }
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

int ccp521_field_matches(const uint64_t a[9], const uint64_t b[9])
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
        x.l[LIMBS - 1] &= 0x3ff;
        y.l[LIMBS - 1] &= 0x3ff;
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

    fe_copy(&acc, &table[(e->l[LIMBS - 1] >> 8) & 15]);
    for (int i = 521 / 4 - 1; i >= 0; i--) {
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

#define FP_MASK 0x03ffffffffffffffULL
#define FP_TOP 0x01ffffffffffffffULL

static inline void fp_carry_wide(fe *r, u128 r0, u128 r1, u128 r2, u128 r3, u128 r4, u128 r5,
                                 u128 r6, u128 r7, u128 r8)
{
    const u64 lo0 = (u64)r0 & FP_MASK;
    const u64 mid0 = (u64)(r0 >> 58) & FP_MASK;
    const u64 hi0 = (u64)(r0 >> 116);
    const u64 lo1 = (u64)r1 & FP_MASK;
    const u64 mid1 = (u64)(r1 >> 58) & FP_MASK;
    const u64 hi1 = (u64)(r1 >> 116);
    const u64 lo2 = (u64)r2 & FP_MASK;
    const u64 mid2 = (u64)(r2 >> 58) & FP_MASK;
    const u64 hi2 = (u64)(r2 >> 116);
    const u64 lo3 = (u64)r3 & FP_MASK;
    const u64 mid3 = (u64)(r3 >> 58) & FP_MASK;
    const u64 hi3 = (u64)(r3 >> 116);
    const u64 lo4 = (u64)r4 & FP_MASK;
    const u64 mid4 = (u64)(r4 >> 58) & FP_MASK;
    const u64 hi4 = (u64)(r4 >> 116);
    const u64 lo5 = (u64)r5 & FP_MASK;
    const u64 mid5 = (u64)(r5 >> 58) & FP_MASK;
    const u64 hi5 = (u64)(r5 >> 116);
    const u64 lo6 = (u64)r6 & FP_MASK;
    const u64 mid6 = (u64)(r6 >> 58) & FP_MASK;
    const u64 hi6 = (u64)(r6 >> 116);
    const u64 lo7 = (u64)r7 & FP_MASK;
    const u64 mid7 = (u64)(r7 >> 58) & FP_MASK;
    const u64 hi7 = (u64)(r7 >> 116);
    const u64 lo8 = (u64)r8 & FP_MASK;
    const u64 mid8 = (u64)(r8 >> 58) & FP_MASK;
    const u64 hi8 = (u64)(r8 >> 116);
    const u64 t0 = lo0 + 2 * mid8 + 2 * hi7;
    const u64 t1 = lo1 + mid0 + 2 * hi8;
    const u64 t2 = lo2 + mid1 + hi0;
    const u64 t3 = lo3 + mid2 + hi1;
    const u64 t4 = lo4 + mid3 + hi2;
    const u64 t5 = lo5 + mid4 + hi3;
    const u64 t6 = lo6 + mid5 + hi4;
    const u64 t7 = lo7 + mid6 + hi5;
    const u64 t8 = lo8 + mid7 + hi6;

    r->l[0] = (t0 & FP_MASK) + 2 * (t8 >> 58);
    r->l[1] = (t1 & FP_MASK) + (t0 >> 58);
    r->l[2] = (t2 & FP_MASK) + (t1 >> 58);
    r->l[3] = (t3 & FP_MASK) + (t2 >> 58);
    r->l[4] = (t4 & FP_MASK) + (t3 >> 58);
    r->l[5] = (t5 & FP_MASK) + (t4 >> 58);
    r->l[6] = (t6 & FP_MASK) + (t5 >> 58);
    r->l[7] = (t7 & FP_MASK) + (t6 >> 58);
    r->l[8] = (t8 & FP_MASK) + (t7 >> 58);
}

static inline void fp_carry(fe *r)
{
    u64 c = 0;

    for (int i = 0; i < LIMBS - 1; i++) {
        const u64 v = r->l[i] + c;

        r->l[i] = v & FP_MASK;
        c = v >> 58;
    }
    r->l[LIMBS - 1] += c;
    c = r->l[LIMBS - 1] >> 57;
    r->l[LIMBS - 1] &= FP_TOP;
    r->l[0] += c;
}

static void fe_mul(fe *r, const fe *a, const fe *b)
{
    const u64 a0 = a->l[0];
    const u64 a1 = a->l[1];
    const u64 a2 = a->l[2];
    const u64 a3 = a->l[3];
    const u64 a4 = a->l[4];
    const u64 a5 = a->l[5];
    const u64 a6 = a->l[6];
    const u64 a7 = a->l[7];
    const u64 a8 = a->l[8];
    const u64 b0 = b->l[0];
    const u64 b1 = b->l[1];
    const u64 b2 = b->l[2];
    const u64 b3 = b->l[3];
    const u64 b4 = b->l[4];
    const u64 b5 = b->l[5];
    const u64 b6 = b->l[6];
    const u64 b7 = b->l[7];
    const u64 b8 = b->l[8];
    const u64 c1 = 2 * b1;
    const u64 c2 = 2 * b2;
    const u64 c3 = 2 * b3;
    const u64 c4 = 2 * b4;
    const u64 c5 = 2 * b5;
    const u64 c6 = 2 * b6;
    const u64 c7 = 2 * b7;
    const u64 c8 = 2 * b8;
    const u128 r0 = (u128)a0 * b0 + (u128)a8 * c1 + (u128)a7 * c2 + (u128)a6 * c3 + (u128)a5 * c4 +
                    (u128)a4 * c5 + (u128)a3 * c6 + (u128)a2 * c7 + (u128)a1 * c8;
    const u128 r1 = (u128)a1 * b0 + (u128)a0 * b1 + (u128)a8 * c2 + (u128)a7 * c3 + (u128)a6 * c4 +
                    (u128)a5 * c5 + (u128)a4 * c6 + (u128)a3 * c7 + (u128)a2 * c8;
    const u128 r2 = (u128)a2 * b0 + (u128)a1 * b1 + (u128)a0 * b2 + (u128)a8 * c3 + (u128)a7 * c4 +
                    (u128)a6 * c5 + (u128)a5 * c6 + (u128)a4 * c7 + (u128)a3 * c8;
    const u128 r3 = (u128)a3 * b0 + (u128)a2 * b1 + (u128)a1 * b2 + (u128)a0 * b3 + (u128)a8 * c4 +
                    (u128)a7 * c5 + (u128)a6 * c6 + (u128)a5 * c7 + (u128)a4 * c8;
    const u128 r4 = (u128)a4 * b0 + (u128)a3 * b1 + (u128)a2 * b2 + (u128)a1 * b3 + (u128)a0 * b4 +
                    (u128)a8 * c5 + (u128)a7 * c6 + (u128)a6 * c7 + (u128)a5 * c8;
    const u128 r5 = (u128)a5 * b0 + (u128)a4 * b1 + (u128)a3 * b2 + (u128)a2 * b3 + (u128)a1 * b4 +
                    (u128)a0 * b5 + (u128)a8 * c6 + (u128)a7 * c7 + (u128)a6 * c8;
    const u128 r6 = (u128)a6 * b0 + (u128)a5 * b1 + (u128)a4 * b2 + (u128)a3 * b3 + (u128)a2 * b4 +
                    (u128)a1 * b5 + (u128)a0 * b6 + (u128)a8 * c7 + (u128)a7 * c8;
    const u128 r7 = (u128)a7 * b0 + (u128)a6 * b1 + (u128)a5 * b2 + (u128)a4 * b3 + (u128)a3 * b4 +
                    (u128)a2 * b5 + (u128)a1 * b6 + (u128)a0 * b7 + (u128)a8 * c8;
    const u128 r8 = (u128)a8 * b0 + (u128)a7 * b1 + (u128)a6 * b2 + (u128)a5 * b3 + (u128)a4 * b4 +
                    (u128)a3 * b5 + (u128)a2 * b6 + (u128)a1 * b7 + (u128)a0 * b8;

    fp_carry_wide(r, r0, r1, r2, r3, r4, r5, r6, r7, r8);
}

static void fe_sqr(fe *r, const fe *a)
{
    const u64 a0 = a->l[0];
    const u64 a1 = a->l[1];
    const u64 a2 = a->l[2];
    const u64 a3 = a->l[3];
    const u64 a4 = a->l[4];
    const u64 a5 = a->l[5];
    const u64 a6 = a->l[6];
    const u64 a7 = a->l[7];
    const u64 a8 = a->l[8];
    const u64 d1 = 2 * a1;
    const u64 d2 = 2 * a2;
    const u64 d3 = 2 * a3;
    const u64 d4 = 2 * a4;
    const u64 d5 = 2 * a5;
    const u64 d6 = 2 * a6;
    const u64 d7 = 2 * a7;
    const u64 d8 = 2 * a8;
    const u64 q5 = 4 * a5;
    const u64 q6 = 4 * a6;
    const u64 q7 = 4 * a7;
    const u64 q8 = 4 * a8;
    const u128 r0 = (u128)a0 * a0 + (u128)a1 * q8 + (u128)a2 * q7 + (u128)a3 * q6 + (u128)a4 * q5;
    const u128 r1 = (u128)a0 * d1 + (u128)a2 * q8 + (u128)a3 * q7 + (u128)a4 * q6 + (u128)a5 * d5;
    const u128 r2 = (u128)a0 * d2 + (u128)a1 * a1 + (u128)a3 * q8 + (u128)a4 * q7 + (u128)a5 * q6;
    const u128 r3 = (u128)a0 * d3 + (u128)a1 * d2 + (u128)a4 * q8 + (u128)a5 * q7 + (u128)a6 * d6;
    const u128 r4 = (u128)a0 * d4 + (u128)a1 * d3 + (u128)a2 * a2 + (u128)a5 * q8 + (u128)a6 * q7;
    const u128 r5 = (u128)a0 * d5 + (u128)a1 * d4 + (u128)a2 * d3 + (u128)a6 * q8 + (u128)a7 * d7;
    const u128 r6 = (u128)a0 * d6 + (u128)a1 * d5 + (u128)a2 * d4 + (u128)a3 * a3 + (u128)a7 * q8;
    const u128 r7 = (u128)a0 * d7 + (u128)a1 * d6 + (u128)a2 * d5 + (u128)a3 * d4 + (u128)a8 * d8;
    const u128 r8 = (u128)a0 * d8 + (u128)a1 * d7 + (u128)a2 * d6 + (u128)a3 * d5 + (u128)a4 * a4;

    fp_carry_wide(r, r0, r1, r2, r3, r4, r5, r6, r7, r8);
}

static void fe_add(fe *r, const fe *a, const fe *b)
{
    for (int i = 0; i < LIMBS; i++) {
        r->l[i] = a->l[i] + b->l[i];
    }
}

static void fe_sub(fe *r, const fe *a, const fe *b)
{
    u64 v[LIMBS];

    for (int i = 0; i < LIMBS - 1; i++) {
        v[i] = a->l[i] + 32 * FP_MASK - b->l[i];
    }
    v[LIMBS - 1] = a->l[LIMBS - 1] + 32 * FP_TOP - b->l[LIMBS - 1];
    r->l[0] = (v[0] & FP_MASK) + 2 * (v[LIMBS - 1] >> 58);
    for (int i = 1; i < LIMBS; i++) {
        r->l[i] = (v[i] & FP_MASK) + (v[i - 1] >> 58);
    }
}

static void fe_double(fe *r, const fe *a)
{
    fe_add(r, a, a);
}

static void fe_triple(fe *r, const fe *a)
{
    fe d;

    fe_add(&d, a, a);
    fe_add(r, &d, a);
}

static void fp_canon(fe *r, const fe *a)
{
    u64 differs = 0;
    u64 keep;

    fe_copy(r, a);
    fp_carry(r);
    fp_carry(r);
    for (int i = 0; i < LIMBS - 1; i++) {
        differs |= r->l[i] ^ FP_MASK;
    }
    differs |= r->l[LIMBS - 1] ^ FP_TOP;
    keep = mask_nonzero(differs);
    for (int i = 0; i < LIMBS; i++) {
        r->l[i] &= keep;
    }
}

static u64 fp_mask_zero(const fe *a)
{
    fe t;

    fp_canon(&t, a);
    return mask_zero(&t);
}

static void fe_to_mont(fe *r, const fe *a)
{
    fe t;

    for (unsigned i = 0; i < LIMBS; i++) {
        const unsigned bit = 58 * i;
        const unsigned word = bit / 64;
        const unsigned shift = bit % 64;
        u64 v = a->l[word] >> shift;

        if (shift != 0 && word + 1 < LIMBS) {
            v |= a->l[word + 1] << (64 - shift);
        }
        t.l[i] = i + 1 < LIMBS ? v & FP_MASK : v;
    }
    fp_carry(&t);
    fe_copy(r, &t);
}

static void fe_from_mont(fe *r, const fe *a)
{
    fe t, out;

    fp_canon(&t, a);
    memset(&out, 0, sizeof(out));
    for (unsigned i = 0; i < LIMBS; i++) {
        const unsigned bit = 58 * i;
        const unsigned word = bit / 64;
        const unsigned shift = bit % 64;

        out.l[word] |= t.l[i] << shift;
        if (shift > 6 && word + 1 < LIMBS) {
            out.l[word + 1] |= t.l[i] >> (64 - shift);
        }
    }
    fe_copy(r, &out);
}

static void fp_sqr_n(fe *r, const fe *a, unsigned n)
{
    fe_sqr(r, a);
    for (unsigned i = 1; i < n; i++) {
        fe_sqr(r, r);
    }
}

static void fe_inv(fe *r, const fe *a)
{
    fe e1, e2, e3, e4, e7, run, t;

    fe_copy(&e1, a);
    fe_sqr(&t, &e1);
    fe_mul(&e2, &t, &e1);
    fe_sqr(&t, &e2);
    fe_mul(&e3, &t, &e1);
    fp_sqr_n(&t, &e2, 2);
    fe_mul(&e4, &t, &e2);
    fp_sqr_n(&t, &e4, 3);
    fe_mul(&e7, &t, &e3);
    fe_copy(&run, &e4);
    for (unsigned width = 4; width < 512; width *= 2) {
        fp_sqr_n(&t, &run, width);
        fe_mul(&run, &t, &run);
    }
    fp_sqr_n(&t, &run, 7);
    fe_mul(&run, &t, &e7);
    fp_sqr_n(&t, &run, 2);
    fe_mul(r, &t, &e1);
    cc_clear(sizeof(e1), &e1);
    cc_clear(sizeof(e2), &e2);
    cc_clear(sizeof(e3), &e3);
    cc_clear(sizeof(e4), &e4);
    cc_clear(sizeof(e7), &e7);
    cc_clear(sizeof(run), &run);
    cc_clear(sizeof(t), &t);
}

int ccp521_fp_matches(const uint64_t a[9], const uint64_t b[9])
{
    fe x, y, sum, dif, want, got, fx, fy, fs, fd;
    u64 diff = 0;

    for (int i = 0; i < LIMBS; i++) {
        x.l[i] = a[i];
        y.l[i] = b[i];
    }
    x.l[LIMBS - 1] &= 0x3ff;
    y.l[LIMBS - 1] &= 0x3ff;
    mod_sub_ref(&x, &x, &p_mod, &p_mod);
    mod_sub_ref(&y, &y, &p_mod, &p_mod);
    mod_add_ref(&sum, &x, &y, &p_mod);
    mod_sub_ref(&dif, &x, &y, &p_mod);
    fe_to_mont(&fx, &x);
    fe_to_mont(&fy, &y);
    fe_add(&fs, &fx, &fy);
    fe_sub(&fd, &fx, &fy);

    mont_mul_ref(&want, &x, &y, &p_mod, P_M0INV);
    mont_mul_ref(&want, &want, &rr_p, &p_mod, P_M0INV);
    fe_mul(&got, &fx, &fy);
    fe_from_mont(&got, &got);
    for (int i = 0; i < LIMBS; i++) {
        diff |= want.l[i] ^ got.l[i];
    }
    mont_mul_ref(&want, &sum, &dif, &p_mod, P_M0INV);
    mont_mul_ref(&want, &want, &rr_p, &p_mod, P_M0INV);
    fe_mul(&got, &fs, &fd);
    fe_from_mont(&got, &got);
    for (int i = 0; i < LIMBS; i++) {
        diff |= want.l[i] ^ got.l[i];
    }
    mod_add_ref(&want, &want, &want, &p_mod);
    mod_add_ref(&want, &want, &want, &p_mod);
    mod_add_ref(&want, &want, &want, &p_mod);
    mod_add_ref(&fx, &want, &want, &p_mod);
    mod_add_ref(&want, &fx, &want, &p_mod);
    fe_triple(&fx, &fs);
    fe_double(&fy, &fd);
    fe_double(&fy, &fy);
    fe_double(&fy, &fy);
    fe_mul(&got, &fx, &fy);
    fe_from_mont(&got, &got);
    for (int i = 0; i < LIMBS; i++) {
        diff |= want.l[i] ^ got.l[i];
    }
    fe_sub(&got, &fd, &fy);
    fe_add(&got, &got, &fy);
    fe_from_mont(&got, &got);
    fe_from_mont(&fx, &fd);
    for (int i = 0; i < LIMBS; i++) {
        diff |= fx.l[i] ^ got.l[i];
    }
    mont_mul_ref(&want, &sum, &sum, &p_mod, P_M0INV);
    mont_mul_ref(&want, &want, &rr_p, &p_mod, P_M0INV);
    fe_sqr(&got, &fs);
    fe_from_mont(&got, &got);
    for (int i = 0; i < LIMBS; i++) {
        diff |= want.l[i] ^ got.l[i];
    }
    mont_mul_ref(&want, &dif, &dif, &p_mod, P_M0INV);
    mont_mul_ref(&want, &want, &rr_p, &p_mod, P_M0INV);
    fe_sqr(&got, &fd);
    fe_from_mont(&got, &got);
    for (int i = 0; i < LIMBS; i++) {
        diff |= want.l[i] ^ got.l[i];
    }
    fe_inv(&got, &fd);
    fe_mul(&got, &got, &fd);
    fe_from_mont(&got, &got);
    diff |= (got.l[0] ^ 1) & (0 - (u64)(fp_mask_zero(&fd) == 0));
    for (int i = 1; i < LIMBS; i++) {
        diff |= got.l[i];
    }
    return diff == 0;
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
    return (int)(fp_mask_zero(&a->z) & 1);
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
    eq = fp_mask_zero(&t);
    fe_sub(&t, &s1, &s2);
    eq &= fp_mask_zero(&t);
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
    inf_a = fp_mask_zero(&a->z);
    inf_b = fp_mask_zero(&b->z);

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
    const u64 inf_a = fp_mask_zero(&a->z);
    const u64 inf_b = fp_mask_zero(&b->z);

    pj_add_general(&sum, a, b);
    fe_select(&sum.x, &b->x, &sum.x, inf_a);
    fe_select(&sum.y, &b->y, &sum.y, inf_a);
    fe_select(&sum.z, &b->z, &sum.z, inf_a);
    fe_select(&sum.x, &a->x, &sum.x, inf_b);
    fe_select(&sum.y, &a->y, &sum.y, inf_b);
    fe_select(&sum.z, &a->z, &sum.z, inf_b);
    *r = sum;
}

#define P521_WINDOW 5
#define P521_TABLE 17
#define P521_WINDOWS 105

static void p521_mul(pj *r, const fe *scalar, const pj *p)
{
    pj table[P521_TABLE], acc, pick;
    fe k, zero, neg;

    mod_sub(&k, scalar, &n_mod, &n_mod);
    memset(&zero, 0, sizeof(zero));
    pj_set_infinity(&table[0]);
    table[1] = *p;
    for (int i = 2; i < P521_TABLE - 1; i += 2) {
        pj_double(&table[i], &table[i / 2]);
        pj_add_distinct(&table[i + 1], &table[i], p);
    }
    pj_double(&table[P521_TABLE - 1], &table[(P521_TABLE - 1) / 2]);

    pj_set_infinity(&acc);
    for (int i = P521_WINDOWS - 1; i >= 0; i--) {
        const int pos = P521_WINDOW * i - 1;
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

        if (i != P521_WINDOWS - 1) {
            for (int j = 0; j < P521_WINDOW; j++) {
                pj_double(&acc, &acc);
            }
        }
        memset(&pick, 0, sizeof(pick));
        for (u64 e = 0; e < P521_TABLE; e++) {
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
    const u64 inf_a = fp_mask_zero(&a->z);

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

static void p521_mul_base(pj *r, const fe *k)
{
    pj acc;
    fe s, x, y;

    mod_sub(&s, k, &n_mod, &n_mod);
    pj_set_infinity(&acc);
    for (int lane = CCP521_BASE_STRIDE - 1; lane >= 0; lane--) {
        if (lane != CCP521_BASE_STRIDE - 1) {
            for (int j = 0; j < 4; j++) {
                pj_double(&acc, &acc);
            }
        }
        for (int i = 0; i < CCP521_BASE_WINDOWS; i++) {
            const int nibble = CCP521_BASE_STRIDE * i + lane;
            const u64 digit = (s.l[nibble >> 4] >> (4 * (nibble & 15))) & 15;

            memset(&x, 0, sizeof(x));
            memset(&y, 0, sizeof(y));
            for (u64 e = 1; e <= CCP521_BASE_ENTRIES; e++) {
                const u64 mask = (u64)0 - (((e ^ digit) - 1) >> 63);
                const uint64_t *entry = ccp521_base_table[i][e - 1];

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
static int pub_decode(pj *q, const unsigned char pub[CCP521_PUBKEY_BYTES])
{
    fe x, y, lhs, rhs, t, u, bm;

    bytes_to_fe(&x, pub, CCP521_COORD_BYTES);
    bytes_to_fe(&y, pub + CCP521_COORD_BYTES, CCP521_COORD_BYTES);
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
    if (fp_mask_zero(&t) == 0) {
        return -1;
    }
    return 0;
}

/*
 * h mod n for a 64-byte big-endian hash: h < 2^512 < n, so the
 * conditional subtraction leaves it unchanged.
 */
static void hash_to_scalar(fe *r, const unsigned char h[CCP521_HASH_BYTES])
{
    fe t;

    bytes_to_fe(&t, h, CCP521_HASH_BYTES);
    mod_sub(r, &t, &n_mod, &n_mod);
}

static void hmac_hash(unsigned char *out, const unsigned char *key, size_t key_len,
                      const unsigned char *data, size_t data_len)
{
    const struct ccdigest_info *di = ccsha512_di();

    cchmac(di, key_len, key, data_len, data, out);
}

/*
 * RFC 6979 section 3.2: the deterministic nonce for key d and hash h. The
 * digest is 64 bytes and qlen is 521 bits, so T is accumulated until it
 * holds qlen bits and bits2int keeps the leftmost qlen of them.
 */
static void rfc6979_nonce(fe *k, const fe *d, const fe *h)
{
    unsigned char v[64], kk[64], buf[64 + 1 + 2 * CCP521_SCALAR_BYTES];
    unsigned char t[2 * 64 + 1];
    unsigned char dx[CCP521_SCALAR_BYTES], hx[CCP521_SCALAR_BYTES];

    fe_to_bytes(dx, CCP521_SCALAR_BYTES, d);
    fe_to_bytes(hx, CCP521_SCALAR_BYTES, h);

    memset(v, 0x01, sizeof(v));
    memset(kk, 0x00, sizeof(kk));

    for (int round = 0; round < 2; round++) {
        size_t n = 0;

        memcpy(buf + n, v, 64);
        n += 64;
        buf[n] = (unsigned char)(round == 0 ? 0x00 : 0x01);
        n += 1;
        memcpy(buf + n, dx, CCP521_SCALAR_BYTES);
        n += CCP521_SCALAR_BYTES;
        memcpy(buf + n, hx, CCP521_SCALAR_BYTES);
        n += CCP521_SCALAR_BYTES;

        hmac_hash(kk, kk, sizeof(kk), buf, n);
        hmac_hash(v, kk, sizeof(kk), v, sizeof(v));
    }

    for (int tries = 0; tries < 64; tries++) {
        size_t tlen = 0;
        size_t shift;

        memset(t, 0, sizeof(t));
        while (tlen < 521) {
            hmac_hash(v, kk, sizeof(kk), v, sizeof(v));
            memcpy(t + tlen / 8, v, 64);
            tlen += 64 * 8;
        }

        /* k = bits2int(T): the leftmost 521 bits, as a scalar-sized integer. */
        shift = tlen - 521;
        memset(hx, 0, sizeof(hx));
        for (size_t b = 0; b < 521; b++) {
            size_t p = shift + b;
            unsigned char bit = (unsigned char)((t[(tlen / 8 - 1) - p / 8] >> (p % 8)) & 1);

            hx[CCP521_SCALAR_BYTES - 1 - b / 8] |= (unsigned char)(bit << (b % 8));
        }

        bytes_to_fe(k, hx, CCP521_SCALAR_BYTES);
        if (fe_is_zero(k) == 0 && limbs_ge(k, &n_mod) == 0) {
            break;
        }
        buf[0] = 0x00;
        memcpy(buf + 1, v, 64);
        hmac_hash(kk, kk, sizeof(kk), buf, 64 + 1);
        hmac_hash(v, kk, sizeof(kk), v, sizeof(v));
    }

    cc_clear(sizeof(v), v);
    cc_clear(sizeof(kk), kk);
    cc_clear(sizeof(buf), buf);
    cc_clear(sizeof(t), t);
    cc_clear(sizeof(dx), dx);
    cc_clear(sizeof(hx), hx);
}

int ccp521_base_matches(const unsigned char scalar[CCP521_SCALAR_BYTES])
{
    pj g, fixed, general;
    fe k, x1, y1, x2, y2;
    u64 diff = 0;

    bytes_to_fe(&k, scalar, CCP521_SCALAR_BYTES);
    pj_base(&g);
    p521_mul_base(&fixed, &k);
    p521_mul(&general, &k, &g);
    if (pj_is_infinity(&fixed) != 0 || pj_is_infinity(&general) != 0) {
        return pj_is_infinity(&fixed) == pj_is_infinity(&general);
    }
    pj_affine(&x1, &y1, &fixed);
    pj_affine(&x2, &y2, &general);
    fe_from_mont(&x1, &x1);
    fe_from_mont(&y1, &y1);
    fe_from_mont(&x2, &x2);
    fe_from_mont(&y2, &y2);
    for (int i = 0; i < LIMBS; i++) {
        diff |= (x1.l[i] ^ x2.l[i]) | (y1.l[i] ^ y2.l[i]);
    }
    return diff == 0;
}

int ccp521_keygen(unsigned char pub[CCP521_PUBKEY_BYTES], unsigned char priv[CCP521_KEY_BYTES],
                  const unsigned char random[CCP521_KEY_BYTES])
{
    fe d, x, y;
    pj q;

    if (pub == NULL || priv == NULL || random == NULL) {
        return -1;
    }

    /*
     * The input is exactly 66 bytes, up to 128 times n, so a fixed
     * number of conditional subtractions reduces it without a data-dependent
     * loop count.
     */
    bytes_to_fe(&d, random, CCP521_SCALAR_BYTES);
    for (int i = 0; i < 128; i++) {
        mod_sub(&d, &d, &n_mod, &n_mod);
    }
    if (fe_is_zero(&d) != 0) {
        d.l[0] = 1;
    }

    p521_mul_base(&q, &d);
    if (pj_is_infinity(&q) != 0) {
        return -1;
    }

    pj_affine(&x, &y, &q);
    fe_from_mont(&x, &x);
    fe_from_mont(&y, &y);
    fe_to_bytes(priv, CCP521_SCALAR_BYTES, &d);
    fe_to_bytes(pub, CCP521_COORD_BYTES, &x);
    fe_to_bytes(pub + CCP521_COORD_BYTES, CCP521_COORD_BYTES, &y);

    cc_clear(sizeof(d), &d);
    return 0;
}

int ccp521_ecdh(unsigned char out[CCP521_COORD_BYTES], const unsigned char pub[CCP521_PUBKEY_BYTES],
                const unsigned char priv[CCP521_KEY_BYTES])
{
    fe d, x, y;
    pj q, r;
    int rc = -1;

    if (out == NULL || pub == NULL || priv == NULL) {
        return -1;
    }

    bytes_to_fe(&d, priv, CCP521_SCALAR_BYTES);
    if (fe_is_zero(&d) != 0 || limbs_ge(&d, &n_mod) != 0) {
        goto out;
    }
    if (pub_decode(&q, pub) != 0) {
        goto out;
    }

    p521_mul(&r, &d, &q);
    if (pj_is_infinity(&r) != 0) {
        goto out;
    }

    pj_affine(&x, &y, &r);
    fe_from_mont(&x, &x);
    fe_to_bytes(out, CCP521_COORD_BYTES, &x);
    rc = 0;

out:
    cc_clear(sizeof(d), &d);
    cc_clear(sizeof(x), &x);
    cc_clear(sizeof(y), &y);
    cc_clear(sizeof(r), &r);
    return rc;
}

int ccp521_ecdsa_sign(unsigned char r[CCP521_SCALAR_BYTES], unsigned char s[CCP521_SCALAR_BYTES],
                      const unsigned char msg_hash[CCP521_HASH_BYTES],
                      const unsigned char priv[CCP521_KEY_BYTES])
{
    fe d, h, k, rp, sp, t, kinv, dm, hm, rm, tm, x, y;
    pj R;
    int rc = -1;

    if (r == NULL || s == NULL || msg_hash == NULL || priv == NULL) {
        return -1;
    }

    bytes_to_fe(&d, priv, CCP521_SCALAR_BYTES);
    if (fe_is_zero(&d) != 0 || limbs_ge(&d, &n_mod) != 0) {
        goto out;
    }
    hash_to_scalar(&h, msg_hash);
    rfc6979_nonce(&k, &d, &h);

    p521_mul_base(&R, &k);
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

    fe_to_bytes(r, CCP521_SCALAR_BYTES, &rp);
    fe_to_bytes(s, CCP521_SCALAR_BYTES, &sp);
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

int ccp521_ecdsa_verify(const unsigned char r[CCP521_SCALAR_BYTES],
                        const unsigned char s[CCP521_SCALAR_BYTES],
                        const unsigned char msg_hash[CCP521_HASH_BYTES],
                        const unsigned char pub[CCP521_PUBKEY_BYTES])
{
    fe rp, sp, h, w, u1m, u2m, u1, u2, x, y, hm, wm, t;
    pj q, a, b, sum;

    if (r == NULL || s == NULL || msg_hash == NULL || pub == NULL) {
        return -1;
    }

    bytes_to_fe(&rp, r, CCP521_SCALAR_BYTES);
    bytes_to_fe(&sp, s, CCP521_SCALAR_BYTES);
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

    p521_mul_base(&a, &u1);
    p521_mul(&b, &u2, &q);
    pj_add(&sum, &a, &b);
    if (pj_is_infinity(&sum) != 0) {
        return -1;
    }

    pj_affine(&x, &y, &sum);
    fe_from_mont(&x, &x);
    mod_sub(&x, &x, &n_mod, &n_mod);

    mod_sub(&t, &x, &rp, &n_mod);
    return (fe_is_zero(&t) != 0) ? 0 : -1;
}
