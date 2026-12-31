/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The part of RSA that only CommonCrypto and Security call: making private
 * keys, and encryption.
 */

#ifndef _CORECRYPTO_CCRSA_PRIV_H_
#define _CORECRYPTO_CCRSA_PRIV_H_

#include <corecrypto/ccrsa.h>

/*
 * A key pair as FIPS 186-5 A.1.3 makes it, with an odd exponent between 2^16 and
 * 2^256. rng gives the primes, rng_test what testing them needs; they may be the
 * same. The pair has been used once and checked when this returns CCERR_OK.
 *
 * nbits is anything from 512 to 4096, as on macOS. The standard has only even
 * sizes from 2048 on: less than that is weak, 512 bits can be factored at little
 * cost, and choosing the size is the caller's part.
 */
#define CCRSA_MIN_GENERATED_BITS 512
int ccrsa_generate_fips186_key(size_t nbits, ccrsa_full_ctx_t fk, size_t e_nbytes, const uint8_t *e,
                               struct ccrng_state *rng, struct ccrng_state *rng_test);

/* A private key from its primes, in either order, and from m, e and d, which
   takes a random number to find the primes. ccrsa_make_priv()
   refuses p and q whose lengths are a byte or more apart, but does not look whether
   they are prime: a key of others gives CCERR_INTEGRITY when it is used. */
int ccrsa_make_priv(ccrsa_full_ctx_t fk, size_t e_nbytes, const uint8_t *e, size_t p_nbytes,
                    const uint8_t *p, size_t q_nbytes, const uint8_t *q);
int ccrsa_recover_priv(ccrsa_full_ctx_t fk, size_t m_nbytes, const uint8_t *m, size_t e_nbytes,
                       const uint8_t *e, size_t d_nbytes, const uint8_t *d,
                       struct ccrng_state *rng);

/*
 * RSAES-PKCS1-v1_5 and RSAES-OAEP. *out_len is the room at out and becomes the
 * length written. OAEP uses one digest for the label and for MGF1.
 *
 * Decryption gives one error, after the same work, for every fault it finds
 * once the block is decrypted, a message longer than the room included, and
 * then leaves out and *out_len alone. With PKCS #1 v1.5 that a block was good
 * is itself something an attacker can use (Bleichenbacher, 1998): prefer OAEP.
 */
int ccrsa_encrypt_eme_pkcs1v15(ccrsa_pub_ctx_t pubk, struct ccrng_state *rng, size_t *out_len,
                               uint8_t *out, size_t in_len, const uint8_t *in);
int ccrsa_decrypt_eme_pkcs1v15(ccrsa_full_ctx_t fk, size_t *out_len, uint8_t *out, size_t in_len,
                               const uint8_t *in);
int ccrsa_encrypt_oaep(ccrsa_pub_ctx_t pubk, const struct ccdigest_info *di,
                       struct ccrng_state *rng, size_t *out_len, uint8_t *out, size_t in_len,
                       const uint8_t *in, size_t label_len, const uint8_t *label);
int ccrsa_decrypt_oaep(ccrsa_full_ctx_t fk, const struct ccdigest_info *di, size_t *out_len,
                       uint8_t *out, size_t in_len, const uint8_t *in, size_t label_len,
                       const uint8_t *label);

#endif /* _CORECRYPTO_CCRSA_PRIV_H_ */
