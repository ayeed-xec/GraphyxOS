/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NIST P-256 (secp256r1) key agreement and signatures.
 *
 * The curve by its own name, for the protocols built on it (ccspake, ccsae,
 * ccckg, ccsigma, ccecies). <corecrypto/ccec.h> has keys and signatures for any
 * curve. A private key is a 32-byte
 * big-endian scalar in [1, n-1]; a public key is the 64-byte concatenation of
 * the affine coordinates X || Y, each 32 bytes big-endian, with no SEC1 0x04
 * prefix. Every function returns 0 on success and -1 on any rejection: a
 * public key that does not decode to a point on y^2 = x^3 - 3x + b over GF(p),
 * a scalar out of range, or an r/s pair outside [1, n-1]. Nothing aborts.
 *
 * ECDH returns the X coordinate of [d]Q, as NIST SP 800-56A and RFC 5114 use
 * it. ECDSA signing derives its nonce with RFC 6979 (HMAC-SHA256) from the
 * private key and the message hash; `nonce32` is optional extra input to that
 * derivation (RFC 6979 section 3.6), not the nonce itself. Pass NULL to get the
 * deterministic signature the RFC's test vectors specify.
 *
 * The implementation is src/ecc/p256.c and the base-point table beside it:
 * fixed-size limb arithmetic, no allocation, and fixed-window scalar
 * multiplications whose control flow does not depend on the scalar.
 */

#ifndef _CORECRYPTO_CCP256_H_
#define _CORECRYPTO_CCP256_H_

#include <corecrypto/cc.h>

#define CCEC_P256_PUBKEY_NBYTES 64
#define CCEC_P256_PRIVKEY_NBYTES 32
#define CCEC_P256_HASH_NBYTES 32

size_t ccec_p256_pubkey_nbytes(void);
size_t ccec_p256_privkey_nbytes(void);

/*
 * Derives a key pair from 32 caller-supplied random bytes. The bytes are
 * reduced modulo n (one conditional subtraction); the impossible zero scalar
 * is replaced by one. `pub` is written as X || Y.
 */
int ccp256_keygen(unsigned char pub[CCEC_P256_PUBKEY_NBYTES],
                  unsigned char priv[CCEC_P256_PRIVKEY_NBYTES],
                  const unsigned char random32[CCEC_P256_PRIVKEY_NBYTES]);

/* out = X([priv]pub), 32 bytes big-endian. */
int ccp256_ecdh(unsigned char out[CCEC_P256_HASH_NBYTES],
                const unsigned char pub[CCEC_P256_PUBKEY_NBYTES],
                const unsigned char priv[CCEC_P256_PRIVKEY_NBYTES]);

/*
 * Signs the 32-byte message hash. `nonce32` may be NULL; when non-NULL its 32
 * bytes are additional data for the RFC 6979 nonce derivation.
 */
int ccp256_ecdsa_sign(unsigned char r[CCEC_P256_HASH_NBYTES],
                      unsigned char s[CCEC_P256_HASH_NBYTES],
                      const unsigned char msg_hash32[CCEC_P256_HASH_NBYTES],
                      const unsigned char priv[CCEC_P256_PRIVKEY_NBYTES],
                      const unsigned char nonce32[CCEC_P256_PRIVKEY_NBYTES]);

/* Returns 0 only for a valid signature with 1 <= r,s < n. */
int ccp256_ecdsa_verify(const unsigned char r[CCEC_P256_HASH_NBYTES],
                        const unsigned char s[CCEC_P256_HASH_NBYTES],
                        const unsigned char msg_hash32[CCEC_P256_HASH_NBYTES],
                        const unsigned char pub[CCEC_P256_PUBKEY_NBYTES]);

/*
 * Full-point and scalar-field arithmetic, for the password-authenticated key
 * exchanges (ccspake, ccsae) and collaborative key generation (ccckg), which
 * need P + Q and [k]P as points and arithmetic modulo the group order rather
 * than ECDH's X coordinate alone.
 *
 * A point here is SEC1 uncompressed, 0x04 || X || Y, 65 bytes: the wire format
 * those protocols hash and transmit. Every point function returns 0 on success
 * and -1 when an input is not on the curve or a result is infinity; the scalar
 * functions take any 32 bytes, reduce them modulo n and are total over Z_n.
 */
#define CCEC_P256_POINT_NBYTES 65

int ccp256_point_add(unsigned char out[CCEC_P256_POINT_NBYTES],
                     const unsigned char a[CCEC_P256_POINT_NBYTES],
                     const unsigned char b[CCEC_P256_POINT_NBYTES]);

/* out = -a, the point with the same X and Y negated modulo p. */
int ccp256_point_neg(unsigned char out[CCEC_P256_POINT_NBYTES],
                     const unsigned char a[CCEC_P256_POINT_NBYTES]);

/* out = [k]p, and out = [k]G for the base point. */
int ccp256_point_mul(unsigned char out[CCEC_P256_POINT_NBYTES],
                     const unsigned char k[CCEC_P256_PRIVKEY_NBYTES],
                     const unsigned char p[CCEC_P256_POINT_NBYTES]);
int ccp256_point_mul_base(unsigned char out[CCEC_P256_POINT_NBYTES],
                          const unsigned char k[CCEC_P256_PRIVKEY_NBYTES]);

/* 0 when the 65 bytes decode to a point on the curve. */
int ccp256_point_valid(const unsigned char p[CCEC_P256_POINT_NBYTES]);

int ccp256_scalar_add(unsigned char out[32], const unsigned char a[32], const unsigned char b[32]);
int ccp256_scalar_sub(unsigned char out[32], const unsigned char a[32], const unsigned char b[32]);
int ccp256_scalar_mul(unsigned char out[32], const unsigned char a[32], const unsigned char b[32]);

/* out = a^-1 mod n; -1 for a zero scalar. */
int ccp256_scalar_inv(unsigned char out[32], const unsigned char a[32]);

/* out = in mod n, for any 32 bytes. */
void ccp256_scalar_reduce(unsigned char out[32], const unsigned char in[32]);

/*
 * The point with the given X coordinate and Y parity: RFC 7664's hunting and
 * pecking needs "is x^3 + ax + b a square, and which root". Returns -1 when X
 * is not below p or the right-hand side is not a quadratic residue, so the
 * caller can move to the next candidate.
 */
int ccp256_point_from_x(unsigned char out[CCEC_P256_POINT_NBYTES],
                        const unsigned char x[CCEC_P256_PRIVKEY_NBYTES], int y_lsb);

#endif /* _CORECRYPTO_CCP256_H_ */
