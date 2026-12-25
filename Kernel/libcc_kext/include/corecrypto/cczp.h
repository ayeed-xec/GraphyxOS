/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Modular arithmetic over a prime field: a modulus and the operations on
 * values reduced modulo it.
 *
 * A field element is a big-endian byte string exactly zp->modulus_bytes long,
 * zero padded on the left, which is the wire form the SRP and DH code already
 * uses. Every operation that takes a field element checks that it is less
 * than the modulus; an argument at or above the modulus, a NULL pointer, or a
 * modulus that is even (or one) is an error and the call returns -1. The
 * modulus itself is not copied: it must outlive the cczp that points at it.
 *
 * The arithmetic is Montgomery's over `uint32_t` limbs, the same shape as
 * src/rsa/bn.c. cczp_pow takes its exponent as a big-endian byte string of any
 * length, so the Fermat inverse can pass p - 2 and callers can pass an
 * exponent wider than the modulus.
 */

#ifndef _CORECRYPTO_CCZP_H_
#define _CORECRYPTO_CCZP_H_

#include <stddef.h>
#include <stdint.h>

/* 4096 bits: the widest modulus these operations accept. */
#define CCZP_MAX_MODULUS_BYTES 512

struct cczp {
    /* The prime modulus, big endian, modulus_bytes long. */
    const uint8_t *modulus;
    size_t modulus_bytes;
};

/* RFC 5054 Appendix A: N, big endian, the 1024-bit SRP group (g = 2). */
extern const struct cczp cczp_group_1024;

/*
 * The 2048-bit MODP group of RFC 3526 group 14, the 2048-bit group SRP
 * deployments pair with the RFC 5054 1024-bit one.
 */
extern const struct cczp cczp_group_2048;

/* The NIST P-256 prime, 2^256 - 2^224 + 2^192 + 2^96 - 1, big endian. */
extern const struct cczp cczp_group_p256;

/*
 * Point `zp` at `modulus`. Returns -1 for a NULL argument, a zero length, a
 * length over CCZP_MAX_MODULUS_BYTES, or a modulus that is even or one.
 */
int cczp_init(struct cczp *zp, const uint8_t *modulus, size_t modulus_bytes);

/* r = a + b mod p. */
int cczp_add(const struct cczp *zp, uint8_t *r, const uint8_t *a, const uint8_t *b);

/* r = a - b mod p. */
int cczp_sub(const struct cczp *zp, uint8_t *r, const uint8_t *a, const uint8_t *b);

/* r = a * b mod p. `r` may alias `a` or `b`. */
int cczp_mul(const struct cczp *zp, uint8_t *r, const uint8_t *a, const uint8_t *b);

/* r = a^2 mod p. */
int cczp_sqr(const struct cczp *zp, uint8_t *r, const uint8_t *a);

/*
 * r = base^exp mod p. The exponent is a big-endian byte string of exp_len
 * bytes and may be wider than the modulus; a zero-length exponent is 0.
 */
int cczp_pow(const struct cczp *zp, uint8_t *r, const uint8_t *base, const uint8_t *exp,
             size_t exp_len);

/* r = a^-1 mod p, by Fermat's little theorem (a^(p-2)); a may not be zero. */
int cczp_inv(const struct cczp *zp, uint8_t *r, const uint8_t *a);

/*
 * Compare two field elements: -1, 0 or 1. A NULL argument, a bad modulus or a
 * value at or above the modulus also returns -1.
 */
int cczp_cmp(const struct cczp *zp, const uint8_t *a, const uint8_t *b);

/* 1 if a is zero, 0 if it is not, -1 for a bad argument. */
int cczp_is_zero(const struct cczp *zp, const uint8_t *a);

#endif /* _CORECRYPTO_CCZP_H_ */
