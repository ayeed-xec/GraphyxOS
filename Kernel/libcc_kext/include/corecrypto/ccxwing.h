/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * X-Wing (draft-connolly-cfrg-xwing-kem): a hybrid key encapsulation mechanism
 * combining ML-KEM-768 with X25519, for a key exchange that stays secure if
 * either component holds. The construction is the draft's, sitting on top of
 * the ML-KEM (ccmlkem.h) and X25519 (cccurve25519.h) already in this library;
 * nothing new is introduced below them.
 *
 * The decapsulation key is only a 32-byte seed. Key generation expands it with
 * SHAKE256 to 96 bytes and takes ML-KEM's d, z and the X25519 scalar from the
 * three 32-byte pieces, so the encapsulation key is pk_M || pk_X and is
 * reproducible from the seed alone. As with ccmlkem.h, the randomness is a
 * caller argument: a kernel caller fills `sk` (and `eseed` for encapsulation)
 * from ccrng_generate().
 *
 * Sizes, draft section 5.1:
 *
 *   decapsulation key (seed)      32 bytes
 *   encapsulation key           1216 bytes   (1184 ML-KEM + 32 X25519)
 *   ciphertext                  1120 bytes   (1088 ML-KEM + 32 X25519)
 *   shared secret                 32 bytes
 *
 * The shared secret is the draft's Combiner (section 5.3):
 *
 *   ss = SHA3-256(ss_M || ss_X || ct_X || pk_X || XWingLabel)
 *
 * with XWingLabel the six bytes 5c 2e 2f 2f 5e 5c, and the ciphertext laid out
 * as ct_M || ct_X, the ML-KEM ciphertext leading.
 *
 * The draft makes ML-KEM's encapsulation key check (FIPS 203 section 7.2)
 * mandatory on encapsulation, so ccxwing_encaps performs it. Decapsulation
 * follows section 5.5 exactly: an X25519 component that is a low-order point
 * yields an all-zero ss_X and no rejection, because the combiner binds ct_X
 * and pk_X regardless.
 */

#ifndef _CORECRYPTO_CCXWING_H_
#define _CORECRYPTO_CCXWING_H_

#include <stddef.h>
#include <stdint.h>

/* The seed that is the whole decapsulation key, and the encapsulation seed. */
#define CCXWING_SEED_NBYTES 32
#define CCXWING_ESEED_NBYTES 64
/* Section 5.1 sizes. */
#define CCXWING_PK_NBYTES 1216
#define CCXWING_SK_NBYTES 32
#define CCXWING_CT_NBYTES 1120
#define CCXWING_SS_NBYTES 32
/* The pieces those sizes are made of: ML-KEM-768 (FIPS 203 Table 2) and X25519. */
#define CCXWING_MLKEM_PK_NBYTES 1184
#define CCXWING_MLKEM_CT_NBYTES 1088
#define CCXWING_X25519_NBYTES 32

/*
 * GenerateKeyPairDerand (section 5.2.1): expand the 32-byte seed with SHAKE256
 * and write the 1216-byte encapsulation key. The seed itself is the
 * decapsulation key, so `pk` is all that is written.
 *
 * Returns 0, or -1 for a NULL argument.
 */
int ccxwing_keygen(const uint8_t sk[CCXWING_SEED_NBYTES], uint8_t pk[CCXWING_PK_NBYTES]);

/*
 * EncapsulateDerand (section 5.4.1): eseed[0:32] is the ML-KEM message,
 * eseed[32:64] the X25519 ephemeral scalar. Writes ct = ct_M || ct_X and the
 * combined shared secret. `ct` may not overlap `pk`.
 *
 * Returns 0, or -1 for a NULL argument or an encapsulation key that fails
 * ML-KEM's check (FIPS 203 section 7.2).
 */
int ccxwing_encaps(const uint8_t pk[CCXWING_PK_NBYTES], const uint8_t eseed[CCXWING_ESEED_NBYTES],
                   uint8_t ct[CCXWING_CT_NBYTES], uint8_t ss[CCXWING_SS_NBYTES]);

/*
 * Decapsulate (section 5.5): re-expand the seed, decapsulate ct_M, run X25519
 * on ct_X with sk_X, and combine. As with ML-KEM, a ciphertext that does not
 * round-trip is not an error: the combiner produces a different secret.
 *
 * Returns 0, or -1 for a NULL argument.
 */
int ccxwing_decaps(const uint8_t sk[CCXWING_SEED_NBYTES], const uint8_t ct[CCXWING_CT_NBYTES],
                   uint8_t ss[CCXWING_SS_NBYTES]);

#endif /* _CORECRYPTO_CCXWING_H_ */
