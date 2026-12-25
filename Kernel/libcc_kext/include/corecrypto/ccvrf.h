/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * <ccvrf.h>, the VRF the kernel links: ECVRF-EDWARDS25519-SHA512-TAI of
 * RFC 9381, with the factory pattern. Proofs are 80 bytes
 * (Gamma 32 || c 16 || s 32); the output is the RFC's 64-byte beta, the
 * SHA-512 of the suite octet, 0x03, [8]Gamma and a 0x00 tail.
 *
 * The suite is the one the standard's Appendix B.3 pins with test
 * vectors; src/vrf/vrf.c says which transcript repairs to and the host
 * suite checks that proof, public key and output against those vectors.
 * The equivalent ELL2 suite (0x04) of the same RFC is not implemented:
 * it needs the hash-to-curve of RFC 9380 (expand_message_xmd over
 * Elligator2), which this tree has no field square root for yet.
 */

#ifndef _CORECRYPTO_CCVRF_H_
#define _CORECRYPTO_CCVRF_H_

#include <corecrypto/cc.h>
#include <stddef.h>
#include <stdint.h>

#define CCVRFProof_SIZE 80u
#define CCVRFOutput_SIZE 64u

/* The suite's constants: RFC 9381's suite_string is a single octet, 0x03
 * for the TAI suite, and it starts every transcript. */
struct ccvrf_info {
    unsigned char suite_string[1];
};

const struct ccvrf_info *ccvrf_factory_irtfdraft03(void);

#define CCVRF_KEYSIZE_PUBLIC 32u
#define CCVRF_KEYSIZE_PRIVATE 32u

struct ccvrf_ctx {
    unsigned char pub[CCVRF_KEYSIZE_PUBLIC];
};

#define CCVRF_SIZEOF_CTX sizeof(struct ccvrf_ctx)

/* Derives the public key from the 32-byte RFC 8032 seed: the Ed25519
 * basepoint product, clamped as RFC 8032 section 5.1.5 does, so this is
 * the Ed25519 public key of the same seed. */
int ccvrf_derive_public_key(unsigned char pub[CCVRF_KEYSIZE_PUBLIC], size_t priv_nbytes,
                            const unsigned char *priv);

/*
 * Produces the 80-byte proof that `pub`'s VRF of `message` is `output`.
 * `secret` is the 32-byte RFC 8032 seed (not the clamped scalar, not the
 * hashed half): the scalar and the nonce's key material both come out of
 * SHA-512(secret), which is what the RFC's vectors are defined against.
 * The nonce is deterministic — no rng is consulted.
 */
int ccvrf_prove(const struct ccvrf_info *info, const unsigned char *secret, size_t secret_nbytes,
                const unsigned char *message, size_t message_nbytes, unsigned char *output,
                unsigned char *proof);

/* Verifies a proof against the public key (RFC 9381 section 5.3 with
 * validate_key = TRUE, the only mode offered); fills `output` on success. */
int ccvrf_verify(const struct ccvrf_info *info, const unsigned char *pub, size_t pub_nbytes,
                 const unsigned char *message, size_t message_nbytes, const unsigned char *proof,
                 size_t proof_nbytes, unsigned char *output);

/* The 64-byte VRF output of a proof, without verifying it. */
int ccvrf_proof_to_hash(const struct ccvrf_info *info, const unsigned char *proof,
                        size_t proof_nbytes, unsigned char output[CCVRFOutput_SIZE]);

#endif /* _CORECRYPTO_CCVRF_H_ */
