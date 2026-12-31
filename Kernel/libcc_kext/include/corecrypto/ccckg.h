/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Collaborative key generation (ccckg) over P-256.
 *
 * Two parties derive a P-256 key pair neither of them can predict alone: a
 * contributor, which may be a weak device that must not hold the key, and an
 * owner, which ends up with the private key. The contributor picks d_c and a
 * nonce rho and commits to both before the owner picks anything, so the owner
 * cannot steer the result; the owner picks d_o and sends d_o*G, and only after
 * that does the contributor open the commitment. The final key is
 * d = d_c + d_o mod n, and both sides derive the same sk from P = d*G.
 *
 * The owner learns d after the opening, which is the point of the protocol;
 * the contributor never does, because it only ever sees d_o*G. The
 * commitment is
 *
 *     SHA-256("GRAPHYX CKG v1 commitment" || d_c || rho)
 *
 * and the shared secret is HKDF-SHA256 over P's X coordinate:
 *
 *     sk = HKDF(nil, P.x, "GRAPHYX CKG v1 shared secret", 32)
 *
 * Every byte of randomness is an input, so the module is deterministic and the
 * caller owns the RNG policy.
 */

#ifndef _CORECRYPTO_CCCKG_H_
#define _CORECRYPTO_CCCKG_H_

#include <corecrypto/ccp256.h>

#define CCCKG_POINT_NBYTES CCEC_P256_POINT_NBYTES
#define CCCKG_SCALAR_NBYTES 32
#define CCCKG_COMMIT_NBYTES 32
#define CCCKG_OPENING_NBYTES 64 /* d_c || rho */
#define CCCKG_SECRET_NBYTES 32

typedef struct {
    unsigned char d_c[CCCKG_SCALAR_NBYTES];
    unsigned char rho[CCCKG_SCALAR_NBYTES];
} ccckg_contributor;

typedef struct {
    unsigned char commitment[CCCKG_COMMIT_NBYTES];
    unsigned char d_o[CCCKG_SCALAR_NBYTES];
    unsigned char share_o[CCCKG_POINT_NBYTES];
    unsigned char d[CCCKG_SCALAR_NBYTES];
} ccckg_owner;

/*
 * Contributor step 1: picks d_c and rho (from the caller's RNG) and sends the
 * commitment. Returns -1 if either scalar is zero modulo n, which would let the
 * peer set the key on its own.
 */
int ccckg_contributor_commit(ccckg_contributor *c, const unsigned char d_c[CCCKG_SCALAR_NBYTES],
                             const unsigned char rho[CCCKG_SCALAR_NBYTES],
                             unsigned char commitment[CCCKG_COMMIT_NBYTES]);

/* Owner step 1: stores the commitment, picks d_o, sends d_o*G. */
int ccckg_owner_share(ccckg_owner *o, const unsigned char commitment[CCCKG_COMMIT_NBYTES],
                      const unsigned char d_o[CCCKG_SCALAR_NBYTES],
                      unsigned char share_o[CCCKG_POINT_NBYTES]);

/*
 * Contributor step 2: given d_o*G, computes P = d_c*G + d_o*G and the shared
 * secret, and writes the opening d_c || rho for the owner.
 */
int ccckg_contributor_finish(const ccckg_contributor *c,
                             const unsigned char share_o[CCCKG_POINT_NBYTES],
                             unsigned char pub[CCCKG_POINT_NBYTES],
                             unsigned char sk[CCCKG_SECRET_NBYTES],
                             unsigned char opening[CCCKG_OPENING_NBYTES]);

/*
 * Owner step 2: checks the opening against the commitment, then d = d_c + d_o
 * and P = d*G. The private key stays in o->d for ccckg_owner_private_key.
 * Returns -1 if the opening does not match the commitment.
 */
int ccckg_owner_finish(ccckg_owner *o, const unsigned char opening[CCCKG_OPENING_NBYTES],
                       unsigned char pub[CCCKG_POINT_NBYTES],
                       unsigned char sk[CCCKG_SECRET_NBYTES]);

/* Copies the owner's private key out; 32 bytes, reduced modulo n. */
void ccckg_owner_private_key(const ccckg_owner *o, unsigned char d[CCCKG_SCALAR_NBYTES]);

#endif /* _CORECRYPTO_CCCKG_H_ */
