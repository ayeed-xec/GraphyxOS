/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The NIST curves below ccec: y^2 = x^3 - 3x + b over a prime field, with a
 * prime number of points. Two kinds of code work on them. The functions here
 * take any of the five curves. P-256, P-384 and P-521 also have code of their
 * own, several times as fast (p256.c, p384.c, p521.c), which a curve names in
 * `fast`; what the two compute is the same, and the tests compare them.
 *
 * Both take numbers as big-endian bytes, as many as the curve's size: a scalar
 * or a coordinate, and two coordinates for a point. They return 0, or -1 for a
 * scalar that is not in [1, q - 1] or a point that is not on the curve, and
 * that is all their time tells of the scalar.
 */

#ifndef LIBCC_KEXT_ECC_CURVE_H
#define LIBCC_KEXT_ECC_CURVE_H

#include "../ccn/ccn_priv.h"

#include <corecrypto/ccdigest.h>
#include <corecrypto/ccec.h>

/* P-521. */
#define CURVE_MAX_N 9
#define CURVE_MAX_BYTES 66

/* Bytes that hedge a signature's nonce. */
#define CURVE_HEDGE_BYTES 32

struct curve_engine {
    /* out = [k] point, or [k] G when point is NULL. */
    int (*mul)(uint8_t *out, const uint8_t *k, const uint8_t *point);
    /* ECDSA of the number e below 2^bits. `hedge` may be NULL. */
    int (*sign)(uint8_t *r, uint8_t *s, const uint8_t *e, const uint8_t *k, const uint8_t *hedge);
    int (*verify)(const uint8_t *r, const uint8_t *s, const uint8_t *e, const uint8_t *point);
};
extern const struct curve_engine ccp256_engine;
extern const struct curve_engine ccp384_engine;
extern const struct curve_engine ccp521_engine;

/* Numbers are in Montgomery form; the prime and the order take n limbs each. */
struct ccec_cp {
    size_t bits; /* of the prime and of the order */
    const struct cczp *p;
    const struct cczp *q;
    const struct curve_engine *fast; /* or NULL */
    cc_unit b[CURVE_MAX_N];
    cc_unit gx[CURVE_MAX_N];
    cc_unit gy[CURVE_MAX_N];
    /* RFC 9380's Z and a square root of -Z, where hash-to-curve is defined. */
    cc_unit z[CURVE_MAX_N];
    cc_unit root[CURVE_MAX_N];
};

static inline cc_size curve_n(ccec_const_cp_t cp)
{
    return cczp_n(cp->p);
}

static inline size_t curve_bytes(ccec_const_cp_t cp)
{
    return CC_BITLEN_TO_BYTELEN(cp->bits);
}

/* x = X / Z and y = Y / Z, in Montgomery form; infinity is (0 : 1 : 0). */
struct curve_point {
    cc_unit x[CURVE_MAX_N];
    cc_unit y[CURVE_MAX_N];
    cc_unit z[CURVE_MAX_N];
};

/* Room for intermediate values, secret ones too: the caller wipes it. */
struct curve_scratch {
    cc_unit t[5][CURVE_MAX_N];
    struct curve_point r;
    cc_unit ws[CCN_INVMOD_WS(CURVE_MAX_N)]; /* the most any of these needs */
};

/* r = a + b for any two points, equal ones and infinity included. r may be one of them. */
void curve_add(ccec_const_cp_t cp, struct curve_point *r, const struct curve_point *a,
               const struct curve_point *b, struct curve_scratch *s);

/* The point as bytes, or -1 for infinity, and back, or -1 when it is not on the curve. */
int curve_write_point(ccec_const_cp_t cp, uint8_t *out, const struct curve_point *a,
                      struct curve_scratch *s);
int curve_read_point(ccec_const_cp_t cp, struct curve_point *r, const uint8_t *in,
                     struct curve_scratch *s);

/* The point whose x is `in` and whose y is the smaller of the two there are; -1
   when there is none. For public points: the time shows x. */
int curve_lift_x_vartime(ccec_const_cp_t cp, struct curve_point *r, const uint8_t *in,
                         struct curve_scratch *s);

/* The engine for any curve. */
int curve_mul(ccec_const_cp_t cp, uint8_t *out, const uint8_t *k, const uint8_t *point);
int curve_sign(ccec_const_cp_t cp, uint8_t *r, uint8_t *s, const uint8_t *e, const uint8_t *k,
               const uint8_t *hedge);
int curve_verify(ccec_const_cp_t cp, const uint8_t *r, const uint8_t *s, const uint8_t *e,
                 const uint8_t *point);

/*
 * The nonces of RFC 6979 section 3.2 for the private key k and the hash e, both
 * reduced and `len` bytes, with `hedge` as the additional data of section 3.6.
 * Each call of ecdsa_nonce_next() gives the next candidate of `bits` bits.
 */
struct ecdsa_nonce {
    const struct ccdigest_info *di;
    int again;
    uint8_t key[64];
    uint8_t v[64];
};
void ecdsa_nonce_init(struct ecdsa_nonce *nonce, const struct ccdigest_info *di, size_t len,
                      const uint8_t *k, const uint8_t *e, const uint8_t *hedge);
void ecdsa_nonce_next(struct ecdsa_nonce *nonce, size_t bits, uint8_t *out);

/* A full key from its private number, of the curve's size. Of one that is not in
   range nothing stays in the key. */
int ccec_set_priv(ccec_const_cp_t cp, const uint8_t *number, ccec_full_ctx_t key);

#endif /* LIBCC_KEXT_ECC_CURVE_H */
