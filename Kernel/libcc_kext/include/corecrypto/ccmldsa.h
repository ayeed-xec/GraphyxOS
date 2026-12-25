/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ML-DSA (FIPS 204): the module-lattice signature scheme, in the three
 * parameter sets the standard defines, for the kernel's signed-image and
 * attestation paths.
 *
 * Key generation takes the 32-byte seed xi. Signing takes the 32-byte rnd the
 * standard's hedged variant fills from an RNG; 32 zero bytes give the
 * deterministic variant. Verification takes a caller-supplied message and
 * signature, and returns 0 only for a signature the standard accepts.
 *
 * Sizes, FIPS 204 Table 2:
 *
 *                    pk      sk      sig
 *   ML-DSA-44       1312    2560    2420
 *   ML-DSA-65       1952    4032    3309
 *   ML-DSA-87       2592    4896    4627
 *
 * Stack: the signer holds y, w and the hint in one frame, about 20 KiB for
 * ML-DSA-87, which is more than a kernel stack carries; verification needs
 * about 8 KiB.
 */

#ifndef _CORECRYPTO_CCMLDSA_H_
#define _CORECRYPTO_CCMLDSA_H_

#include <stddef.h>
#include <stdint.h>

#define CCMLDSA_SEED_NBYTES 32
#define CCMLDSA_RND_NBYTES 32

enum ccmldsa_param {
    CCMLDSA_44 = 0,
    CCMLDSA_65 = 1,
    CCMLDSA_87 = 2,
};

size_t ccmldsa_pk_nbytes(enum ccmldsa_param param);
size_t ccmldsa_sk_nbytes(enum ccmldsa_param param);
size_t ccmldsa_sig_nbytes(enum ccmldsa_param param);

/* ML-DSA.KeyGen (Algorithm 6) from the 32-byte seed xi. Returns 0, or -1 for a
 * bad parameter set or a NULL argument. */
int ccmldsa_keygen(enum ccmldsa_param param, const uint8_t xi[CCMLDSA_SEED_NBYTES], uint8_t *pk,
                   uint8_t *sk);

/* ML-DSA.Sign (Algorithm 7): rnd is the 32-byte hedging value; all zero, or
 * NULL, gives the deterministic variant. Returns 0, or -1 for a bad argument. */
int ccmldsa_sign(enum ccmldsa_param param, const uint8_t *sk, const uint8_t rnd[CCMLDSA_RND_NBYTES],
                 const void *msg, size_t msg_len, uint8_t *sig);

/* ML-DSA.Verify (Algorithm 8). Returns 0 when the signature is valid, -1 for a
 * malformed argument, and -2 when the signature does not verify. */
int ccmldsa_verify(enum ccmldsa_param param, const uint8_t *pk, const void *msg, size_t msg_len,
                   const uint8_t *sig);

#endif /* _CORECRYPTO_CCMLDSA_H_ */
