/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ML-KEM (FIPS 203): the module-lattice key encapsulation mechanism, in the
 * three parameter sets the standard defines. The kernel needs it for hybrid
 * key exchange, so the shared secret side is the only interface: key
 * generation, encapsulation and decapsulation, each taking the randomness from
 * the caller so a test can pin the standard's vectors.
 *
 * The seeds are what FIPS 203 calls d (the key generation seed) and z (the
 * implicit-rejection seed for decapsulation); a caller in the kernel fills both
 * from ccrng_generate(). Encapsulation takes the 32-byte message m the standard
 * hashes with the encapsulation key.
 *
 * Sizes, FIPS 203 Table 2:
 *
 *                      pk      sk      ct     ss
 *   ML-KEM-512         800    1632     768     32
 *   ML-KEM-768        1184    2400    1088     32
 *   ML-KEM-1024       1568    3168    1568     32
 *
 * Decapsulation is constant time in the sense the standard requires: the
 * re-encryption comparison never branches on secret data, and the rejection
 * value is selected with a mask.
 */

#ifndef _CORECRYPTO_CCMLKEM_H_
#define _CORECRYPTO_CCMLKEM_H_

#include <stddef.h>
#include <stdint.h>

/* Both seeds are 32 bytes (FIPS 203 section 7.1). */
#define CCMLKEM_SEED_NBYTES 32
/* The message encapsulated, and the shared secret produced. */
#define CCMLKEM_MSG_NBYTES 32
#define CCMLKEM_SS_NBYTES 32

enum ccmlkem_param {
    CCMLKEM_512 = 0,
    CCMLKEM_768 = 1,
    CCMLKEM_1024 = 2,
};

/* The byte counts of FIPS 203 Table 2; 0 for an unknown parameter set. */
size_t ccmlkem_pk_nbytes(enum ccmlkem_param param);
size_t ccmlkem_sk_nbytes(enum ccmlkem_param param);
size_t ccmlkem_ct_nbytes(enum ccmlkem_param param);

/*
 * ML-KEM.KeyGen (Algorithm 19) with the standard's internal randomness made
 * explicit: `d` and `z` are the two 32-byte seeds. Writes the encapsulation key
 * and the decapsulation key, which carries the encapsulation key, H(ek) and z
 * after the PKE secret key as the standard lays it out.
 *
 * Returns 0, or -1 for an unknown parameter set or a NULL argument.
 */
int ccmlkem_keygen(enum ccmlkem_param param, const uint8_t d[CCMLKEM_SEED_NBYTES],
                   const uint8_t z[CCMLKEM_SEED_NBYTES], uint8_t *pk, uint8_t *sk);

/*
 * ML-KEM.Encaps (Algorithm 20) with the message m supplied: (K, r) = G(m || H(ek))
 * and the ciphertext is the PKE encryption under r. `ct` may not overlap `pk`.
 *
 * Returns 0, or -1 for an unknown parameter set or a NULL argument.
 */
int ccmlkem_encaps(enum ccmlkem_param param, const uint8_t *pk, const uint8_t m[CCMLKEM_MSG_NBYTES],
                   uint8_t *ct, uint8_t ss[CCMLKEM_SS_NBYTES]);

/*
 * ML-KEM.Decaps (Algorithm 21): decrypt, re-encrypt, and fall back to
 * J(z || c) when the ciphertext does not round-trip. A malformed ciphertext is
 * not an error here; the standard makes it a different shared secret.
 *
 * Returns 0, or -1 for an unknown parameter set or a NULL argument.
 */
int ccmlkem_decaps(enum ccmlkem_param param, const uint8_t *sk, const uint8_t *ct,
                   uint8_t ss[CCMLKEM_SS_NBYTES]);

#endif /* _CORECRYPTO_CCMLKEM_H_ */
