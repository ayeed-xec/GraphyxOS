/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * X25519 (RFC 7748): the Diffie-Hellman function on Curve25519.
 *
 * A private key is 32 bytes of scalar; `ccx25519_base` multiplies it by the
 * standard base point u = 9, and `ccx25519` by a public key u-coordinate.
 * Both clamp the scalar as section 5 requires (clear the three low bits of the
 * first byte and the top bit of the last, set bit 254) and both accept any
 * 32-byte point: the top bit of the point is masked, per section 5.
 *
 * Neither function can fail, so both return 0. A low-order input point gives
 * the all-zero output and nothing in the return value says so; a caller that
 * needs to reject it checks `ccx25519_verify_zero` on the result.
 */

#ifndef _CORECRYPTO_CCCURVE25519_H_
#define _CORECRYPTO_CCCURVE25519_H_

#include <corecrypto/cc.h>

#define CCX25519_KEY_SIZE 32

int ccx25519(uint8_t out[CCX25519_KEY_SIZE], const uint8_t scalar[CCX25519_KEY_SIZE],
             const uint8_t point[CCX25519_KEY_SIZE]);
/* Multiplies by the base point u = 9; returns 0, the scalar is clamped here. */
int ccx25519_base(uint8_t out[CCX25519_KEY_SIZE], const uint8_t scalar[CCX25519_KEY_SIZE]);

/* Returns 1 when all 32 bytes are zero, 0 otherwise, without branching on them. */
int ccx25519_verify_zero(const uint8_t value[CCX25519_KEY_SIZE]);

/*
 * The whole exchange: *shared_secret_nbytes is the room and becomes 32. A wrong
 * length, a NULL argument, or a public key of small order, whose secret is zero
 * whatever the private key is, gives -1 and leaves the output alone.
 */
int ccx25519_shared_secret(size_t private_key_nbytes, const uint8_t *private_key,
                           size_t public_key_nbytes, const uint8_t *public_key,
                           size_t *shared_secret_nbytes, uint8_t *shared_secret);

#endif /* _CORECRYPTO_CCCURVE25519_H_ */
