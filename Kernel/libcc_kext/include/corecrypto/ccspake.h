/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SPAKE2+ (RFC 9383) over P-256 with SHA-256, HKDF-SHA256 and HMAC-SHA256.
 *
 * A password-authenticated key exchange: the server holds a registration
 * record derived from the password, so a stolen database does not let an
 * attacker impersonate the client without an offline guess per attempt.
 *
 * The transcript (RFC 9383 section 3.3) carries the context string and the
 * two identity strings, each with its 8-byte little-endian length; the module
 * caps them at CCSPAKE_MAX_CONTEXT_NBYTES and CCSPAKE_MAX_ID_NBYTES so every
 * buffer has a fixed size. Points are SEC1 uncompressed (0x04 || X || Y).
 *
 * P-256's cofactor is 1, so an on-curve point is in the prime-order subgroup:
 * checking the curve (ccp256_point_valid) is the whole membership check
 * RFC 9383 section 6 asks for.
 */

#ifndef _CORECRYPTO_CCSPAKE_H_
#define _CORECRYPTO_CCSPAKE_H_

#include <corecrypto/ccp256.h>

#define CCSPAKE_P256_POINT_NBYTES CCEC_P256_POINT_NBYTES
#define CCSPAKE_P256_SCALAR_NBYTES 32
#define CCSPAKE_P256_KEY_NBYTES 32

#define CCSPAKE_MAX_CONTEXT_NBYTES 128
#define CCSPAKE_MAX_ID_NBYTES 64

/* The registration record: w0 and w1 from the password, and L = w1*P. */
typedef struct {
    unsigned char w0[CCSPAKE_P256_SCALAR_NBYTES];
    unsigned char w1[CCSPAKE_P256_SCALAR_NBYTES];
    unsigned char l[CCSPAKE_P256_POINT_NBYTES];
} ccspake_p256_record;

/*
 * Registration (RFC 9383 section 3.2): w0s and w1s are the two halves of a
 * 64-byte PBKDF output. The server keeps the record; the client keeps w0, w1.
 */
int ccspake_p256_register(ccspake_p256_record *rec,
                          const unsigned char w0s[CCSPAKE_P256_SCALAR_NBYTES],
                          const unsigned char w1s[CCSPAKE_P256_SCALAR_NBYTES]);

/* The transcript prefix both sides agree on before any share is exchanged. */
typedef struct {
    unsigned char prefix[8 + CCSPAKE_MAX_CONTEXT_NBYTES + 8 + CCSPAKE_MAX_ID_NBYTES + 8 +
                         CCSPAKE_MAX_ID_NBYTES];
    size_t prefix_len;
} ccspake_p256_transcript;

int ccspake_p256_transcript_init(ccspake_p256_transcript *tt, size_t context_len,
                                 const void *context, size_t id_prover_len, const void *id_prover,
                                 size_t id_verifier_len, const void *id_verifier);

typedef struct {
    unsigned char k_main[CCSPAKE_P256_KEY_NBYTES];
    unsigned char k_shared[CCSPAKE_P256_KEY_NBYTES];
    unsigned char k_confirm_p[CCSPAKE_P256_KEY_NBYTES];
    unsigned char k_confirm_v[CCSPAKE_P256_KEY_NBYTES];
} ccspake_p256_keys;

typedef struct {
    unsigned char w0[CCSPAKE_P256_SCALAR_NBYTES];
    unsigned char w1[CCSPAKE_P256_SCALAR_NBYTES];
    unsigned char x[CCSPAKE_P256_SCALAR_NBYTES];
    unsigned char share_p[CCSPAKE_P256_POINT_NBYTES];
    ccspake_p256_transcript tt;
} ccspake_p256_prover;

/* shareP = X = x*P + w0*M. `x` is the ephemeral scalar, in [1, n-1]. */
int ccspake_p256_prover_start(ccspake_p256_prover *p,
                              const unsigned char w0[CCSPAKE_P256_SCALAR_NBYTES],
                              const unsigned char w1[CCSPAKE_P256_SCALAR_NBYTES],
                              const unsigned char x[CCSPAKE_P256_SCALAR_NBYTES],
                              const ccspake_p256_transcript *tt,
                              unsigned char share_p[CCSPAKE_P256_POINT_NBYTES]);

/*
 * Given the verifier's share, writes Z and V, then the key schedule:
 * K_main = Hash(TT), K_confirmP||K_confirmV = HKDF(K_main, "ConfirmationKeys"),
 * K_shared = HKDF(K_main, "SharedKey"). Returns -1 for a share off the curve.
 */
int ccspake_p256_prover_finish(ccspake_p256_prover *p,
                               const unsigned char share_v[CCSPAKE_P256_POINT_NBYTES],
                               unsigned char z[CCSPAKE_P256_POINT_NBYTES],
                               unsigned char v[CCSPAKE_P256_POINT_NBYTES], ccspake_p256_keys *keys);

typedef struct {
    unsigned char w0[CCSPAKE_P256_SCALAR_NBYTES];
    unsigned char l[CCSPAKE_P256_POINT_NBYTES];
    unsigned char y[CCSPAKE_P256_SCALAR_NBYTES];
    unsigned char share_v[CCSPAKE_P256_POINT_NBYTES];
    ccspake_p256_transcript tt;
} ccspake_p256_verifier;

/* shareV = Y = y*P + w0*N, from the record's w0 and L and the ephemeral y. */
int ccspake_p256_verifier_start(ccspake_p256_verifier *ver,
                                const unsigned char w0[CCSPAKE_P256_SCALAR_NBYTES],
                                const unsigned char l[CCSPAKE_P256_POINT_NBYTES],
                                const unsigned char y[CCSPAKE_P256_SCALAR_NBYTES],
                                const ccspake_p256_transcript *tt,
                                unsigned char share_v[CCSPAKE_P256_POINT_NBYTES]);

int ccspake_p256_verifier_finish(ccspake_p256_verifier *ver,
                                 const unsigned char share_p[CCSPAKE_P256_POINT_NBYTES],
                                 unsigned char z[CCSPAKE_P256_POINT_NBYTES],
                                 ccspake_p256_keys *keys);

/* confirmP = MAC(K_confirmP, shareV); confirmV = MAC(K_confirmV, shareP). */
int ccspake_p256_confirm_p(const ccspake_p256_keys *keys,
                           const unsigned char share_v[CCSPAKE_P256_POINT_NBYTES],
                           unsigned char out[CCSPAKE_P256_KEY_NBYTES]);
int ccspake_p256_confirm_v(const ccspake_p256_keys *keys,
                           const unsigned char share_p[CCSPAKE_P256_POINT_NBYTES],
                           unsigned char out[CCSPAKE_P256_KEY_NBYTES]);

/* Constant-time comparison of two confirmation tags: 0 when they match. */
int ccspake_p256_check_confirm(const unsigned char expected[CCSPAKE_P256_KEY_NBYTES],
                               const unsigned char got[CCSPAKE_P256_KEY_NBYTES]);

#endif /* _CORECRYPTO_CCSPAKE_H_ */
