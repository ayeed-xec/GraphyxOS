/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Ed448 signatures (RFC 8032 section 5.2, PureEdDSA with an empty context).
 *
 * A private key is the 57-byte seed. `cced448_keygen` copies 57 random bytes
 * into it and derives the 57-byte public key; signing is deterministic and
 * takes the seed. Both use SHAKE256 with the ten-byte dom4 prefix
 * "SigEd448" || 0x00 || 0x00, so this is plain Ed448: no prehash and no
 * caller-supplied context. Signatures are 114 bytes, R (57) || S (57).
 *
 * `cced448_verify` returns 0 for a valid signature and -1 otherwise; it
 * rejects a non-canonical S, a point that fails to decode, and a signature
 * whose recomputed R differs. Comparisons and the scalar multiplication run
 * without branching on secret data. Nothing allocates.
 */

#ifndef _CORECRYPTO_CCED448_H_
#define _CORECRYPTO_CCED448_H_

#include <corecrypto/cc.h>
#include <stddef.h>
#include <stdint.h>

#define CCED448_PRIVATE_KEY_SIZE 57
#define CCED448_PUBLIC_KEY_SIZE 57
#define CCED448_SIGNATURE_SIZE 114

/* Copies `random` to `priv` and derives `pub` from it. Returns 0. */
int cced448_keygen(uint8_t pub[CCED448_PUBLIC_KEY_SIZE], uint8_t priv[CCED448_PRIVATE_KEY_SIZE],
                   const uint8_t random[CCED448_PRIVATE_KEY_SIZE]);
/* Returns 0; the base point is a constant, so it cannot fail to decode. */
int cced448_sign(uint8_t sig[CCED448_SIGNATURE_SIZE], const void *msg, size_t msg_len,
                 const uint8_t priv[CCED448_PRIVATE_KEY_SIZE]);
/* Returns 0 when the signature is valid, -1 otherwise. */
int cced448_verify(const uint8_t sig[CCED448_SIGNATURE_SIZE], const void *msg, size_t msg_len,
                   const uint8_t pub[CCED448_PUBLIC_KEY_SIZE]);

#endif /* _CORECRYPTO_CCED448_H_ */
