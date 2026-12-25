/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Ed448 (RFC 8032 section 5.2), plain EdDSA with an empty context.
 *
 * Points are the RFC's projective (X, Y, Z) triples on
 * x^2 + y^2 = 1 + d x^2 y^2 with d = -39081; the addition and doubling
 * formulas are the ones in section 5.2, which are complete for a = 1. The
 * scalar multiplication is a fixed 456-step double-and-add whose add is
 * always performed and whose result is selected with a mask, so its timing
 * does not depend on the scalar. Scalars are reduced modulo L = 2^446 - ...
 * with the bit-at-a-time conditional subtraction of a 14-limb accumulator.
 *
 * Hashing is SHAKE256 with the ten-byte dom4 prefix "SigEd448" || 0x00 ||
 * 0x00: phflag 0 (no prehash) and context length 0. The scalar hash H(x) is
 * SHAKE256(dom4 || x, 114), as section 5.2 defines it.
 */

#include <corecrypto/cc.h>
#include <corecrypto/cced448.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha3.h>
#include <corecrypto/ccx448.h>

/* d = -39081 mod p. */
static const struct ccx448_fe ED448_D = {{
    0x00ffffffffff6756ULL,
    0x00ffffffffffffffULL,
    0x00ffffffffffffffULL,
    0x00ffffffffffffffULL,
    0x00fffffffffffffeULL,
    0x00ffffffffffffffULL,
    0x00ffffffffffffffULL,
    0x00ffffffffffffffULL,
}};

static const struct ccx448_fe ED448_ONE = {{
    1,
    0,
    0,
    0,
    0,
    0,
    0,
    0,
}};

/* The standard base point B, from RFC 8032 section 5.2's table. */
static const struct ccx448_fe ED448_BX = {{
    0x0026a82bc70cc05eULL,
    0x0080e18b00938e26ULL,
    0x00f72ab66511433bULL,
    0x00a3d3a46412ae1aULL,
    0x000f1767ea6de324ULL,
    0x0036da9e14657047ULL,
    0x00ed221d15a622bfULL,
    0x004f1970c66bed0dULL,
}};

static const struct ccx448_fe ED448_BY = {{
    0x0008795bf230fa14ULL,
    0x00132c4ed7c8ad98ULL,
    0x001ce67c39c4fdbdULL,
    0x0005a0c2d73ad3ffULL,
    0x00a3984087789c1eULL,
    0x00c7624bea73736cULL,
    0x00248876203756c9ULL,
    0x00693f46716eb6bcULL,
}};

struct cced448_ge {
    struct ccx448_fe X;
    struct ccx448_fe Y;
    struct ccx448_fe Z;
};

#define SC_LIMBS 14

/* L = 2^446 - 13818066809895115352007386748515426880336692474882178609894547503885. */
static const uint32_t SC_ORDER[SC_LIMBS] = {
    0xab5844f3U, 0x2378c292U, 0x8dc58f55U, 0x216cc272U, 0xaed63690U, 0xc44edb49U, 0x7cca23e9U,
    0xffffffffU, 0xffffffffU, 0xffffffffU, 0xffffffffU, 0xffffffffU, 0xffffffffU, 0x3fffffffU,
};

static uint32_t sc_load32(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static void sc_store32(uint8_t *b, uint32_t x)
{
    b[0] = (uint8_t)x;
    b[1] = (uint8_t)(x >> 8);
    b[2] = (uint8_t)(x >> 16);
    b[3] = (uint8_t)(x >> 24);
}

static void sc_from_bytes(uint32_t x[SC_LIMBS], const uint8_t b[CCED448_PRIVATE_KEY_SIZE])
{
    for (int i = 0; i < SC_LIMBS; i++) {
        x[i] = sc_load32(b + 4 * i);
    }
}

static void sc_to_bytes(uint8_t b[CCED448_PRIVATE_KEY_SIZE], const uint32_t x[SC_LIMBS])
{
    for (int i = 0; i < SC_LIMBS; i++) {
        sc_store32(b + 4 * i, x[i]);
    }
    b[CCED448_PRIVATE_KEY_SIZE - 1] = 0;
}

/* a -= L when a >= L. After one step a < 2L, which is all the callers need. */
static void sc_cond_sub(uint32_t a[SC_LIMBS])
{
    uint32_t t[SC_LIMBS];
    uint32_t borrow = 0;
    uint32_t mask;

    for (int i = 0; i < SC_LIMBS; i++) {
        uint64_t d = (uint64_t)a[i] - SC_ORDER[i] - borrow;

        t[i] = (uint32_t)d;
        borrow = (uint32_t)((d >> 32) != 0);
    }
    mask = 0u - (borrow ^ 1u);
    for (int i = 0; i < SC_LIMBS; i++) {
        a[i] = (a[i] & ~mask) | (t[i] & mask);
    }
}

/* out = in mod L, with `in` little-endian. `in` may hold up to 2^912. */
static void sc_reduce(uint8_t out[CCED448_PRIVATE_KEY_SIZE], const uint8_t *in, size_t len)
{
    uint32_t acc[SC_LIMBS] = {0};

    for (size_t j = len * 8; j > 0; j--) {
        size_t pos = j - 1;
        uint32_t carry = (uint32_t)((in[pos >> 3] >> (pos & 7)) & 1);

        for (int i = 0; i < SC_LIMBS; i++) {
            uint64_t x = ((uint64_t)acc[i] << 1) | carry;

            acc[i] = (uint32_t)x;
            carry = (uint32_t)(x >> 32);
        }
        sc_cond_sub(acc);
    }
    sc_to_bytes(out, acc);
}

/* out = (a + b) mod L, with a and b below L. */
static void sc_add_mod(uint8_t out[CCED448_PRIVATE_KEY_SIZE], const uint32_t a[SC_LIMBS],
                       const uint32_t b[SC_LIMBS])
{
    uint32_t r[SC_LIMBS];
    uint64_t carry = 0;

    for (int i = 0; i < SC_LIMBS; i++) {
        uint64_t x = (uint64_t)a[i] + b[i] + carry;

        r[i] = (uint32_t)x;
        carry = x >> 32;
    }
    sc_cond_sub(r);
    sc_to_bytes(out, r);
}

/* out = (a * b + c) mod L. */
static void sc_muladd(uint8_t out[CCED448_PRIVATE_KEY_SIZE],
                      const uint8_t a[CCED448_PRIVATE_KEY_SIZE],
                      const uint8_t b[CCED448_PRIVATE_KEY_SIZE],
                      const uint8_t c[CCED448_PRIVATE_KEY_SIZE])
{
    uint32_t fa[SC_LIMBS], fb[SC_LIMBS], fc[SC_LIMBS], fr[SC_LIMBS];
    uint32_t prod[2 * SC_LIMBS];
    uint8_t bytes[2 * SC_LIMBS * 4];
    uint8_t reduced[CCED448_PRIVATE_KEY_SIZE];

    sc_from_bytes(fa, a);
    sc_from_bytes(fb, b);
    sc_from_bytes(fc, c);
    cc_memset(prod, 0, sizeof(prod));
    for (int i = 0; i < SC_LIMBS; i++) {
        uint64_t carry = 0;

        for (int j = 0; j < SC_LIMBS; j++) {
            uint64_t cur = (uint64_t)fa[i] * fb[j] + prod[i + j] + carry;

            prod[i + j] = (uint32_t)cur;
            carry = cur >> 32;
        }
        prod[i + SC_LIMBS] = (uint32_t)carry;
    }
    for (int i = 0; i < 2 * SC_LIMBS; i++) {
        sc_store32(bytes + 4 * i, prod[i]);
    }
    sc_reduce(reduced, bytes, sizeof(bytes));
    sc_from_bytes(fr, reduced);
    sc_add_mod(out, fr, fc);
    cc_clear(sizeof(prod), prod);
}

/* Returns 1 when s is the canonical representative of a scalar, 0 otherwise. */
static int sc_is_canonical(const uint8_t s[CCED448_PRIVATE_KEY_SIZE])
{
    uint32_t x[SC_LIMBS];
    uint32_t borrow = 0;

    if (s[CCED448_PRIVATE_KEY_SIZE - 1] != 0) {
        return 0;
    }
    sc_from_bytes(x, s);
    for (int i = 0; i < SC_LIMBS; i++) {
        uint64_t d = (uint64_t)x[i] - SC_ORDER[i] - borrow;

        borrow = (uint32_t)((d >> 32) != 0);
    }
    return borrow == 1 ? 1 : 0;
}

static void fe_select(struct ccx448_fe *r, const struct ccx448_fe *a, const struct ccx448_fe *b,
                      uint64_t pick_a)
{
    uint64_t mask = 0 - pick_a;

    for (int i = 0; i < 8; i++) {
        r->v[i] = (a->v[i] & mask) | (b->v[i] & ~mask);
    }
}

static void ge_select(struct cced448_ge *r, const struct cced448_ge *a, const struct cced448_ge *b,
                      uint64_t pick_a)
{
    fe_select(&r->X, &a->X, &b->X, pick_a);
    fe_select(&r->Y, &a->Y, &b->Y, pick_a);
    fe_select(&r->Z, &a->Z, &b->Z, pick_a);
}

static void ge_base(struct cced448_ge *r)
{
    r->X = ED448_BX;
    r->Y = ED448_BY;
    r->Z = ED448_ONE;
}

static void ge_add(struct cced448_ge *r, const struct cced448_ge *p, const struct cced448_ge *q)
{
    struct ccx448_fe a, b, c, d, e, f, g, h, t;
    struct ccx448_fe X, Y, Z;

    ccx448_fe_mul(&a, &p->Z, &q->Z);
    ccx448_fe_sq(&b, &a);
    ccx448_fe_mul(&c, &p->X, &q->X);
    ccx448_fe_mul(&d, &p->Y, &q->Y);
    ccx448_fe_mul(&e, &c, &d);
    ccx448_fe_mul(&e, &e, &ED448_D);
    ccx448_fe_sub(&f, &b, &e);
    ccx448_fe_add(&g, &b, &e);
    ccx448_fe_add(&t, &p->X, &p->Y);
    ccx448_fe_add(&h, &q->X, &q->Y);
    ccx448_fe_mul(&h, &h, &t);
    ccx448_fe_sub(&t, &h, &c);
    ccx448_fe_sub(&t, &t, &d);
    ccx448_fe_mul(&X, &a, &f);
    ccx448_fe_mul(&X, &X, &t);
    ccx448_fe_sub(&t, &d, &c);
    ccx448_fe_mul(&Y, &a, &g);
    ccx448_fe_mul(&Y, &Y, &t);
    ccx448_fe_mul(&Z, &f, &g);
    r->X = X;
    r->Y = Y;
    r->Z = Z;
}

static void ge_double(struct cced448_ge *r, const struct cced448_ge *p)
{
    struct ccx448_fe b, c, d, e, h, j, t;
    struct ccx448_fe X, Y, Z;

    ccx448_fe_add(&t, &p->X, &p->Y);
    ccx448_fe_sq(&b, &t);
    ccx448_fe_sq(&c, &p->X);
    ccx448_fe_sq(&d, &p->Y);
    ccx448_fe_add(&e, &c, &d);
    ccx448_fe_sq(&h, &p->Z);
    ccx448_fe_add(&t, &h, &h);
    ccx448_fe_sub(&j, &e, &t);
    ccx448_fe_sub(&t, &b, &e);
    ccx448_fe_mul(&X, &t, &j);
    ccx448_fe_sub(&t, &c, &d);
    ccx448_fe_mul(&Y, &e, &t);
    ccx448_fe_mul(&Z, &e, &j);
    r->X = X;
    r->Y = Y;
    r->Z = Z;
}

static void ge_scalarmult(struct cced448_ge *r, const struct cced448_ge *p,
                          const uint8_t s[CCED448_PRIVATE_KEY_SIZE])
{
    struct cced448_ge q, sum;

    q.X = (struct ccx448_fe){{0}};
    q.Y = ED448_ONE;
    q.Z = ED448_ONE;
    for (int pos = 455; pos >= 0; pos--) {
        uint64_t bit = (uint64_t)((s[pos >> 3] >> (pos & 7)) & 1);

        ge_double(&q, &q);
        ge_add(&sum, &q, p);
        ge_select(&q, &sum, &q, bit);
    }
    *r = q;
}

static void ge_encode(uint8_t s[CCED448_PUBLIC_KEY_SIZE], const struct cced448_ge *p)
{
    struct ccx448_fe zi, x, y;
    uint8_t xb[CCX448_KEY_SIZE];
    uint8_t yb[CCX448_KEY_SIZE];

    ccx448_fe_invert(&zi, &p->Z);
    ccx448_fe_mul(&x, &p->X, &zi);
    ccx448_fe_mul(&y, &p->Y, &zi);
    ccx448_fe_tobytes(yb, &y);
    ccx448_fe_tobytes(xb, &x);
    cc_memcpy(s, yb, CCX448_KEY_SIZE);
    s[CCED448_PUBLIC_KEY_SIZE - 1] = (uint8_t)((xb[0] & 1u) << 7);
}

static int ge_decode(struct cced448_ge *r, const uint8_t s[CCED448_PUBLIC_KEY_SIZE])
{
    static const uint8_t zero[CCX448_KEY_SIZE] = {0};
    struct ccx448_fe y, y2, u, v, t, x, zero_fe;
    uint8_t yb[CCX448_KEY_SIZE];
    uint8_t xb[CCX448_KEY_SIZE];
    unsigned sign = (unsigned)(s[CCED448_PUBLIC_KEY_SIZE - 1] >> 7);

    /* The 57th octet carries only the sign; y must be below 2^448 and p. */
    if ((s[CCED448_PUBLIC_KEY_SIZE - 1] & 0x7fu) != 0) {
        return -1;
    }
    cc_memcpy(yb, s, CCX448_KEY_SIZE);
    if (ccx448_fe_frombytes_canonical(&y, yb) != 0) {
        return -1;
    }
    ccx448_fe_sq(&y2, &y);
    ccx448_fe_sub(&u, &y2, &ED448_ONE);
    ccx448_fe_mul(&t, &y2, &ED448_D);
    ccx448_fe_sub(&v, &t, &ED448_ONE);
    ccx448_fe_invert(&t, &v);
    ccx448_fe_mul(&t, &t, &u);
    if (ccx448_fe_sqrt(&x, &t) != 0) {
        return -1;
    }
    ccx448_fe_tobytes(xb, &x);
    if (cc_cmp_safe(CCX448_KEY_SIZE, xb, zero) == 0 && sign != 0) {
        return -1;
    }
    if ((unsigned)(xb[0] & 1u) != sign) {
        cc_memset(&zero_fe, 0, sizeof(zero_fe));
        ccx448_fe_sub(&x, &zero_fe, &x);
    }
    r->X = x;
    r->Y = y;
    r->Z = ED448_ONE;
    return 0;
}

static void ed448_hash(uint8_t out[CCED448_SIGNATURE_SIZE], const uint8_t *first, size_t first_len,
                       const uint8_t *second, size_t second_len, const void *msg, size_t msg_len)
{
    static const uint8_t dom4[10] = {'S', 'i', 'g', 'E', 'd', '4', '4', '8', 0x00, 0x00};
    struct ccsha3_ctx ctx;

    ccshake256_init(&ctx);
    ccshake_update(&ctx, sizeof(dom4), dom4);
    if (first_len != 0) {
        ccshake_update(&ctx, first_len, first);
    }
    if (second_len != 0) {
        ccshake_update(&ctx, second_len, second);
    }
    if (msg_len != 0) {
        ccshake_update(&ctx, msg_len, msg);
    }
    ccshake_final(&ctx);
    ccshake_squeeze(&ctx, CCED448_SIGNATURE_SIZE, out);
}

/* Prunes the 57-byte secret scalar as section 5.2.5 requires. */
static void ed448_prune(uint8_t s[CCED448_PRIVATE_KEY_SIZE], const uint8_t *seed,
                        uint8_t h[CCED448_SIGNATURE_SIZE])
{
    ccshake256(CCED448_SIGNATURE_SIZE, h, CCED448_PRIVATE_KEY_SIZE, seed);
    cc_memcpy(s, h, CCED448_PRIVATE_KEY_SIZE - 1);
    s[CCED448_PRIVATE_KEY_SIZE - 1] = 0;
    s[0] &= 252;
    s[CCED448_PRIVATE_KEY_SIZE - 2] |= 128;
}

int cced448_keygen(uint8_t pub[CCED448_PUBLIC_KEY_SIZE], uint8_t priv[CCED448_PRIVATE_KEY_SIZE],
                   const uint8_t random[CCED448_PRIVATE_KEY_SIZE])
{
    struct cced448_ge b, p;
    uint8_t h[CCED448_SIGNATURE_SIZE];
    uint8_t s[CCED448_PRIVATE_KEY_SIZE];

    cc_memcpy(priv, random, CCED448_PRIVATE_KEY_SIZE);
    ed448_prune(s, priv, h);
    ge_base(&b);
    ge_scalarmult(&p, &b, s);
    ge_encode(pub, &p);
    cc_clear(sizeof(h), h);
    cc_clear(sizeof(s), s);
    return 0;
}

int cced448_sign(uint8_t sig[CCED448_SIGNATURE_SIZE], const void *msg, size_t msg_len,
                 const uint8_t priv[CCED448_PRIVATE_KEY_SIZE])
{
    struct cced448_ge b, p;
    uint8_t h[CCED448_SIGNATURE_SIZE];
    uint8_t s[CCED448_PRIVATE_KEY_SIZE];
    uint8_t r[CCED448_PRIVATE_KEY_SIZE];
    uint8_t k[CCED448_PRIVATE_KEY_SIZE];
    uint8_t pub[CCED448_PUBLIC_KEY_SIZE];
    uint8_t rbuf[CCED448_SIGNATURE_SIZE];
    uint8_t kbuf[CCED448_SIGNATURE_SIZE];

    ed448_prune(s, priv, h);
    ge_base(&b);
    ge_scalarmult(&p, &b, s);
    ge_encode(pub, &p);

    ed448_hash(rbuf, h + CCED448_PRIVATE_KEY_SIZE, CCED448_PRIVATE_KEY_SIZE, NULL, 0, msg, msg_len);
    sc_reduce(r, rbuf, sizeof(rbuf));
    ge_scalarmult(&p, &b, r);
    ge_encode(sig, &p);

    ed448_hash(kbuf, sig, CCED448_PUBLIC_KEY_SIZE, pub, CCED448_PUBLIC_KEY_SIZE, msg, msg_len);
    sc_reduce(k, kbuf, sizeof(kbuf));
    sc_muladd(sig + CCED448_PUBLIC_KEY_SIZE, k, s, r);

    cc_clear(sizeof(h), h);
    cc_clear(sizeof(s), s);
    cc_clear(sizeof(r), r);
    cc_clear(sizeof(k), k);
    cc_clear(sizeof(rbuf), rbuf);
    cc_clear(sizeof(kbuf), kbuf);
    return 0;
}

int cced448_verify(const uint8_t sig[CCED448_SIGNATURE_SIZE], const void *msg, size_t msg_len,
                   const uint8_t pub[CCED448_PUBLIC_KEY_SIZE])
{
    struct cced448_ge r, a, b, s, k, t;
    uint8_t kbuf[CCED448_SIGNATURE_SIZE];
    uint8_t scalar[CCED448_PRIVATE_KEY_SIZE];
    uint8_t lhs[CCED448_PUBLIC_KEY_SIZE];
    uint8_t rhs[CCED448_PUBLIC_KEY_SIZE];

    if (sc_is_canonical(sig + CCED448_PUBLIC_KEY_SIZE) == 0) {
        return -1;
    }
    if (ge_decode(&r, sig) != 0 || ge_decode(&a, pub) != 0) {
        return -1;
    }
    ge_base(&b);
    ed448_hash(kbuf, sig, CCED448_PUBLIC_KEY_SIZE, pub, CCED448_PUBLIC_KEY_SIZE, msg, msg_len);
    sc_reduce(scalar, kbuf, sizeof(kbuf));
    ge_scalarmult(&s, &b, sig + CCED448_PUBLIC_KEY_SIZE);
    ge_scalarmult(&k, &a, scalar);
    ge_add(&t, &r, &k);
    ge_encode(lhs, &s);
    ge_encode(rhs, &t);
    return cc_cmp_safe(CCED448_PUBLIC_KEY_SIZE, lhs, rhs) == 0 ? 0 : -1;
}
