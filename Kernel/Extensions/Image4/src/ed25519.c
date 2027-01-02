// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Ed25519 signature verification from RFC 8032. Field elements use five
// 51-bit limbs; points use extended coordinates (X, Y, Z, T) with a = -1.
// Verification only, so field operations are not constant time.

#include "../include/ed25519.h"

typedef unsigned __int128 u128;

typedef struct {
    uint64_t v[5];
} fe;

typedef struct {
    fe X, Y, Z, T;
} point;

#define FE_MASK ((1ULL << 51) - 1)

static const uint8_t const_d[32] = {163, 120, 89,  19,  202, 77,  235, 117, 171, 216, 65,
                                    65,  77,  10,  112, 0,   152, 232, 121, 119, 121, 64,
                                    199, 140, 115, 254, 111, 43,  238, 108, 3,   82};
static const uint8_t const_bx[32] = {26,  213, 37,  143, 96,  45,  86,  201, 178, 167, 37,
                                     149, 96,  199, 44,  105, 92,  220, 214, 253, 49,  226,
                                     164, 192, 254, 83,  110, 205, 211, 54,  105, 33};
static const uint8_t const_by[32] = {88,  102, 102, 102, 102, 102, 102, 102, 102, 102, 102,
                                     102, 102, 102, 102, 102, 102, 102, 102, 102, 102, 102,
                                     102, 102, 102, 102, 102, 102, 102, 102, 102, 102};
static const uint8_t const_l[32] = {237, 211, 245, 92,  26, 99, 18, 88, 214, 156, 247,
                                    162, 222, 249, 222, 20, 0,  0,  0,  0,   0,   0,
                                    0,   0,   0,   0,   0,  0,  0,  0,  0,   16};
static const uint8_t const_sqrtm1[32] = {176, 160, 14, 74,  39,  27,  238, 196, 120, 228, 47,
                                         173, 6,   24, 67,  47,  167, 215, 251, 61,  153, 0,
                                         77,  43,  11, 223, 193, 79,  128, 36,  131, 43};

static void fe_zero(fe *h)
{
    for (unsigned i = 0; i < 5; i++) {
        h->v[i] = 0;
    }
}

static void fe_one(fe *h)
{
    fe_zero(h);
    h->v[0] = 1;
}

static void fe_copy(fe *h, const fe *f)
{
    for (unsigned i = 0; i < 5; i++) {
        h->v[i] = f->v[i];
    }
}

static void fe_carry(fe *h)
{
    uint64_t c;

    c = h->v[0] >> 51;
    h->v[0] &= FE_MASK;
    h->v[1] += c;
    c = h->v[1] >> 51;
    h->v[1] &= FE_MASK;
    h->v[2] += c;
    c = h->v[2] >> 51;
    h->v[2] &= FE_MASK;
    h->v[3] += c;
    c = h->v[3] >> 51;
    h->v[3] &= FE_MASK;
    h->v[4] += c;
    c = h->v[4] >> 51;
    h->v[4] &= FE_MASK;
    h->v[0] += c * 19;
    c = h->v[0] >> 51;
    h->v[0] &= FE_MASK;
    h->v[1] += c;
}

static void fe_add(fe *h, const fe *f, const fe *g)
{
    for (unsigned i = 0; i < 5; i++) {
        h->v[i] = f->v[i] + g->v[i];
    }
    fe_carry(h);
}

static void fe_sub(fe *h, const fe *f, const fe *g)
{
    static const uint64_t two_p[5] = {2 * (FE_MASK - 18), 2 * FE_MASK, 2 * FE_MASK, 2 * FE_MASK,
                                      2 * FE_MASK};
    for (unsigned i = 0; i < 5; i++) {
        h->v[i] = f->v[i] + two_p[i] - g->v[i];
    }
    fe_carry(h);
}

static void fe_mul(fe *h, const fe *f, const fe *g)
{
    u128 c[5] = {0, 0, 0, 0, 0};

    for (unsigned i = 0; i < 5; i++) {
        for (unsigned j = 0; j < 5; j++) {
            u128 prod = (u128)f->v[i] * g->v[j];
            unsigned k = i + j;
            if (k < 5) {
                c[k] += prod;
            }
            else {
                c[k - 5] += prod * 19;
            }
        }
    }

    c[1] += c[0] >> 51;
    c[0] &= FE_MASK;
    c[2] += c[1] >> 51;
    c[1] &= FE_MASK;
    c[3] += c[2] >> 51;
    c[2] &= FE_MASK;
    c[4] += c[3] >> 51;
    c[3] &= FE_MASK;
    c[0] += (c[4] >> 51) * 19;
    c[4] &= FE_MASK;
    c[1] += c[0] >> 51;
    c[0] &= FE_MASK;

    for (unsigned i = 0; i < 5; i++) {
        h->v[i] = (uint64_t)c[i];
    }
    fe_carry(h);
}

static void fe_sq(fe *h, const fe *f)
{
    fe_mul(h, f, f);
}

static void fe_frombytes(fe *h, const uint8_t s[32])
{
    fe_zero(h);
    for (unsigned bit = 0; bit < 255; bit++) {
        if ((s[bit / 8] >> (bit % 8)) & 1) {
            h->v[bit / 51] |= 1ULL << (bit % 51);
        }
    }
}

static bool fe_ge_p(const fe *t)
{
    for (unsigned i = 0; i < 5; i++) {
        if (t->v[i] > FE_MASK) {
            return true;
        }
    }
    for (int i = 4; i >= 1; i--) {
        if (t->v[i] != FE_MASK) {
            return false;
        }
    }
    return t->v[0] >= FE_MASK - 18;
}

static void fe_tobytes(uint8_t s[32], const fe *f)
{
    fe t = *f;

    fe_carry(&t);
    if (fe_ge_p(&t)) {
        uint64_t p[5] = {FE_MASK - 18, FE_MASK, FE_MASK, FE_MASK, FE_MASK};
        uint64_t borrow = 0;
        for (unsigned i = 0; i < 5; i++) {
            uint64_t pi = p[i] + borrow;
            if (t.v[i] < pi) {
                t.v[i] = t.v[i] + (1ULL << 51) - pi;
                borrow = 1;
            }
            else {
                t.v[i] -= pi;
                borrow = 0;
            }
        }
    }

    for (unsigned i = 0; i < 32; i++) {
        s[i] = 0;
    }
    for (unsigned bit = 0; bit < 255; bit++) {
        if ((t.v[bit / 51] >> (bit % 51)) & 1) {
            s[bit / 8] |= (uint8_t)(1u << (bit % 8));
        }
    }
}

static bool fe_equal(const fe *f, const fe *g)
{
    uint8_t a[32], b[32];

    fe_tobytes(a, f);
    fe_tobytes(b, g);
    for (unsigned i = 0; i < 32; i++) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

static bool fe_iszero(const fe *f)
{
    uint8_t a[32];

    fe_tobytes(a, f);
    for (unsigned i = 0; i < 32; i++) {
        if (a[i] != 0) {
            return false;
        }
    }
    return true;
}

static void fe_neg(fe *h, const fe *f)
{
    fe z;

    fe_zero(&z);
    fe_sub(h, &z, f);
}

#ifdef ED25519_ENABLE_SIGN
/* out = base^(p - 2), the multiplicative inverse for base != 0. */
static void fe_invert(fe *out, const fe *base)
{
    fe r;

    fe_one(&r);
    for (int bit = 254; bit >= 0; bit--) {
        fe_sq(&r, &r);
        if (bit != 2 && bit != 4) {
            fe_mul(&r, &r, base);
        }
    }
    fe_copy(out, &r);
}
#endif

/* out = base^((p - 5) / 8) = base^(2^252 - 3). */
static void fe_pow2523(fe *out, const fe *base)
{
    fe r;

    fe_one(&r);
    for (int bit = 251; bit >= 0; bit--) {
        fe_sq(&r, &r);
        if (bit != 1) {
            fe_mul(&r, &r, base);
        }
    }
    fe_copy(out, &r);
}

static void point_zero(point *p)
{
    fe_zero(&p->X);
    fe_one(&p->Y);
    fe_one(&p->Z);
    fe_zero(&p->T);
}

static void point_add(point *out, const point *p, const point *q, const fe *d)
{
    fe a, b, c, dd, e, f, g, h, t1, t2;

    fe_sub(&t1, &p->Y, &p->X);
    fe_sub(&t2, &q->Y, &q->X);
    fe_mul(&a, &t1, &t2);

    fe_add(&t1, &p->Y, &p->X);
    fe_add(&t2, &q->Y, &q->X);
    fe_mul(&b, &t1, &t2);

    fe_mul(&t1, &p->T, &q->T);
    fe_mul(&c, &t1, d);
    fe_add(&c, &c, &c);

    fe_mul(&t1, &p->Z, &q->Z);
    fe_add(&dd, &t1, &t1);

    fe_sub(&e, &b, &a);
    fe_sub(&f, &dd, &c);
    fe_add(&g, &dd, &c);
    fe_add(&h, &b, &a);

    fe_mul(&out->X, &e, &f);
    fe_mul(&out->Y, &g, &h);
    fe_mul(&out->T, &e, &h);
    fe_mul(&out->Z, &f, &g);
}

static void point_double(point *out, const point *p)
{
    fe a, b, c, h, e, g, f, t1, t2;

    fe_sq(&a, &p->X);
    fe_sq(&b, &p->Y);
    fe_sq(&c, &p->Z);
    fe_add(&c, &c, &c);
    fe_add(&h, &a, &b);

    fe_add(&t1, &p->X, &p->Y);
    fe_sq(&t2, &t1);
    fe_sub(&e, &h, &t2);
    fe_sub(&g, &a, &b);
    fe_add(&f, &c, &g);

    fe_mul(&out->X, &e, &f);
    fe_mul(&out->Y, &g, &h);
    fe_mul(&out->T, &e, &h);
    fe_mul(&out->Z, &f, &g);
}

static void scalarmult(point *out, const point *p, const uint8_t scalar[32], const fe *d)
{
    point r;

    point_zero(&r);
    for (int bit = 255; bit >= 0; bit--) {
        point_double(&r, &r);
        if ((scalar[bit / 8] >> (bit % 8)) & 1) {
            point_add(&r, &r, p, d);
        }
    }
    *out = r;
}

static bool point_equal(const point *p, const point *q)
{
    fe x1, x2, y1, y2;

    fe_mul(&x1, &p->X, &q->Z);
    fe_mul(&x2, &q->X, &p->Z);
    fe_mul(&y1, &p->Y, &q->Z);
    fe_mul(&y2, &q->Y, &p->Z);
    return fe_equal(&x1, &x2) && fe_equal(&y1, &y2);
}

static bool point_decompress(point *out, const uint8_t s[32], const fe *d, const fe *sqrtm1)
{
    uint8_t tmp[32];
    unsigned sign = s[31] >> 7;
    fe y, y2, u, v, v2, v3, v7, x, t, check;

    for (unsigned i = 0; i < 32; i++) {
        tmp[i] = s[i];
    }
    tmp[31] &= 0x7f;

    fe_frombytes(&y, tmp);
    if (fe_ge_p(&y)) {
        return false;
    }

    fe_sq(&y2, &y);
    fe_sub(&u, &y2, &(fe){{1, 0, 0, 0, 0}});
    fe_mul(&v, d, &y2);
    fe_add(&v, &v, &(fe){{1, 0, 0, 0, 0}});

    fe_sq(&v2, &v);
    fe_mul(&v3, &v2, &v);
    fe_sq(&v7, &v3);
    fe_mul(&v7, &v7, &v);

    fe_mul(&x, &u, &v3);
    fe_mul(&t, &u, &v7);
    fe_pow2523(&t, &t);
    fe_mul(&x, &x, &t);

    fe_sq(&check, &x);
    fe_mul(&check, &check, &v);
    if (!fe_equal(&check, &u)) {
        fe_mul(&x, &x, sqrtm1);
        fe_sq(&check, &x);
        fe_mul(&check, &check, &v);
        if (!fe_equal(&check, &u)) {
            return false;
        }
    }

    if (fe_iszero(&x)) {
        if (sign == 1) {
            return false;
        }
    }
    else {
        uint8_t xb[32];
        fe_tobytes(xb, &x);
        if ((xb[0] & 1) != sign) {
            fe_neg(&x, &x);
        }
    }

    fe_copy(&out->X, &x);
    fe_copy(&out->Y, &y);
    fe_one(&out->Z);
    fe_mul(&out->T, &x, &y);
    return true;
}

static bool scalar_lt(const uint8_t a[32], const uint8_t b[32])
{
    for (int i = 31; i >= 0; i--) {
        if (a[i] != b[i]) {
            return a[i] < b[i];
        }
    }
    return false;
}

static void scalar_sub(uint8_t a[32], const uint8_t b[32])
{
    unsigned borrow = 0;

    for (unsigned i = 0; i < 32; i++) {
        unsigned bi = (unsigned)b[i] + borrow;
        if ((unsigned)a[i] < bi) {
            a[i] = (uint8_t)(a[i] + 256 - bi);
            borrow = 1;
        }
        else {
            a[i] = (uint8_t)(a[i] - bi);
            borrow = 0;
        }
    }
}

static void scalar_mod_l(uint8_t out[32], const uint8_t hash[64])
{
    uint8_t r[32];

    for (unsigned i = 0; i < 32; i++) {
        r[i] = 0;
    }
    for (int bit = 511; bit >= 0; bit--) {
        uint8_t carry = (uint8_t)((hash[bit / 8] >> (bit % 8)) & 1);
        for (unsigned i = 0; i < 32; i++) {
            uint8_t next = (uint8_t)(r[i] >> 7);
            r[i] = (uint8_t)((r[i] << 1) | carry);
            carry = next;
        }
        if (!scalar_lt(r, const_l)) {
            scalar_sub(r, const_l);
        }
    }
    for (unsigned i = 0; i < 32; i++) {
        out[i] = r[i];
    }
#ifdef ED25519_ENABLE_SIGN
    /* The signer reduces its nonce here. */
    ed25519_wipe(r, sizeof(r));
#endif
}

bool ed25519_verify(const uint8_t signature[64], const uint8_t *message, size_t message_length,
                    const uint8_t public_key[32])
{
    fe d, sqrtm1;
    point base, A, R, sB, hA, sum;
    sha512_ctx_t sha;
    uint8_t hash[64];
    uint8_t h[32];

    if (!scalar_lt(signature + 32, const_l)) {
        return false;
    }

    fe_frombytes(&d, const_d);
    fe_frombytes(&sqrtm1, const_sqrtm1);

    fe_frombytes(&base.X, const_bx);
    fe_frombytes(&base.Y, const_by);
    fe_one(&base.Z);
    fe_mul(&base.T, &base.X, &base.Y);

    if (!point_decompress(&A, public_key, &d, &sqrtm1)) {
        return false;
    }
    if (!point_decompress(&R, signature, &d, &sqrtm1)) {
        return false;
    }

    sha512_init(&sha);
    sha512_update(&sha, signature, 32);
    sha512_update(&sha, public_key, 32);
    sha512_update(&sha, message, message_length);
    sha512_final(&sha, hash);
    scalar_mod_l(h, hash);

    scalarmult(&sB, &base, signature + 32, &d);
    scalarmult(&hA, &A, h, &d);
    point_add(&sum, &R, &hA, &d);

    return point_equal(&sB, &sum);
}

#ifdef ED25519_ENABLE_SIGN
/*
 * Host-only Ed25519 signing (RFC 8032), for the host suite and Tools/tcsign.
 * Never compiled into the kext.
 */

void ed25519_wipe(void *memory, size_t length)
{
    volatile uint8_t *p = memory;

    while (length-- > 0) {
        *p++ = 0;
    }
}

static void scalar_add_l(uint8_t out[32], const uint8_t a[32], const uint8_t b[32])
{
    uint8_t r[33];
    unsigned carry = 0;

    for (unsigned i = 0; i < 32; i++) {
        unsigned s = (unsigned)a[i] + (unsigned)b[i] + carry;
        r[i] = (uint8_t)s;
        carry = s >> 8;
    }
    r[32] = (uint8_t)carry;
    while (r[32] != 0 || !scalar_lt(r, const_l)) {
        unsigned borrow = 0;
        for (unsigned i = 0; i < 32; i++) {
            unsigned bi = (unsigned)const_l[i] + borrow;
            if ((unsigned)r[i] < bi) {
                r[i] = (uint8_t)((unsigned)r[i] + 256 - bi);
                borrow = 1;
            }
            else {
                r[i] = (uint8_t)((unsigned)r[i] - bi);
                borrow = 0;
            }
        }
        r[32] = (uint8_t)((unsigned)r[32] - borrow);
    }
    for (unsigned i = 0; i < 32; i++) {
        out[i] = r[i];
    }
    ed25519_wipe(r, sizeof(r));
}

static void scalar_muladd_l(uint8_t out[32], const uint8_t k[32], const uint8_t a[32],
                            const uint8_t r[32])
{
    uint8_t acc[32], tmp[32];

    for (unsigned i = 0; i < 32; i++) {
        acc[i] = 0;
    }
    for (int bit = 255; bit >= 0; bit--) {
        scalar_add_l(tmp, acc, acc);
        for (unsigned i = 0; i < 32; i++) {
            acc[i] = tmp[i];
        }
        if ((k[bit / 8] >> (bit % 8)) & 1) {
            scalar_add_l(tmp, acc, a);
            for (unsigned i = 0; i < 32; i++) {
                acc[i] = tmp[i];
            }
        }
    }
    scalar_add_l(out, acc, r);
    ed25519_wipe(acc, sizeof(acc));
    ed25519_wipe(tmp, sizeof(tmp));
}

static void point_compress(uint8_t out[32], const point *p)
{
    fe zinv, x, y;
    uint8_t xb[32];

    fe_invert(&zinv, &p->Z);
    fe_mul(&x, &p->X, &zinv);
    fe_mul(&y, &p->Y, &zinv);
    fe_tobytes(out, &y);
    fe_tobytes(xb, &x);
    if (xb[0] & 1) {
        out[31] |= 0x80;
    }
    else {
        out[31] &= 0x7f;
    }
}

void ed25519_sign(const uint8_t seed[32], const uint8_t *message, size_t message_length,
                  uint8_t signature[64], uint8_t public_key[32])
{
    fe d, sqrtm1;
    point base, aB, rB;
    sha512_ctx_t sha;
    /* The seed's hash is used where it is: the scalar in its first half, once
       clamped, and the nonce prefix in the second. A copy would be one more
       place to clear, and one the compiler may keep in a place of its own. */
    uint8_t expanded[64], nonce[64], h[64], k[32], r[32];
    uint8_t *const a = expanded;
    const uint8_t *const prefix = expanded + 32;

    fe_frombytes(&d, const_d);
    fe_frombytes(&sqrtm1, const_sqrtm1);
    fe_frombytes(&base.X, const_bx);
    fe_frombytes(&base.Y, const_by);
    fe_one(&base.Z);
    fe_mul(&base.T, &base.X, &base.Y);

    sha512_init(&sha);
    sha512_update(&sha, seed, 32);
    sha512_final(&sha, expanded);

    a[0] &= 248;
    a[31] &= 127;
    a[31] |= 64;

    scalarmult(&aB, &base, a, &d);
    point_compress(public_key, &aB);

    sha512_init(&sha);
    sha512_update(&sha, prefix, 32);
    sha512_update(&sha, message, message_length);
    sha512_final(&sha, nonce);
    scalar_mod_l(r, nonce);

    scalarmult(&rB, &base, r, &d);
    point_compress(signature, &rB);

    sha512_init(&sha);
    sha512_update(&sha, signature, 32);
    sha512_update(&sha, public_key, 32);
    sha512_update(&sha, message, message_length);
    sha512_final(&sha, h);
    scalar_mod_l(k, h);

    scalar_muladd_l(signature + 32, k, a, r);
    (void)sqrtm1;

    /* Everything that came from the seed: its hash, the scalar, the nonce. */
    ed25519_wipe(&sha, sizeof(sha));
    ed25519_wipe(expanded, sizeof(expanded));
    ed25519_wipe(nonce, sizeof(nonce));
    ed25519_wipe(r, sizeof(r));
}
#endif
