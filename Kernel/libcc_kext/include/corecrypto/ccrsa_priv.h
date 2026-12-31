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
 * A key pair as FIPS 186-5 A.1.3 makes it, with an odd exponent between 2^16
 * and 2^256. nbits may also be odd or as low as 512, which FIPS does not allow
 * and Security asks for (ADR-648); it goes up to CCRSA_MAX_MODULUS_BITS. rng
 * gives the primes, rng_test what testing them needs; they may be the same. The
 * pair has been used once and checked when this returns CCERR_OK.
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
 * Decryption gives one error, CCERR_RSA_PADDING, after the same work, for every
 * fault it finds once the block is decrypted, a message longer than the room
 * included, and then leaves out and *out_len alone. With PKCS #1 v1.5 that a
 * block was good is itself something an attacker can use (Bleichenbacher, 1998):
 * prefer OAEP.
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

/*
 * The encodings of RFC 8017 alone, for callers that do the raw operation
 * themselves. Security takes hash, salt and message as they come, so the
 * lengths need not be those of the hash.
 *
 * Blocks of signatures are bytes. That of EMSA-PSS has em_bits / 8 + 1 of them,
 * em_bits being the bits of the modulus less one: where em_bits is a multiple of
 * eight, the first is zero. A NULL oid leaves the DigestInfo out. The functions
 * that check a block return CCERR_OK only for the one right block.
 */
int ccrsa_emsa_pkcs1v15_encode(size_t em_len, uint8_t *em, size_t digest_len, const uint8_t *digest,
                               const uint8_t *oid);
int ccrsa_emsa_pkcs1v15_verify(size_t em_len, const uint8_t *em, size_t digest_len,
                               const uint8_t *digest, const uint8_t *oid);
int ccrsa_emsa_pss_encode(const struct ccdigest_info *di, const struct ccdigest_info *mgfdi,
                          size_t salt_len, const uint8_t *salt, size_t digest_len,
                          const uint8_t *digest, size_t em_bits, uint8_t *em);
int ccrsa_emsa_pss_decode(const struct ccdigest_info *di, const struct ccdigest_info *mgfdi,
                          size_t salt_len, size_t digest_len, const uint8_t *digest, size_t em_bits,
                          const uint8_t *em);

/*
 * Blocks of encryption are limbs, least significant first, as the raw
 * operations take them; r_size is the block in bytes, and whole limbs are
 * written. *out_len is the room at out and becomes the length of the message.
 * The two decoders without a key behave as the decryptions above do.
 */
int ccrsa_eme_pkcs1v15_encode(struct ccrng_state *rng, size_t r_size, cc_unit *r, size_t in_len,
                              const uint8_t *in);
int ccrsa_eme_pkcs1v15_decode(size_t *out_len, uint8_t *out, size_t r_size, const cc_unit *s);
int ccrsa_oaep_encode(const struct ccdigest_info *di, struct ccrng_state *rng, size_t r_size,
                      cc_unit *r, size_t in_len, const uint8_t *in);
int ccrsa_oaep_decode(const struct ccdigest_info *di, size_t *out_len, uint8_t *out, size_t r_size,
                      const cc_unit *s);

/*
 * The same with implicit rejection (draft-irtf-cfrg-rsa-guidance): a wrong
 * block gives no error but a message that depends on the key and the ciphertext
 * and says nothing else, so that nobody can ask this function which blocks are
 * good. out has room for any message, r_size - 11 bytes.
 */
int ccrsa_eme_pkcs1v15_decode_safe(ccrsa_full_ctx_t fk, size_t *out_len, uint8_t *out,
                                   size_t r_size, const cc_unit *s);

#endif /* _CORECRYPTO_CCRSA_PRIV_H_ */
