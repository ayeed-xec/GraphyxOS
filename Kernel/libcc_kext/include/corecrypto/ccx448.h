/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * X448 (RFC 7748): the Diffie-Hellman function on Curve448.
 *
 * A private key is 56 bytes of scalar. `ccx448_keygen` fills it from 56
 * random bytes, clamps it as section 5 requires (clear the two low bits of
 * the first byte and set the top bit of the last) and multiplies it by the
 * standard base point u = 5. `ccx448` multiplies the scalar by a public
 * u-coordinate and masks the top bit of the point, per section 5.
 *
 * Neither function can fail, so both return 0. A low-order input point gives
 * the all-zero output and nothing in the return value says so.
 *
 * Ed448 uses the same field GF(2^448 - 2^224 - 1); its field interface is
 * declared at the bottom of this header, in the style of cced25519.h, so
 * ed448.c can include only this header for the shared arithmetic.
 */

#ifndef _CORECRYPTO_CCX448_H_
#define _CORECRYPTO_CCX448_H_

#include <corecrypto/cc.h>
#include <stdint.h>

#define CCX448_KEY_SIZE 56
#define CCX448_SCALAR_SIZE 56

int ccx448(uint8_t out[CCX448_KEY_SIZE], const uint8_t scalar[CCX448_SCALAR_SIZE],
           const uint8_t point[CCX448_KEY_SIZE]);
/* Multiplies the clamped private key by the base point u = 5. */
int ccx448_keygen(uint8_t pub[CCX448_KEY_SIZE], uint8_t priv[CCX448_KEY_SIZE],
                  const uint8_t random[CCX448_KEY_SIZE]);

/*
 * Field elements mod p = 2^448 - 2^224 - 1, as eight 56-bit limbs in
 * uint64_t, little-endian. Limbs stay below 2^56 after every operation.
 */
struct ccx448_fe {
    uint64_t v[8];
};

/* Decodes 56 bytes and masks the top bit, per RFC 7748 section 5. */
int ccx448_fe_frombytes(struct ccx448_fe *h, const uint8_t s[CCX448_KEY_SIZE]);
/* Decodes 56 bytes and returns -1 unless the value is below p. */
int ccx448_fe_frombytes_canonical(struct ccx448_fe *h, const uint8_t s[CCX448_KEY_SIZE]);
/* Reduces to the canonical representative and writes 56 bytes. */
void ccx448_fe_tobytes(uint8_t s[CCX448_KEY_SIZE], const struct ccx448_fe *h);
void ccx448_fe_add(struct ccx448_fe *h, const struct ccx448_fe *f, const struct ccx448_fe *g);
void ccx448_fe_sub(struct ccx448_fe *h, const struct ccx448_fe *f, const struct ccx448_fe *g);
void ccx448_fe_mul(struct ccx448_fe *h, const struct ccx448_fe *f, const struct ccx448_fe *g);
void ccx448_fe_sq(struct ccx448_fe *h, const struct ccx448_fe *f);
/* h = f^-1; h = 0 when f = 0. */
void ccx448_fe_invert(struct ccx448_fe *h, const struct ccx448_fe *f);
/* Returns 0 and a square root in h when f has one, -1 otherwise. */
int ccx448_fe_sqrt(struct ccx448_fe *h, const struct ccx448_fe *f);

#endif /* _CORECRYPTO_CCX448_H_ */
