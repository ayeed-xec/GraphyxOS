/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Arithmetic on any of the curves in curve.h. Points are projective and added
 * with the formulas of Renes, Costello and Batina ("Complete addition formulas
 * for prime order elliptic curves", 2016) for a = -3, which have no special
 * cases, so there is none to leak or to forget.
 */

#include "curve.h"

#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha.h>

#define WINDOW 4
#define ENTRIES (1 << WINDOW)

#define ADD(_r_, _a_, _b_) cczp_add(p, _r_, _a_, _b_)
#define SUB(_r_, _a_, _b_) cczp_sub(p, _r_, _a_, _b_)
#define MUL(_r_, _a_, _b_) cczp_mul_ws(p, _r_, _a_, _b_, s->ws)
#define SQR(_r_, _a_) cczp_sqr_ws(p, _r_, _a_, s->ws)

static void copy_point(cc_size n, struct curve_point *r, const struct curve_point *a)
{
    ccn_set(n, r->x, a->x);
    ccn_set(n, r->y, a->y);
    ccn_set(n, r->z, a->z);
}

/* Algorithm 4: 12 multiplications and two by b. */
void curve_add(ccec_const_cp_t cp, struct curve_point *r, const struct curve_point *a,
               const struct curve_point *b, struct curve_scratch *s)
{
    cczp_const_t p = cp->p;
    cc_unit *t0 = s->t[0], *t1 = s->t[1], *t2 = s->t[2], *t3 = s->t[3], *t4 = s->t[4];
    cc_unit *x = s->r.x, *y = s->r.y, *z = s->r.z;

    MUL(t0, a->x, b->x);
    MUL(t1, a->y, b->y);
    MUL(t2, a->z, b->z);
    ADD(t3, a->x, a->y);
    ADD(t4, b->x, b->y);
    MUL(t3, t3, t4);
    ADD(t4, t0, t1);
    SUB(t3, t3, t4); /* x1 y2 + x2 y1 */
    ADD(t4, a->y, a->z);
    ADD(x, b->y, b->z);
    MUL(t4, t4, x);
    ADD(x, t1, t2);
    SUB(t4, t4, x); /* y1 z2 + y2 z1 */
    ADD(x, a->x, a->z);
    ADD(y, b->x, b->z);
    MUL(x, x, y);
    ADD(y, t0, t2);
    SUB(y, x, y); /* x1 z2 + x2 z1 */
    MUL(z, cp->b, t2);
    SUB(x, y, z);
    ADD(z, x, x);
    ADD(x, x, z);
    SUB(z, t1, x);
    ADD(x, t1, x);
    MUL(y, cp->b, y);
    ADD(t1, t2, t2);
    ADD(t2, t1, t2);
    SUB(y, y, t2);
    SUB(y, y, t0);
    ADD(t1, y, y);
    ADD(y, t1, y);
    ADD(t1, t0, t0);
    ADD(t0, t1, t0);
    SUB(t0, t0, t2);
    MUL(t1, t4, y);
    MUL(t2, t0, y);
    MUL(y, x, z);
    ADD(y, y, t2);
    MUL(x, t3, x);
    SUB(x, x, t1);
    MUL(z, t4, z);
    MUL(t1, t3, t0);
    ADD(z, z, t1);
    copy_point(cczp_n(p), r, &s->r);
}

/* Algorithm 6: 8 multiplications, 3 squares and two multiplications by b. */
static void double_point(ccec_const_cp_t cp, struct curve_point *r, struct curve_scratch *s)
{
    cczp_const_t p = cp->p;
    cc_unit *t0 = s->t[0], *t1 = s->t[1], *t2 = s->t[2], *t3 = s->t[3];
    cc_unit *x = s->r.x, *y = s->r.y, *z = s->r.z;

    SQR(t0, r->x);
    SQR(t1, r->y);
    SQR(t2, r->z);
    MUL(t3, r->x, r->y);
    ADD(t3, t3, t3);
    MUL(z, r->x, r->z);
    ADD(z, z, z);
    MUL(y, cp->b, t2);
    SUB(y, y, z);
    ADD(x, y, y);
    ADD(y, x, y);
    SUB(x, t1, y);
    ADD(y, t1, y);
    MUL(y, x, y);
    MUL(x, x, t3);
    ADD(t3, t2, t2);
    ADD(t2, t2, t3);
    MUL(z, cp->b, z);
    SUB(z, z, t2);
    SUB(z, z, t0);
    ADD(t3, z, z);
    ADD(z, z, t3);
    ADD(t3, t0, t0);
    ADD(t0, t3, t0);
    SUB(t0, t0, t2);
    MUL(t0, t0, z);
    ADD(y, y, t0);
    MUL(t0, r->y, r->z);
    ADD(t0, t0, t0);
    MUL(z, t0, z);
    SUB(x, x, z);
    MUL(z, t0, t1);
    ADD(z, z, z);
    ADD(z, z, z);
    copy_point(cczp_n(p), r, &s->r);
}

static void set_infinity(ccec_const_cp_t cp, struct curve_point *r, struct curve_scratch *s)
{
    ccn_seti(curve_n(cp), r->x, 0);
    cczp_one(cp->p, r->y, s->ws);
    ccn_seti(curve_n(cp), r->z, 0);
}

static void set_generator(ccec_const_cp_t cp, struct curve_point *r, struct curve_scratch *s)
{
    ccn_set(curve_n(cp), r->x, cp->gx);
    ccn_set(curve_n(cp), r->y, cp->gy);
    cczp_one(cp->p, r->z, s->ws);
}

/* r = [k] a, four bits at a time; every entry of the table is read each time. */
static void multiply(ccec_const_cp_t cp, struct curve_point *r, const cc_unit *k,
                     const struct curve_point *a, struct curve_scratch *s)
{
    const cc_size n = curve_n(cp);
    struct curve_point table[ENTRIES];
    struct curve_point entry;

    set_infinity(cp, &table[0], s);
    copy_point(n, &table[1], a);
    for (int i = 2; i < ENTRIES; i++) {
        curve_add(cp, &table[i], &table[i - 1], a, s);
    }
    copy_point(n, &entry, &table[0]);
    copy_point(n, r, &table[0]);
    for (size_t bit = (cp->bits + WINDOW - 1) / WINDOW * WINDOW; bit != 0;) {
        cc_unit digit;

        bit -= WINDOW;
        for (int i = 0; i < WINDOW; i++) {
            double_point(cp, r, s);
        }
        digit = k[bit / 64] >> (bit % 64) & (ENTRIES - 1);
        for (cc_unit i = 0; i < ENTRIES; i++) {
            const cc_unit mask = ccn_mask_zero(i ^ digit);

            ccn_select(n, entry.x, mask, table[i].x, entry.x);
            ccn_select(n, entry.y, mask, table[i].y, entry.y);
            ccn_select(n, entry.z, mask, table[i].z, entry.z);
        }
        curve_add(cp, r, r, &entry, s);
    }
    cc_clear(sizeof(table), table);
    cc_clear(sizeof(entry), &entry);
}

int curve_write_point(ccec_const_cp_t cp, uint8_t *out, const struct curve_point *a,
                      struct curve_scratch *s)
{
    const cc_size n = curve_n(cp);
    const size_t bytes = curve_bytes(cp);
    cczp_const_t p = cp->p;
    cc_unit *inverse = s->t[0];
    cc_unit *plain = s->t[1];

    cczp_from_mont(p, plain, a->z, s->ws);
    if (ccn_invmod(n, inverse, plain, cczp_prime(p), s->ws) != CCERR_OK) {
        return -1;
    }
    /* With a plain factor the product is plain. */
    MUL(plain, a->x, inverse);
    ccn_write_uint_padded(n, plain, bytes, out);
    MUL(plain, a->y, inverse);
    ccn_write_uint_padded(n, plain, bytes, out + bytes);
    return 0;
}

/* r = x^3 - 3x + b. */
static void right_side(ccec_const_cp_t cp, cc_unit *r, const cc_unit *x, struct curve_scratch *s)
{
    cczp_const_t p = cp->p;
    cc_unit *t = s->t[4];

    SQR(t, x);
    MUL(t, t, x);
    SUB(t, t, x);
    SUB(t, t, x);
    SUB(t, t, x);
    ADD(r, t, cp->b);
}

/* A number below the modulus in Montgomery form, or -1. */
static int read_below(cczp_const_t zp, cc_unit *r, size_t bytes, const uint8_t *in, cc_unit *ws)
{
    const cc_size n = cczp_n(zp);

    if (ccn_read_uint(n, r, bytes, in) != 0 || ccn_cmp(n, r, cczp_prime(zp)) >= 0) {
        return -1;
    }
    cczp_to_mont(zp, r, r, ws);
    return 0;
}

int curve_read_point(ccec_const_cp_t cp, struct curve_point *r, const uint8_t *in,
                     struct curve_scratch *s)
{
    const size_t bytes = curve_bytes(cp);
    cczp_const_t p = cp->p;

    if (read_below(p, r->x, bytes, in, s->ws) != 0 ||
        read_below(p, r->y, bytes, in + bytes, s->ws) != 0) {
        return -1;
    }
    cczp_one(p, r->z, s->ws);
    right_side(cp, s->t[0], r->x, s);
    SQR(s->t[1], r->y);
    return ccn_cmp(cczp_n(p), s->t[0], s->t[1]) == 0 ? 0 : -1;
}

/*
 * r = a^((m + 1) / 2) and t = a^m for the odd m of p - 1 = 2^twos m. When
 * p = 3 mod 4, twos is 1 and r is the root, if a has one. Else (P-224) the rest
 * is Tonelli and Shanks: r^2 = a t, and t goes to 1 as its order halves.
 */
static int square_root_vartime(ccec_const_cp_t cp, cc_unit *r, const cc_unit *a,
                               struct curve_scratch *s)
{
    const cc_size n = curve_n(cp);
    cczp_const_t p = cp->p;
    cc_unit *t = s->t[1], *c = s->t[2], *one = s->t[3];
    cc_unit e[CURVE_MAX_N];
    size_t twos, bits;

    ccn_set(n, e, cczp_prime(p));
    e[0] -= 1;
    twos = ccn_trailing_zeros(n, e);
    ccn_shr(n, e, twos);
    bits = cczp_bitlen(p) - twos;
    cczp_one(p, one, s->ws);
    if (twos > 1) {
        /* A generator of the 2-part: any number that is not a square, to the m. */
        ccn_seti(n, c, 0);
        do {
            ADD(c, c, one);
            ccn_set(n, t, c);
            cczp_pow_vartime(p, t, t, bits, e, s->ws);
            for (size_t i = 1; i < twos; i++) {
                SQR(t, t);
            }
        } while (ccn_cmp(n, t, one) == 0);
        cczp_pow_vartime(p, c, c, bits, e, s->ws);
    }
    ccn_shr(n, e, 1); /* (m - 1) / 2 */
    cczp_pow_vartime(p, t, a, bits - 1, e, s->ws);
    MUL(r, t, a);
    MUL(t, t, r);
    while (ccn_cmp(n, t, one) != 0) {
        cc_unit *u = s->t[0];
        size_t order = 0;

        ccn_set(n, u, t);
        while (order < twos && ccn_cmp(n, u, one) != 0) {
            SQR(u, u);
            order++;
        }
        if (order == twos) {
            return -1; /* not a square */
        }
        for (; twos > order + 1; twos--) {
            SQR(c, c);
        }
        MUL(r, r, c);
        SQR(c, c);
        twos = order;
        MUL(t, t, c);
    }
    return 0;
}

int curve_lift_x_vartime(ccec_const_cp_t cp, struct curve_point *r, const uint8_t *in,
                         struct curve_scratch *s)
{
    const cc_size n = curve_n(cp);
    cczp_const_t p = cp->p;
    cc_unit side[CURVE_MAX_N];
    cc_unit *y = s->t[0], *other = s->t[1];

    if (read_below(p, r->x, curve_bytes(cp), in, s->ws) != 0) {
        return -1;
    }
    cczp_one(p, r->z, s->ws);
    right_side(cp, side, r->x, s);
    if (ccn_zero(n, side)) {
        /* It would be a point of order two, and the curves have none. */
        return -1;
    }
    if (square_root_vartime(cp, r->y, side, s) != 0) {
        return -1;
    }
    cczp_from_mont(p, y, r->y, s->ws);
    (void)ccn_sub(n, other, cczp_prime(p), y);
    if (ccn_cmp(n, other, y) < 0) {
        cczp_to_mont(p, r->y, other, s->ws);
    }
    return 0;
}

/* A scalar in [1, q - 1], plain. */
static int read_scalar(ccec_const_cp_t cp, cc_unit *r, const uint8_t *in)
{
    const cc_size n = curve_n(cp);
    int bad = ccn_read_uint(n, r, curve_bytes(cp), in) != 0;

    bad |= ccn_zero(n, r);
    bad |= ccn_cmp(n, r, cczp_prime(cp->q)) >= 0;
    cc_declassify(sizeof(bad), &bad);
    return bad ? -1 : 0;
}

/* Everything one operation keeps, so that one line wipes it. */
struct work {
    struct curve_scratch s;
    struct curve_point a;
    struct curve_point r;
    cc_unit k[CURVE_MAX_N];
    cc_unit e[CURVE_MAX_N];
    cc_unit u[CURVE_MAX_N];
    cc_unit v[CURVE_MAX_N];
    struct ecdsa_nonce nonce;
    uint8_t bytes[2][CURVE_MAX_BYTES];
    uint8_t point[2 * CURVE_MAX_BYTES];
};

int curve_mul(ccec_const_cp_t cp, uint8_t *out, const uint8_t *k, const uint8_t *point)
{
    struct work w;
    int status = read_scalar(cp, w.k, k);

    if (status == 0) {
        if (point == NULL) {
            set_generator(cp, &w.a, &w.s);
        }
        else {
            status = curve_read_point(cp, &w.a, point, &w.s);
        }
    }
    if (status == 0) {
        multiply(cp, &w.r, w.k, &w.a, &w.s);
        status = curve_write_point(cp, out, &w.r, &w.s);
    }
    cc_clear(sizeof(w), &w);
    return status;
}

/* r = x mod q in Montgomery form, for a number of the curve's size. */
static void read_reduced(ccec_const_cp_t cp, cc_unit *r, const uint8_t *in, cc_unit *ws)
{
    (void)ccn_read_uint(curve_n(cp), r, curve_bytes(cp), in);
    cczp_reduce_to_mont(cp->q, r, curve_n(cp), r, ws);
}

/* As strong as the curve, and what the code of the fast ones takes. */
static const struct ccdigest_info *nonce_digest(ccec_const_cp_t cp)
{
    return cp->bits <= 256 ? ccsha256_di() : cp->bits <= 384 ? ccsha384_di() : ccsha512_di();
}

int curve_sign(ccec_const_cp_t cp, uint8_t *r, uint8_t *s, const uint8_t *e, const uint8_t *k,
               const uint8_t *hedge)
{
    const cc_size n = curve_n(cp);
    const size_t bytes = curve_bytes(cp);
    struct work w;
    cc_unit *ws = w.s.ws;
    int zero;
    int status = read_scalar(cp, w.k, k);

    if (status != 0) {
        goto out;
    }
    read_reduced(cp, w.e, e, ws);
    cczp_from_mont(cp->q, w.u, w.e, ws);
    ccn_write_uint_padded(n, w.u, bytes, w.bytes[0]);
    ecdsa_nonce_init(&w.nonce, nonce_digest(cp), bytes, k, w.bytes[0], hedge);
    do {
        ecdsa_nonce_next(&w.nonce, cp->bits, w.bytes[1]);
    } while (read_scalar(cp, w.v, w.bytes[1]) != 0);
    status = curve_mul(cp, w.point, w.bytes[1], NULL);
    if (status != 0) {
        goto out;
    }

    /* s = (e + r k) / nonce. One factor of each product is plain. */
    read_reduced(cp, w.u, w.point, ws);
    cczp_to_mont(cp->q, w.k, w.k, ws);
    cczp_mul_ws(cp->q, w.k, w.k, w.u, ws);
    cczp_add(cp->q, w.k, w.k, w.e);
    status = ccn_invmod(n, w.v, w.v, cczp_prime(cp->q), ws);
    cczp_mul_ws(cp->q, w.v, w.v, w.k, ws);
    cczp_from_mont(cp->q, w.u, w.u, ws);
    zero = ccn_zero(n, w.u) | ccn_zero(n, w.v);
    cc_declassify(sizeof(zero), &zero);
    if (status != 0 || zero) {
        status = -1;
        goto out;
    }
    ccn_write_uint_padded(n, w.u, bytes, r);
    ccn_write_uint_padded(n, w.v, bytes, s);
out:
    cc_clear(sizeof(w), &w);
    return status;
}

int curve_verify(ccec_const_cp_t cp, const uint8_t *r, const uint8_t *s, const uint8_t *e,
                 const uint8_t *point)
{
    const cc_size n = curve_n(cp);
    struct work w;
    struct curve_point sum;
    cc_unit *ws = w.s.ws;

    if (read_scalar(cp, w.u, r) != 0 || read_scalar(cp, w.v, s) != 0 ||
        curve_read_point(cp, &w.a, point, &w.s) != 0 ||
        ccn_invmod(n, w.k, w.v, cczp_prime(cp->q), ws) != CCERR_OK) {
        return -1;
    }
    /* [e / s] G + [r / s] Q */
    read_reduced(cp, w.e, e, ws);
    cczp_mul_ws(cp->q, w.e, w.e, w.k, ws);
    cczp_to_mont(cp->q, w.v, w.u, ws);
    cczp_mul_ws(cp->q, w.v, w.v, w.k, ws);
    multiply(cp, &w.r, w.v, &w.a, &w.s);
    set_generator(cp, &w.a, &w.s);
    multiply(cp, &sum, w.e, &w.a, &w.s);
    curve_add(cp, &sum, &sum, &w.r, &w.s);
    if (curve_write_point(cp, w.point, &sum, &w.s) != 0) {
        return -1;
    }
    read_reduced(cp, w.v, w.point, ws);
    cczp_from_mont(cp->q, w.v, w.v, ws);
    return ccn_cmp(n, w.u, w.v) == 0 ? 0 : -1;
}
