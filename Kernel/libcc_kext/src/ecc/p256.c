/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NIST P-256 (secp256r1): ECDH, ECDSA with an RFC 6979 nonce, and key
 * derivation, against the contract in <corecrypto/ccec.h>.
 *
 * Arithmetic is four 64-bit limbs, little-endian, held in Montgomery form for
 * both the field modulus p and the group order n. One CIOS pass computes a
 * product, so a field or scalar multiply runs the same instructions whatever
 * its operands hold. The scalar multiply walks signed 5-bit windows with a masked
 * table lookup, and the group law resolves its exceptional cases (P = Q, P = -Q and
 * the point at infinity) by selecting between a general addition and a
 * doubling instead of branching on the operands.
 *
 * The constants are the ones FIPS 186-5 and SEC 2 publish; the suite checks
 * them against the curve equation, the RFC 6979 vectors and OpenSSL.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccec.h>
#include <corecrypto/cch2c.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccsha.h>

#include <corecrypto/ccmem.h>
#include <stdint.h>

#include "p256_priv.h"

typedef uint64_t u64;
typedef unsigned __int128 u128;

typedef struct {
    u64 l[4];
} fe;

#define LIMBS 4

static const fe p_mod = {{
    0xFFFFFFFFFFFFFFFFULL,
    0x00000000FFFFFFFFULL,
    0x0000000000000000ULL,
    0xFFFFFFFF00000001ULL,
}};

static const fe n_mod = {{
    0xF3B9CAC2FC632551ULL,
    0xBCE6FAADA7179E84ULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFF00000000ULL,
}};

static const fe curve_b = {{
    0x3BCE3C3E27D2604BULL,
    0x651D06B0CC53B0F6ULL,
    0xB3EBBD55769886BCULL,
    0x5AC635D8AA3A93E7ULL,
}};

/* R^2 mod m with R = 2^256, the constant that converts into Montgomery form. */
static const fe rr_p = {{
    0x0000000000000003ULL,
    0xFFFFFFFBFFFFFFFFULL,
    0xFFFFFFFFFFFFFFFEULL,
    0x00000004FFFFFFFDULL,
}};

static const fe rr_n = {{
    0x83244C95BE79EEA2ULL,
    0x4699799C49BD6FA6ULL,
    0x2845B2392B6BEC59ULL,
    0x66E12D94F3D95620ULL,
}};

static const fe n_minus_2 = {{
    0xF3B9CAC2FC63254FULL,
    0xBCE6FAADA7179E84ULL,
    0xFFFFFFFFFFFFFFFFULL,
    0xFFFFFFFF00000000ULL,
}};

/* -m^-1 mod 2^64 for the CIOS reduction. p ends in 2^64 - 1, so its value is 1. */
#define P_M0INV 0x0000000000000001ULL
#define N_M0INV 0xCCD1C8AAEE00BC4FULL

/* All-ones when v is non-zero, zero otherwise. */
static u64 mask_nonzero(u64 v)
{
    return (u64)0 - ((v | ((u64)0 - v)) >> 63);
}

/* All-ones when a is zero, for use as a selection mask. */
static u64 mask_zero(const fe *a)
{
    return ~mask_nonzero(a->l[0] | a->l[1] | a->l[2] | a->l[3]);
}

static int fe_is_zero(const fe *a)
{
    return (int)(mask_zero(a) & 1);
}

static void fe_copy(fe *r, const fe *a)
{
    r->l[0] = a->l[0];
    r->l[1] = a->l[1];
    r->l[2] = a->l[2];
    r->l[3] = a->l[3];
}

/* mask all-ones takes a, mask zero takes b. */
static void fe_select(fe *r, const fe *a, const fe *b, u64 mask)
{
    for (int i = 0; i < LIMBS; i++) {
        r->l[i] = (a->l[i] & mask) | (b->l[i] & ~mask);
    }
}

/* r = a * b * R^-1 mod m: the CIOS method, one pass, fixed trip counts. */
static void mont_mul(fe *r, const fe *a, const fe *b, const fe *m, u64 m0inv)
{
    u64 t[6] = {0, 0, 0, 0, 0, 0};

    for (int i = 0; i < LIMBS; i++) {
        u128 c = 0;

        for (int j = 0; j < LIMBS; j++) {
            u128 s = (u128)a->l[j] * b->l[i] + t[j] + c;

            t[j] = (u64)s;
            c = s >> 64;
        }

        u128 s = (u128)t[4] + c;
        t[4] = (u64)s;
        t[5] = (u64)(s >> 64);

        u64 mi = t[0] * m0inv;
        c = ((u128)mi * m->l[0] + t[0]) >> 64;
        for (int j = 1; j < LIMBS; j++) {
            u128 s2 = (u128)mi * m->l[j] + t[j] + c;

            t[j - 1] = (u64)s2;
            c = s2 >> 64;
        }
        s = (u128)t[4] + c;
        t[3] = (u64)s;
        t[4] = t[5] + (u64)(s >> 64);
    }

    /*
     * t[0..4] is below 2m. Subtract m once and keep the difference when there
     * was no borrow, or when the fifth limb is set: a value above 2^256 is
     * brought back below m by that same subtraction.
     */
    u64 d[LIMBS];
    u64 borrow = 0;

    for (int i = 0; i < LIMBS; i++) {
        u128 s = (u128)t[i] - m->l[i] - borrow;

        d[i] = (u64)s;
        borrow = (u64)((s >> 64) & 1);
    }

    u64 take = mask_nonzero(t[4] | (borrow ^ 1));

    for (int i = 0; i < LIMBS; i++) {
        r->l[i] = (d[i] & take) | (t[i] & ~take);
    }
}

/* r = a + b mod m for a, b < m. */
static void mod_add(fe *r, const fe *a, const fe *b, const fe *m)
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
static void mod_sub(fe *r, const fe *a, const fe *b, const fe *m)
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

/* r = a^e in the Montgomery domain. The exponent is a public constant. */
/* a^e in the Montgomery domain, for a full 256-bit exponent: the loop covers
 * every bit, so an exponent whose top bit is clear is read as it is. `rr` is
 * R^2 for `m` (it differs for the field and the scalar modulus), which is how
 * the accumulator starts at the Montgomery form of one. */
static void mod_pow(fe *r, const fe *a, const fe *e, const fe *m, u64 m0inv, const fe *rr)
{
    static const fe one = {{1, 0, 0, 0}};
    fe acc;

    /* The Montgomery form of 1: 1 * R^2 * R^-1. */
    mont_mul(&acc, &one, rr, m, m0inv);
    for (int i = 255; i >= 0; i--) {
        mont_mul(&acc, &acc, &acc, m, m0inv);
        if (((e->l[i >> 6] >> (i & 63)) & 1) != 0) {
            mont_mul(&acc, &acc, a, m, m0inv);
        }
    }
    fe_copy(r, &acc);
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

#define P256_K 0xffffffff00000001ULL

static inline void fe_reduce(fe *r, u64 t[8])
{
    u64 d[LIMBS];
    u64 carry = 0;
    u64 borrow = 0;
    u64 take;

    for (int i = 0; i < LIMBS; i++) {
        const u64 m = t[i];
        const u128 top = (u128)m * P256_K;
        u64 c = 0;
        u64 c2 = 0;

        t[i + 1] = adc(t[i + 1], m << 32, &c);
        t[i + 2] = adc(t[i + 2], m >> 32, &c);
        t[i + 3] = adc(t[i + 3], (u64)top, &c);
        t[i + 4] = adc(t[i + 4], (u64)(top >> 64), &c);
        t[i + 4] = adc(t[i + 4], carry, &c2);
        carry = c + c2;
    }

    for (int i = 0; i < LIMBS; i++) {
        d[i] = sbb(t[LIMBS + i], p_mod.l[i], &borrow);
    }
    take = mask_nonzero(carry | (borrow ^ 1));
    for (int i = 0; i < LIMBS; i++) {
        r->l[i] = (d[i] & take) | (t[LIMBS + i] & ~take);
    }
}

static inline void fe_product(u64 t[8], const fe *a, const fe *b)
{
    u64 lo[LIMBS];
    u64 hi[LIMBS];
    u64 c = 0;

    for (int j = 0; j < LIMBS; j++) {
        const u128 p = (u128)a->l[j] * b->l[0];

        lo[j] = (u64)p;
        hi[j] = (u64)(p >> 64);
    }
    t[0] = lo[0];
    t[1] = adc(lo[1], hi[0], &c);
    t[2] = adc(lo[2], hi[1], &c);
    t[3] = adc(lo[3], hi[2], &c);
    t[4] = hi[3] + c;

    for (int i = 1; i < LIMBS; i++) {
        for (int j = 0; j < LIMBS; j++) {
            const u128 p = (u128)a->l[j] * b->l[i];

            lo[j] = (u64)p;
            hi[j] = (u64)(p >> 64);
        }
        c = 0;
        t[i] = adc(t[i], lo[0], &c);
        t[i + 1] = adc(t[i + 1], lo[1], &c);
        t[i + 2] = adc(t[i + 2], lo[2], &c);
        t[i + 3] = adc(t[i + 3], lo[3], &c);
        t[i + 4] = c;
        c = 0;
        t[i + 1] = adc(t[i + 1], hi[0], &c);
        t[i + 2] = adc(t[i + 2], hi[1], &c);
        t[i + 3] = adc(t[i + 3], hi[2], &c);
        t[i + 4] = adc(t[i + 4], hi[3], &c);
    }
}

static inline void fe_square(u64 t[8], const fe *a)
{
    const u128 p01 = (u128)a->l[0] * a->l[1];
    const u128 p02 = (u128)a->l[0] * a->l[2];
    const u128 p03 = (u128)a->l[0] * a->l[3];
    const u128 p12 = (u128)a->l[1] * a->l[2];
    const u128 p13 = (u128)a->l[1] * a->l[3];
    const u128 p23 = (u128)a->l[2] * a->l[3];
    const u128 p00 = (u128)a->l[0] * a->l[0];
    const u128 p11 = (u128)a->l[1] * a->l[1];
    const u128 p22 = (u128)a->l[2] * a->l[2];
    const u128 p33 = (u128)a->l[3] * a->l[3];
    u64 c = 0;

    t[1] = (u64)p01;
    t[2] = adc((u64)p02, (u64)(p01 >> 64), &c);
    t[3] = adc((u64)p03, (u64)(p02 >> 64), &c);
    t[4] = (u64)(p03 >> 64) + c;
    c = 0;
    t[3] = adc(t[3], (u64)p12, &c);
    t[4] = adc(t[4], (u64)(p12 >> 64), &c);
    t[5] = c;
    c = 0;
    t[4] = adc(t[4], (u64)p13, &c);
    t[5] = adc(t[5], (u64)(p13 >> 64), &c);
    t[6] = c;
    c = 0;
    t[5] = adc(t[5], (u64)p23, &c);
    t[6] = adc(t[6], (u64)(p23 >> 64), &c);

    t[7] = t[6] >> 63;
    t[6] = (t[6] << 1) | (t[5] >> 63);
    t[5] = (t[5] << 1) | (t[4] >> 63);
    t[4] = (t[4] << 1) | (t[3] >> 63);
    t[3] = (t[3] << 1) | (t[2] >> 63);
    t[2] = (t[2] << 1) | (t[1] >> 63);
    t[1] = t[1] << 1;

    c = 0;
    t[0] = (u64)p00;
    t[1] = adc(t[1], (u64)(p00 >> 64), &c);
    t[2] = adc(t[2], (u64)p11, &c);
    t[3] = adc(t[3], (u64)(p11 >> 64), &c);
    t[4] = adc(t[4], (u64)p22, &c);
    t[5] = adc(t[5], (u64)(p22 >> 64), &c);
    t[6] = adc(t[6], (u64)p33, &c);
    t[7] = adc(t[7], (u64)(p33 >> 64), &c);
}

static void fe_mul(fe *r, const fe *a, const fe *b)
{
    u64 t[8];

    fe_product(t, a, b);
    fe_reduce(r, t);
}

static void fe_sqr(fe *r, const fe *a)
{
    u64 t[8];

    fe_square(t, a);
    fe_reduce(r, t);
}

static inline void sc_reduce(fe *r, u64 t[8])
{
    u64 d[LIMBS];
    u64 carry = 0;
    u64 borrow = 0;
    u64 take;

    for (int i = 0; i < LIMBS; i++) {
        const u64 m = t[i] * N_M0INV;
        const u128 p0 = (u128)m * n_mod.l[0];
        const u128 p1 = (u128)m * n_mod.l[1];
        const u128 p2 = (u128)m * n_mod.l[2];
        const u128 p3 = (u128)m * n_mod.l[3];
        u64 c = 0;
        u64 low;
        u64 high;

        t[i] = adc(t[i], (u64)p0, &c);
        t[i + 1] = adc(t[i + 1], (u64)p1, &c);
        t[i + 2] = adc(t[i + 2], (u64)p2, &c);
        t[i + 3] = adc(t[i + 3], (u64)p3, &c);
        low = c;
        c = 0;
        t[i + 1] = adc(t[i + 1], (u64)(p0 >> 64), &c);
        t[i + 2] = adc(t[i + 2], (u64)(p1 >> 64), &c);
        t[i + 3] = adc(t[i + 3], (u64)(p2 >> 64), &c);
        t[i + 4] = adc(t[i + 4], (u64)(p3 >> 64), &c);
        high = c;
        c = 0;
        t[i + 4] = adc(t[i + 4], low + carry, &c);
        carry = high + c;
    }

    for (int i = 0; i < LIMBS; i++) {
        d[i] = sbb(t[LIMBS + i], n_mod.l[i], &borrow);
    }
    take = mask_nonzero(carry | (borrow ^ 1));
    for (int i = 0; i < LIMBS; i++) {
        r->l[i] = (d[i] & take) | (t[LIMBS + i] & ~take);
    }
}

static void fe_add(fe *r, const fe *a, const fe *b)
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
        d[i] = sbb(s[i], p_mod.l[i], &borrow);
    }
    take = (u64)0 - (carry | (borrow ^ 1));
    for (int i = 0; i < LIMBS; i++) {
        r->l[i] = (d[i] & take) | (s[i] & ~take);
    }
}

static void fe_sub(fe *r, const fe *a, const fe *b)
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
        r->l[i] = adc(d[i], p_mod.l[i] & mask, &carry);
    }
}

static void fe_double(fe *r, const fe *a)
{
    fe_add(r, a, a);
}

static void fe_triple(fe *r, const fe *a)
{
    fe d;

    fe_double(&d, a);
    fe_add(r, &d, a);
}

static void fe_to_mont(fe *r, const fe *a)
{
    mont_mul(r, a, &rr_p, &p_mod, P_M0INV);
}

static void fe_from_mont(fe *r, const fe *a)
{
    static const fe one = {{1, 0, 0, 0}};

    mont_mul(r, a, &one, &p_mod, P_M0INV);
}

static void fe_sqr_n(fe *r, const fe *a, int n)
{
    fe_sqr(r, a);
    for (int i = 1; i < n; i++) {
        fe_sqr(r, r);
    }
}

static void fe_inv(fe *r, const fe *a)
{
    fe x, x2, x3, x6, x12, x15, x30, x32, t;

    fe_copy(&x, a);
    fe_sqr(&t, &x);
    fe_mul(&x2, &t, &x);
    fe_sqr(&t, &x2);
    fe_mul(&x3, &t, &x);
    fe_sqr_n(&t, &x3, 3);
    fe_mul(&x6, &t, &x3);
    fe_sqr_n(&t, &x6, 6);
    fe_mul(&x12, &t, &x6);
    fe_sqr_n(&t, &x12, 3);
    fe_mul(&x15, &t, &x3);
    fe_sqr_n(&t, &x15, 15);
    fe_mul(&x30, &t, &x15);
    fe_sqr_n(&t, &x30, 2);
    fe_mul(&x32, &t, &x2);

    fe_sqr_n(&t, &x32, 32);
    fe_mul(&t, &t, &x);
    fe_sqr_n(&t, &t, 128);
    fe_mul(&t, &t, &x32);
    fe_sqr_n(&t, &t, 32);
    fe_mul(&t, &t, &x32);
    fe_sqr_n(&t, &t, 30);
    fe_mul(&t, &t, &x30);
    fe_sqr_n(&t, &t, 2);
    fe_mul(r, &t, &x);

    cc_clear(sizeof(x), &x);
    cc_clear(sizeof(x2), &x2);
    cc_clear(sizeof(x3), &x3);
    cc_clear(sizeof(x6), &x6);
    cc_clear(sizeof(x12), &x12);
    cc_clear(sizeof(x15), &x15);
    cc_clear(sizeof(x30), &x30);
    cc_clear(sizeof(x32), &x32);
    cc_clear(sizeof(t), &t);
}

static void sc_mul(fe *r, const fe *a, const fe *b)
{
    u64 t[8];

    fe_product(t, a, b);
    sc_reduce(r, t);
}

static void sc_sqr(fe *r, const fe *a)
{
    u64 t[8];

    fe_square(t, a);
    sc_reduce(r, t);
}

static void sc_add(fe *r, const fe *a, const fe *b)
{
    mod_add(r, a, b, &n_mod);
}

static void sc_to_mont(fe *r, const fe *a)
{
    sc_mul(r, a, &rr_n);
}

static void sc_from_mont(fe *r, const fe *a)
{
    static const fe one = {{1, 0, 0, 0}};

    sc_mul(r, a, &one);
}

int ccp256_field_matches(const uint64_t a[4], const uint64_t b[4])
{
    fe x, y, want, got;
    u64 diff = 0;

    for (int i = 0; i < LIMBS; i++) {
        x.l[i] = a[i];
        y.l[i] = b[i];
    }
    mod_sub(&x, &x, &p_mod, &p_mod);
    mod_sub(&y, &y, &p_mod, &p_mod);
    mont_mul(&want, &x, &y, &p_mod, P_M0INV);
    fe_mul(&got, &x, &y);
    for (int i = 0; i < LIMBS; i++) {
        diff |= want.l[i] ^ got.l[i];
    }
    mont_mul(&want, &x, &x, &p_mod, P_M0INV);
    fe_sqr(&got, &x);
    for (int i = 0; i < LIMBS; i++) {
        diff |= want.l[i] ^ got.l[i];
    }
    mod_add(&want, &x, &y, &p_mod);
    fe_add(&got, &x, &y);
    for (int i = 0; i < LIMBS; i++) {
        diff |= want.l[i] ^ got.l[i];
    }
    mod_sub(&want, &x, &y, &p_mod);
    fe_sub(&got, &x, &y);
    for (int i = 0; i < LIMBS; i++) {
        diff |= want.l[i] ^ got.l[i];
    }
    mod_sub(&x, &x, &n_mod, &n_mod);
    mod_sub(&y, &y, &n_mod, &n_mod);
    mont_mul(&want, &x, &y, &n_mod, N_M0INV);
    sc_mul(&got, &x, &y);
    for (int i = 0; i < LIMBS; i++) {
        diff |= want.l[i] ^ got.l[i];
    }
    mont_mul(&want, &y, &y, &n_mod, N_M0INV);
    sc_sqr(&got, &y);
    for (int i = 0; i < LIMBS; i++) {
        diff |= want.l[i] ^ got.l[i];
    }
    return diff == 0;
}

static void sc_inv_mont(fe *r, const fe *a)
{
    static const fe one = {{1, 0, 0, 0}};
    fe table[16], acc;

    sc_to_mont(&table[0], &one);
    fe_copy(&table[1], a);
    for (int i = 2; i < 16; i++) {
        sc_mul(&table[i], &table[i - 1], a);
    }

    fe_copy(&acc, &table[0]);
    for (int i = 63; i >= 0; i--) {
        const u64 digit = (n_minus_2.l[i >> 4] >> (4 * (i & 15))) & 15;

        sc_sqr(&acc, &acc);
        sc_sqr(&acc, &acc);
        sc_sqr(&acc, &acc);
        sc_sqr(&acc, &acc);
        if (digit != 0) {
            sc_mul(&acc, &acc, &table[digit]);
        }
    }
    fe_copy(r, &acc);
    cc_clear(sizeof(table), table);
    cc_clear(sizeof(acc), &acc);
}

/* r = a^-1 mod n for 0 < a < n, by Fermat: a^(n-2). */
static void sc_inv(fe *r, const fe *a)
{
    fe am, rm;

    sc_to_mont(&am, a);
    sc_inv_mont(&rm, &am);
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

/* Big-endian 32 bytes in, four little-endian limbs out. */
static void bytes_to_fe(fe *r, const unsigned char in[32])
{
    for (int i = 0; i < LIMBS; i++) {
        const unsigned char *p = in + (3 - i) * 8;

        r->l[i] = ((u64)p[0] << 56) | ((u64)p[1] << 48) | ((u64)p[2] << 40) | ((u64)p[3] << 32) |
                  ((u64)p[4] << 24) | ((u64)p[5] << 16) | ((u64)p[6] << 8) | (u64)p[7];
    }
}

static void fe_to_bytes(unsigned char out[32], const fe *a)
{
    for (int i = 0; i < LIMBS; i++) {
        u64 v = a->l[3 - i];

        out[i * 8 + 0] = (unsigned char)(v >> 56);
        out[i * 8 + 1] = (unsigned char)(v >> 48);
        out[i * 8 + 2] = (unsigned char)(v >> 40);
        out[i * 8 + 3] = (unsigned char)(v >> 32);
        out[i * 8 + 4] = (unsigned char)(v >> 24);
        out[i * 8 + 5] = (unsigned char)(v >> 16);
        out[i * 8 + 6] = (unsigned char)(v >> 8);
        out[i * 8 + 7] = (unsigned char)v;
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
    static const fe one = {{1, 0, 0, 0}};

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
static u64 pj_add_general(pj *r, const pj *a, const pj *b)
{
    fe z1z1, z2z2, u1, u2, s1, s2, h, i, j, rr, v, t, x3, y3, z3;
    u64 same;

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
    same = mask_zero(&h) & mask_zero(&rr);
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
    return same;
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

    eq = pj_add_general(&sum, a, b);
    pj_double(&dbl, a);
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

#define P256_WINDOW 5
#define P256_TABLE 17
#define P256_WINDOWS 52

static void pj_add_distinct(pj *r, const pj *a, const pj *b)
{
    pj sum;
    const u64 inf_a = mask_zero(&a->z);
    const u64 inf_b = mask_zero(&b->z);

    (void)pj_add_general(&sum, a, b);
    fe_select(&sum.x, &b->x, &sum.x, inf_a);
    fe_select(&sum.y, &b->y, &sum.y, inf_a);
    fe_select(&sum.z, &b->z, &sum.z, inf_a);
    fe_select(&sum.x, &a->x, &sum.x, inf_b);
    fe_select(&sum.y, &a->y, &sum.y, inf_b);
    fe_select(&sum.z, &a->z, &sum.z, inf_b);
    *r = sum;
}

static void p256_mul(pj *r, const fe *scalar, const pj *p)
{
    pj table[P256_TABLE], acc, pick;
    fe k, zero, neg;

    mod_sub(&k, scalar, &n_mod, &n_mod);
    memset(&zero, 0, sizeof(zero));
    pj_set_infinity(&table[0]);
    table[1] = *p;
    for (int i = 2; i < P256_TABLE - 1; i += 2) {
        pj_double(&table[i], &table[i / 2]);
        pj_add(&table[i + 1], &table[i], p);
    }
    pj_double(&table[P256_TABLE - 1], &table[(P256_TABLE - 1) / 2]);

    pj_set_infinity(&acc);
    for (int i = P256_WINDOWS - 1; i >= 0; i--) {
        const int pos = P256_WINDOW * i - 1;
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

        if (i != P256_WINDOWS - 1) {
            for (int j = 0; j < P256_WINDOW; j++) {
                pj_double(&acc, &acc);
            }
        }
        memset(&pick, 0, sizeof(pick));
        for (u64 e = 0; e < P256_TABLE; e++) {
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

static void p256_mul_base(pj *r, const fe *k)
{
    pj acc;
    fe s, x, y;

    mod_sub(&s, k, &n_mod, &n_mod);
    pj_set_infinity(&acc);
    for (int i = 0; i < CCP256_BASE_WINDOWS; i++) {
        const u64 digit = (s.l[i >> 4] >> (4 * (i & 15))) & 15;

        memset(&x, 0, sizeof(x));
        memset(&y, 0, sizeof(y));
        for (u64 e = 1; e <= CCP256_BASE_ENTRIES; e++) {
            const u64 mask = (u64)0 - (((e ^ digit) - 1) >> 63);
            const uint64_t *entry = ccp256_base_table[i][e - 1];

            for (int w = 0; w < LIMBS; w++) {
                x.l[w] |= entry[w] & mask;
                y.l[w] |= entry[LIMBS + w] & mask;
            }
        }
        pj_add_affine(&acc, &acc, &x, &y, (u64)0 - ((digit - 1) >> 63));
    }

    *r = acc;
    cc_clear(sizeof(acc), &acc);
    cc_clear(sizeof(s), &s);
    cc_clear(sizeof(x), &x);
    cc_clear(sizeof(y), &y);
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
static int pub_decode(pj *q, const unsigned char pub[CCEC_P256_PUBKEY_NBYTES])
{
    fe x, y, lhs, rhs, t, u, bm;

    bytes_to_fe(&x, pub);
    bytes_to_fe(&y, pub + 32);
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

/* h mod n for a 32-byte big-endian hash: h < 2^256 < 2n, so one subtraction. */
static void hash_to_scalar(fe *r, const unsigned char h[32])
{
    fe t;

    bytes_to_fe(&t, h);
    mod_sub(r, &t, &n_mod, &n_mod);
}

static void hmac_sha256(unsigned char out[32], const unsigned char *key, size_t key_len,
                        const unsigned char *data, size_t data_len)
{
    const struct ccdigest_info *di = ccsha256_di();

    cchmac(di, key_len, key, data_len, data, out);
}

/*
 * RFC 6979 section 3.2: the deterministic nonce for key d and hash h, with
 * `extra` (when non-NULL) appended as section 3.6's additional data.
 */
static void rfc6979_nonce(fe *k, const fe *d, const fe *h, const unsigned char *extra)
{
    unsigned char v[32], kk[32], buf[32 + 1 + 32 + 32 + 32];
    unsigned char dx[32], hx[32];

    fe_to_bytes(dx, d);
    fe_to_bytes(hx, h);

    memset(v, 0x01, sizeof(v));
    memset(kk, 0x00, sizeof(kk));

    for (int round = 0; round < 2; round++) {
        size_t n = 0;

        memcpy(buf + n, v, 32);
        n += 32;
        buf[n] = (unsigned char)(round == 0 ? 0x00 : 0x01);
        n += 1;
        memcpy(buf + n, dx, 32);
        n += 32;
        memcpy(buf + n, hx, 32);
        n += 32;
        if (extra != NULL) {
            memcpy(buf + n, extra, 32);
            n += 32;
        }

        hmac_sha256(kk, kk, sizeof(kk), buf, n);
        hmac_sha256(v, kk, sizeof(kk), v, sizeof(v));
    }

    /* T is one block here: hlen == qlen == 256 bits. */
    for (int tries = 0; tries < 64; tries++) {
        hmac_sha256(v, kk, sizeof(kk), v, sizeof(v));
        bytes_to_fe(k, v);
        if (fe_is_zero(k) == 0 && limbs_ge(k, &n_mod) == 0) {
            break;
        }
        buf[0] = 0x00;
        memcpy(buf + 1, v, 32);
        hmac_sha256(kk, kk, sizeof(kk), buf, 33);
        hmac_sha256(v, kk, sizeof(kk), v, sizeof(v));
    }

    cc_clear(sizeof(v), v);
    cc_clear(sizeof(kk), kk);
    cc_clear(sizeof(buf), buf);
    cc_clear(sizeof(dx), dx);
    cc_clear(sizeof(hx), hx);
}

size_t ccec_p256_pubkey_nbytes(void)
{
    return CCEC_P256_PUBKEY_NBYTES;
}

size_t ccec_p256_privkey_nbytes(void)
{
    return CCEC_P256_PRIVKEY_NBYTES;
}

int ccp256_keygen(unsigned char pub[CCEC_P256_PUBKEY_NBYTES],
                  unsigned char priv[CCEC_P256_PRIVKEY_NBYTES],
                  const unsigned char random32[CCEC_P256_PRIVKEY_NBYTES])
{
    fe d, x, y;
    pj q;

    bytes_to_fe(&d, random32);
    mod_sub(&d, &d, &n_mod, &n_mod);
    if (fe_is_zero(&d) != 0) {
        d.l[0] = 1;
    }

    p256_mul_base(&q, &d);
    if (pj_is_infinity(&q) != 0) {
        return -1;
    }

    pj_affine(&x, &y, &q);
    fe_from_mont(&x, &x);
    fe_from_mont(&y, &y);
    fe_to_bytes(priv, &d);
    fe_to_bytes(pub, &x);
    fe_to_bytes(pub + 32, &y);

    cc_clear(sizeof(d), &d);
    return 0;
}

/* ---- SEC1 points and the scalar field (ccspake, ccsae, cckg) ---- */

static int point_encode(unsigned char out[CCEC_P256_POINT_NBYTES], const pj *a)
{
    fe x, y;

    if (pj_is_infinity(a) != 0) {
        return -1;
    }
    pj_affine(&x, &y, a);
    fe_from_mont(&x, &x);
    fe_from_mont(&y, &y);
    out[0] = 0x04;
    fe_to_bytes(out + 1, &x);
    fe_to_bytes(out + 1 + CCEC_P256_PRIVKEY_NBYTES, &y);
    cc_clear(sizeof(x), &x);
    cc_clear(sizeof(y), &y);
    return 0;
}

static int point_decode(pj *q, const unsigned char in[CCEC_P256_POINT_NBYTES])
{
    if (in[0] != 0x04) {
        return -1;
    }
    return pub_decode(q, in + 1);
}

int ccp256_point_add(unsigned char out[CCEC_P256_POINT_NBYTES],
                     const unsigned char a[CCEC_P256_POINT_NBYTES],
                     const unsigned char b[CCEC_P256_POINT_NBYTES])
{
    pj p, q, r;
    int rc;

    if (point_decode(&p, a) != 0 || point_decode(&q, b) != 0) {
        return -1;
    }
    pj_add(&r, &p, &q);
    rc = point_encode(out, &r);
    cc_clear(sizeof(r), &r);
    return rc;
}

int ccp256_point_neg(unsigned char out[CCEC_P256_POINT_NBYTES],
                     const unsigned char a[CCEC_P256_POINT_NBYTES])
{
    pj q, r;
    fe zero;

    if (point_decode(&q, a) != 0) {
        return -1;
    }
    memset(&zero, 0, sizeof(zero));
    mod_sub(&q.y, &zero, &q.y, &p_mod);
    r = q;
    cc_clear(sizeof(q), &q);
    return point_encode(out, &r);
}

int ccp256_point_mul(unsigned char out[CCEC_P256_POINT_NBYTES],
                     const unsigned char k[CCEC_P256_PRIVKEY_NBYTES],
                     const unsigned char p[CCEC_P256_POINT_NBYTES])
{
    pj q, r;
    fe s;
    int rc;

    if (point_decode(&q, p) != 0) {
        return -1;
    }
    hash_to_scalar(&s, k);
    p256_mul(&r, &s, &q);
    rc = point_encode(out, &r);
    cc_clear(sizeof(r), &r);
    cc_clear(sizeof(s), &s);
    return rc;
}

int ccp256_point_mul_base(unsigned char out[CCEC_P256_POINT_NBYTES],
                          const unsigned char k[CCEC_P256_PRIVKEY_NBYTES])
{
    pj r;
    fe s;
    int rc;

    hash_to_scalar(&s, k);
    p256_mul_base(&r, &s);
    rc = point_encode(out, &r);
    cc_clear(sizeof(r), &r);
    cc_clear(sizeof(s), &s);
    return rc;
}

int ccp256_point_valid(const unsigned char p[CCEC_P256_POINT_NBYTES])
{
    pj q;

    if (point_decode(&q, p) != 0) {
        return -1;
    }
    return 0;
}

int ccp256_scalar_add(unsigned char out[32], const unsigned char a[32], const unsigned char b[32])
{
    fe x, y, r;

    hash_to_scalar(&x, a);
    hash_to_scalar(&y, b);
    sc_add(&r, &x, &y);
    fe_to_bytes(out, &r);
    return 0;
}

int ccp256_scalar_sub(unsigned char out[32], const unsigned char a[32], const unsigned char b[32])
{
    fe x, y, r;

    hash_to_scalar(&x, a);
    hash_to_scalar(&y, b);
    mod_sub(&r, &x, &y, &n_mod);
    fe_to_bytes(out, &r);
    return 0;
}

int ccp256_scalar_mul(unsigned char out[32], const unsigned char a[32], const unsigned char b[32])
{
    fe x, y, r, xm, ym, rm;

    hash_to_scalar(&x, a);
    hash_to_scalar(&y, b);
    sc_to_mont(&xm, &x);
    sc_to_mont(&ym, &y);
    sc_mul(&rm, &xm, &ym);
    sc_from_mont(&r, &rm);
    fe_to_bytes(out, &r);
    cc_clear(sizeof(xm), &xm);
    cc_clear(sizeof(ym), &ym);
    cc_clear(sizeof(rm), &rm);
    return 0;
}

int ccp256_scalar_inv(unsigned char out[32], const unsigned char a[32])
{
    fe x, r;

    hash_to_scalar(&x, a);
    if (fe_is_zero(&x) != 0) {
        return -1;
    }
    sc_inv(&r, &x);
    fe_to_bytes(out, &r);
    cc_clear(sizeof(r), &r);
    return 0;
}

void ccp256_scalar_reduce(unsigned char out[32], const unsigned char in[32])
{
    fe r;

    hash_to_scalar(&r, in);
    fe_to_bytes(out, &r);
}

int ccp256_ecdh(unsigned char out[CCEC_P256_HASH_NBYTES],
                const unsigned char pub[CCEC_P256_PUBKEY_NBYTES],
                const unsigned char priv[CCEC_P256_PRIVKEY_NBYTES])
{
    fe d, x, y;
    pj q, r;
    int rc = -1;

    bytes_to_fe(&d, priv);
    if (fe_is_zero(&d) != 0 || limbs_ge(&d, &n_mod) != 0) {
        goto out;
    }
    if (pub_decode(&q, pub) != 0) {
        goto out;
    }

    p256_mul(&r, &d, &q);
    if (pj_is_infinity(&r) != 0) {
        goto out;
    }

    pj_affine(&x, &y, &r);
    fe_from_mont(&x, &x);
    fe_to_bytes(out, &x);
    rc = 0;

out:
    cc_clear(sizeof(d), &d);
    cc_clear(sizeof(x), &x);
    cc_clear(sizeof(y), &y);
    cc_clear(sizeof(r), &r);
    return rc;
}

int ccp256_ecdsa_sign(unsigned char r[CCEC_P256_HASH_NBYTES],
                      unsigned char s[CCEC_P256_HASH_NBYTES],
                      const unsigned char msg_hash32[CCEC_P256_HASH_NBYTES],
                      const unsigned char priv[CCEC_P256_PRIVKEY_NBYTES],
                      const unsigned char nonce32[CCEC_P256_PRIVKEY_NBYTES])
{
    fe d, h, k, rp, sp, t, kinv, dm, hm, rm, tm, x, y;
    pj R;
    int rc = -1;

    bytes_to_fe(&d, priv);
    if (fe_is_zero(&d) != 0 || limbs_ge(&d, &n_mod) != 0) {
        goto out;
    }
    hash_to_scalar(&h, msg_hash32);
    rfc6979_nonce(&k, &d, &h, nonce32);

    p256_mul_base(&R, &k);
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
    sc_inv_mont(&kinv, &tm);
    sc_mul(&sp, &kinv, &t);
    sc_from_mont(&sp, &sp);
    if (fe_is_zero(&sp) != 0) {
        goto out;
    }

    fe_to_bytes(r, &rp);
    fe_to_bytes(s, &sp);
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

int ccp256_ecdsa_verify(const unsigned char r[CCEC_P256_HASH_NBYTES],
                        const unsigned char s[CCEC_P256_HASH_NBYTES],
                        const unsigned char msg_hash32[CCEC_P256_HASH_NBYTES],
                        const unsigned char pub[CCEC_P256_PUBKEY_NBYTES])
{
    fe rp, sp, h, w, u1m, u2m, u1, u2, x, y, hm, wm, t;
    pj q, a, b, sum;

    bytes_to_fe(&rp, r);
    bytes_to_fe(&sp, s);
    if (fe_is_zero(&rp) != 0 || limbs_ge(&rp, &n_mod) != 0) {
        return -1;
    }
    if (fe_is_zero(&sp) != 0 || limbs_ge(&sp, &n_mod) != 0) {
        return -1;
    }
    if (pub_decode(&q, pub) != 0) {
        return -1;
    }
    hash_to_scalar(&h, msg_hash32);

    sc_inv(&w, &sp);
    sc_to_mont(&hm, &h);
    sc_to_mont(&wm, &w);
    sc_mul(&u1m, &hm, &wm);
    sc_from_mont(&u1, &u1m);
    sc_to_mont(&t, &rp);
    sc_mul(&u2m, &t, &wm);
    sc_from_mont(&u2, &u2m);

    p256_mul_base(&a, &u1);
    p256_mul(&b, &u2, &q);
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

/*
 * ---- Hash to curve (RFC 9380) -------------------------------------------
 *
 * Section 8.2's suite P256_XMD:SHA-256_SSWU_RO_ and its non-uniform sibling:
 * expand_message_xmd over SHA-256 with L = 48 (p is 256 bits, k = 128), and
 * the simplified SWU map of section 6.6.2 with Z = -10. P-256 has A = -3 and
 * h_eff = 1, so the map needs no isogeny and the sum needs no cofactor step.
 * The constants the map wants are derived from the curve here rather than
 * written out, so they cannot drift from it.
 */

#define H2C_HASH 32
#define H2C_L 48
#define H2C_LEN (2 * H2C_L)
#define H2C_BLOCK 64
#define H2C_DST_MAX 255

/* Z = -10, the map's parameter, as a plain field element. */
static const fe h2c_z = {
    {0xfffffffffffffff5ULL, 0x00000000ffffffffULL, 0x0000000000000000ULL, 0xffffffff00000001ULL}};

/* (p + 1) / 4, the square root exponent, because p = 3 mod 4. */
static const fe h2c_sqrt_exp = {
    {0x0000000000000000ULL, 0x0000000040000000ULL, 0x4000000000000000ULL, 0x3fffffffc0000000ULL}};

/* 2^256 mod p, the weight of a 48-byte field element's top half. */
static const unsigned char h2c_hi_weight[32] = {
    0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xfe, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01};
static const fe h2c_three = {{0x03ULL, 0, 0, 0}};

/* Section 5.3.1 with SHA-256: `out_len` uniform bytes, or -1 for a long tag. */
static int h2c_expand_xmd(unsigned char *out, size_t out_len, const void *msg, size_t msg_len,
                          const void *dst, size_t dst_len)
{
    const unsigned char l_i_b_str[2] = {(unsigned char)(out_len >> 8), (unsigned char)out_len};
    static const unsigned char tag_zero[1] = {0};
    const struct ccdigest_info *di = ccsha256_di();
    unsigned char dst_prime[H2C_DST_MAX + 1];
    unsigned char z_pad[H2C_BLOCK];
    unsigned char b0[H2C_HASH];
    unsigned char prev[H2C_HASH];
    unsigned char block[H2C_HASH];
    size_t ell = (out_len + H2C_HASH - 1) / H2C_HASH;
    ccdigest_di_decl(di, ctx);

    if (dst_len > H2C_DST_MAX || out_len == 0 || out_len > 0xffff) {
        return -1;
    }
    memset(z_pad, 0, sizeof(z_pad));
    if (dst_len != 0) {
        memcpy(dst_prime, dst, dst_len);
    }
    dst_prime[dst_len] = (unsigned char)dst_len;

    /* b_0 = H(Z_pad || msg || I2OSP(len_in_bytes, 2) || I2OSP(0, 1) || DST') */
    ccdigest_init(di, ctx);
    ccdigest_update(di, ctx, sizeof(z_pad), z_pad);
    if (msg_len != 0) {
        ccdigest_update(di, ctx, msg_len, msg);
    }
    ccdigest_update(di, ctx, sizeof(l_i_b_str), l_i_b_str);
    ccdigest_update(di, ctx, sizeof(tag_zero), tag_zero);
    ccdigest_update(di, ctx, dst_len + 1, dst_prime);
    ccdigest_final(di, ctx, b0);

    memcpy(prev, b0, H2C_HASH);
    for (size_t i = 1; i <= ell; i++) {
        unsigned char index = (unsigned char)i;
        unsigned char input[H2C_HASH];

        if (i == 1) {
            memcpy(input, b0, H2C_HASH);
        }
        else {
            for (size_t j = 0; j < H2C_HASH; j++) {
                input[j] = (unsigned char)(b0[j] ^ prev[j]);
            }
        }
        ccdigest_init(di, ctx);
        ccdigest_update(di, ctx, sizeof(input), input);
        ccdigest_update(di, ctx, sizeof(index), &index);
        ccdigest_update(di, ctx, dst_len + 1, dst_prime);
        ccdigest_final(di, ctx, block);
        memcpy(prev, block, H2C_HASH);
        {
            size_t off = (i - 1) * H2C_HASH;
            size_t take = (out_len - off < H2C_HASH) ? out_len - off : H2C_HASH;

            memcpy(out + off, block, take);
        }
    }
    return 0;
}

/* Section 5.2: OS2IP(48 bytes) mod p, as a Montgomery field element. */
static void h2c_field(fe *out, const unsigned char in[H2C_L])
{
    unsigned char hi[32] = {0};
    fe h, l, r;

    memcpy(hi + 16, in, 16);
    bytes_to_fe(&h, hi);
    fe_to_mont(&h, &h);
    bytes_to_fe(&r, h2c_hi_weight);
    fe_to_mont(&r, &r);
    fe_mul(&h, &h, &r);
    bytes_to_fe(&l, in + 16);
    fe_to_mont(&l, &l);
    fe_add(out, &h, &l);
}

/* 1 and the square root when `a` has one, 0 otherwise; p = 3 mod 4. */
static int h2c_sqrt(fe *r, const fe *a)
{
    fe check;

    mod_pow(r, a, &h2c_sqrt_exp, &p_mod, P_M0INV, &rr_p);
    fe_sqr(&check, r);
    fe_sub(&check, &check, a);
    return (fe_is_zero(&check) != 0) ? 1 : 0;
}

/* Section 4.1 for a prime field: the low bit of the canonical form. */
static int h2c_sgn0(const fe *a)
{
    fe t;

    fe_from_mont(&t, a);
    return (int)(t.l[0] & 1u);
}

/* g(x) = x^3 - 3x + B, for the curve's own B. */
static void h2c_g(fe *r, const fe *x, const fe *three, const fe *b)
{
    fe t, three_x;

    fe_sqr(&t, x);
    fe_mul(&t, &t, x);
    fe_mul(&three_x, three, x);
    fe_sub(&t, &t, &three_x);
    fe_add(r, &t, b);
}

/* Section 6.6.2's map, with A = -3, so -B/A = B/3 and B/(Z A) = -B/(3 Z). */
static void h2c_map(pj *out, const fe *u)
{
    fe z, neg_z, u2, z2, tv1, c1, c2, three, b, one, x1, x2, gx, y, t;
    int square;

    fe_to_mont(&three, &h2c_three);
    fe_to_mont(&b, &curve_b);
    fe_inv(&t, &three);
    fe_mul(&c1, &b, &t); /* B/3 */
    fe_to_mont(&z, &h2c_z);
    memset(&neg_z, 0, sizeof(neg_z));
    fe_sub(&neg_z, &neg_z, &z);
    fe_inv(&t, &neg_z);
    fe_mul(&c2, &c1, &t); /* B/(Z A) */
    pj_mont_one(&one);

    /* tv1 = 1/(Z^2 u^4 + Z u^2), and 0 exactly where that is 0. */
    fe_sqr(&u2, u);
    fe_sqr(&z2, &z);
    fe_mul(&tv1, &z2, &u2);
    fe_mul(&tv1, &tv1, &u2);
    fe_mul(&t, &z, &u2);
    fe_add(&tv1, &tv1, &t);
    fe_inv(&tv1, &tv1);

    fe_add(&t, &tv1, &one);
    fe_mul(&x1, &c1, &t);
    if (fe_is_zero(&tv1) != 0) {
        fe_copy(&x1, &c2);
    }

    h2c_g(&gx, &x1, &three, &b);
    square = h2c_sqrt(&y, &gx);
    if (square == 0) {
        fe_mul(&x2, &z, &u2);
        fe_mul(&x2, &x2, &x1);
        h2c_g(&gx, &x2, &three, &b);
        fe_copy(&x1, &x2);
        (void)h2c_sqrt(&y, &gx);
    }
    if (h2c_sgn0(u) != h2c_sgn0(&y)) {
        memset(&t, 0, sizeof(t));
        fe_sub(&y, &t, &y);
    }
    fe_copy(&out->x, &x1);
    fe_copy(&out->y, &y);
    pj_mont_one(&out->z);
}

static void h2c_encode(const pj *q, uint8_t out[CCH2C_P256_POINT_NBYTES])
{
    fe x, y;

    pj_affine(&x, &y, q);
    fe_from_mont(&x, &x);
    fe_from_mont(&y, &y);
    out[0] = 0x04;
    fe_to_bytes(out + 1, &x);
    fe_to_bytes(out + 33, &y);
}

int cch2c_p256_hash_to_field(const void *dst, size_t dst_len, const void *msg, size_t msg_len,
                             uint8_t u0[CCH2C_P256_FIELD_NBYTES],
                             uint8_t u1[CCH2C_P256_FIELD_NBYTES])
{
    unsigned char uniform[H2C_LEN];
    fe a, b;

    if (u0 == NULL || u1 == NULL) {
        return -1;
    }
    if (h2c_expand_xmd(uniform, sizeof(uniform), msg, msg_len, dst, dst_len) != 0) {
        return -1;
    }
    h2c_field(&a, uniform);
    h2c_field(&b, uniform + H2C_L);
    fe_from_mont(&a, &a);
    fe_from_mont(&b, &b);
    fe_to_bytes(u0, &a);
    fe_to_bytes(u1, &b);
    cc_clear(sizeof(uniform), uniform);
    return 0;
}

int cch2c_p256_map_to_curve(const uint8_t u[CCH2C_P256_FIELD_NBYTES],
                            uint8_t out[CCH2C_P256_POINT_NBYTES])
{
    pj q;
    fe um;

    if (u == NULL || out == NULL) {
        return -1;
    }
    bytes_to_fe(&um, u);
    fe_to_mont(&um, &um);
    h2c_map(&q, &um);
    h2c_encode(&q, out);
    return 0;
}

int cch2c_p256_hash_to_curve(const void *dst, size_t dst_len, const void *msg, size_t msg_len,
                             uint8_t out[CCH2C_P256_POINT_NBYTES])
{
    uint8_t u0[CCH2C_P256_FIELD_NBYTES], u1[CCH2C_P256_FIELD_NBYTES];
    fe a, b;
    pj q0, q1, sum;

    if (out == NULL || cch2c_p256_hash_to_field(dst, dst_len, msg, msg_len, u0, u1) != 0) {
        return -1;
    }
    bytes_to_fe(&a, u0);
    fe_to_mont(&a, &a);
    bytes_to_fe(&b, u1);
    fe_to_mont(&b, &b);
    h2c_map(&q0, &a);
    h2c_map(&q1, &b);
    pj_add(&sum, &q0, &q1);
    if (pj_is_infinity(&sum) != 0) {
        return -1;
    }
    h2c_encode(&sum, out);
    return 0;
}

int cch2c_p256_encode_to_curve(const void *dst, size_t dst_len, const void *msg, size_t msg_len,
                               uint8_t out[CCH2C_P256_POINT_NBYTES])
{
    unsigned char uniform[H2C_L];
    fe a;
    pj q;

    /* One field element, so the expansion is L bytes and not 2 L. */
    if (out == NULL || h2c_expand_xmd(uniform, sizeof(uniform), msg, msg_len, dst, dst_len) != 0) {
        return -1;
    }
    h2c_field(&a, uniform);
    h2c_map(&q, &a);
    h2c_encode(&q, out);
    cc_clear(sizeof(uniform), uniform);
    return 0;
}

int ccp256_point_from_x(unsigned char out[CCEC_P256_POINT_NBYTES],
                        const unsigned char x[CCEC_P256_PRIVKEY_NBYTES], int y_lsb)
{
    fe xf, gx, y, t, three, b;

    bytes_to_fe(&xf, x);
    if (limbs_ge(&xf, &p_mod) != 0) {
        return -1;
    }
    fe_to_mont(&three, &h2c_three);
    fe_to_mont(&b, &curve_b);
    fe_to_mont(&xf, &xf);
    h2c_g(&gx, &xf, &three, &b);
    if (h2c_sqrt(&y, &gx) == 0) {
        return -1;
    }

    fe_from_mont(&xf, &xf);
    fe_from_mont(&y, &y);
    fe_to_bytes(out + 1, &xf);
    fe_to_bytes(out + 1 + CCEC_P256_PRIVKEY_NBYTES, &y);
    if (((int)(out[CCEC_P256_POINT_NBYTES - 1] & 1)) != (y_lsb & 1)) {
        memset(&t, 0, sizeof(t));
        fe_sub(&y, &t, &y);
        fe_to_bytes(out + 1 + CCEC_P256_PRIVKEY_NBYTES, &y);
    }
    out[0] = 0x04;
    return 0;
}
