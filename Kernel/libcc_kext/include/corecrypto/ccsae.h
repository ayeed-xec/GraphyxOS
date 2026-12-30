/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SAE / Dragonfly (RFC 7664) over P-256 with SHA-256.
 *
 * The password element is RFC 7664 section 3.2's hunting and pecking:
 *
 *     base   = SHA-256(max(idA,idB) || min(idA,idB) || password || counter)
 *     temp   = KDF-n(base, "Dragonfly Hunting And Pecking")      (320 bits)
 *     seed   = temp mod (p-1) + 1
 *     PE     = (seed, sqrt(seed^3 - 3*seed + b))
 *
 * with the sign of the square root chosen by lsb(base). The loop always runs
 * k = CCSAE_K rounds even after the first hit, so the time it takes does not
 * say how many rounds were needed, which would otherwise leak the password
 * (RFC 7664 section 3.2.1).
 *
 * The commit and confirm exchanges follow sections 3.3 and 3.4: the element is
 * the negation of mask*PE, the secret is the X coordinate of
 * own-scalar*(peer-element + peer-scalar*PE), and
 *
 *     kck || mk = KDF-n(ss, "Dragonfly Key Derivation")          (40 + 40 bytes)
 *     confirm   = SHA-256(kck || scalar || peer-scalar ||
 *                         element || peer-element || sender-id)
 *
 * P-256's cofactor is 1, so an on-curve point is in the prime-order subgroup.
 */

#ifndef _CORECRYPTO_CCSAE_H_
#define _CORECRYPTO_CCSAE_H_

#include <corecrypto/ccp256.h>

#define CCSAE_P256_POINT_NBYTES CCEC_P256_POINT_NBYTES
#define CCSAE_P256_SCALAR_NBYTES 32
#define CCSAE_P256_KCK_NBYTES 40
#define CCSAE_P256_MK_NBYTES 40
#define CCSAE_P256_CONFIRM_NBYTES 32
#define CCSAE_K 40

typedef enum {
    CCSAE_ROLE_A = 0,
    CCSAE_ROLE_B = 1,
} ccsae_role;

typedef struct {
    ccsae_role role;
    unsigned char pwe[CCSAE_P256_POINT_NBYTES];
    unsigned char scalar[CCSAE_P256_SCALAR_NBYTES];
    unsigned char mask[CCSAE_P256_SCALAR_NBYTES];
    unsigned char commit_scalar[CCSAE_P256_SCALAR_NBYTES];
    unsigned char element[CCSAE_P256_POINT_NBYTES];
} ccsae_p256_state;

/* The password element both peers must derive identically. */
int ccsae_p256_pwe(unsigned char pwe[CCSAE_P256_POINT_NBYTES], size_t password_len,
                   const void *password, size_t id_a_len, const void *id_a, size_t id_b_len,
                   const void *id_b);

/*
 * Commit: `scalar` and `mask` are the caller's randomness. Writes the commit
 * scalar and element to send. Returns -1 if `scalar` is zero modulo n.
 */
int ccsae_p256_commit(ccsae_p256_state *state, ccsae_role role,
                      const unsigned char pwe[CCSAE_P256_POINT_NBYTES],
                      const unsigned char scalar[CCSAE_P256_SCALAR_NBYTES],
                      const unsigned char mask[CCSAE_P256_SCALAR_NBYTES],
                      unsigned char commit_scalar[CCSAE_P256_SCALAR_NBYTES],
                      unsigned char element[CCSAE_P256_POINT_NBYTES]);

/*
 * Confirm exchange: derives the shared secret and the two keys. Returns -1 for
 * a peer element off the curve, an element equal to our own (a reflection), or
 * a zero peer scalar.
 */
int ccsae_p256_finish(ccsae_p256_state *state,
                      const unsigned char peer_scalar[CCSAE_P256_SCALAR_NBYTES],
                      const unsigned char peer_element[CCSAE_P256_POINT_NBYTES],
                      unsigned char kck[CCSAE_P256_KCK_NBYTES],
                      unsigned char mk[CCSAE_P256_MK_NBYTES]);

/* confirm = SHA-256(kck || own scalar || peer scalar || own element || peer
 * element || sender-id), with the sender's own values first. */
int ccsae_p256_confirm(const ccsae_p256_state *state,
                       const unsigned char peer_scalar[CCSAE_P256_SCALAR_NBYTES],
                       const unsigned char peer_element[CCSAE_P256_POINT_NBYTES],
                       size_t sender_id_len, const void *sender_id,
                       const unsigned char kck[CCSAE_P256_KCK_NBYTES],
                       unsigned char out[CCSAE_P256_CONFIRM_NBYTES]);

/* Constant-time comparison of two confirmations: 0 when they match. */
int ccsae_p256_check_confirm(const unsigned char expected[CCSAE_P256_CONFIRM_NBYTES],
                             const unsigned char got[CCSAE_P256_CONFIRM_NBYTES]);

/*
 * Checks a peer's confirmation: the peer put its own values first and appended
 * its own identity, so this hashes peer-scalar, own scalar, peer element, own
 * element and the peer's id, then compares in constant time.
 */
int ccsae_p256_verify_confirm(const ccsae_p256_state *state,
                              const unsigned char peer_scalar[CCSAE_P256_SCALAR_NBYTES],
                              const unsigned char peer_element[CCSAE_P256_POINT_NBYTES],
                              size_t peer_id_len, const void *peer_id,
                              const unsigned char kck[CCSAE_P256_KCK_NBYTES],
                              const unsigned char got[CCSAE_P256_CONFIRM_NBYTES]);

/* Wipes the state's secrets once the exchange is over. */
void ccsae_p256_clear(ccsae_p256_state *state);

#endif /* _CORECRYPTO_CCSAE_H_ */
