/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RSA signing (RFC 8017): RSASSA-PKCS1-v1_5 and RSASSA-PSS, with an optional
 * CRT private operation.
 *
 * A `struct ccrsa_priv_ctx` is filled by `ccrsa_priv_ctx_init()` from the
 * big-endian magnitudes of n, e and d, plus the optional p, q, dP, dQ and
 * qInv. When all five CRT values are present the private operation uses them
 * (m1 = c^dP mod p, m2 = c^dQ mod q, h = qInv (m1 - m2) mod p, m = m2 + q h);
 * otherwise it computes m = c^d mod n directly. qInv is q^-1 mod p, the
 * PKCS#1 coefficient, as `openssl pkey -text` prints it.
 *
 * Signatures are raw big-endian residues of the modulus length. Both sign
 * functions write exactly `sig_len` bytes and require it to equal the
 * modulus length. Digests are the caller's own hash of the message; the
 * supported digests are `ccsha256_di()` and `ccsha1_di()`, and an unknown
 * descriptor is an "algorithm mismatch" and returns -1.
 *
 * RSASSA-PSS follows the RFC 8017 profile with MGF1 over the same digest and
 * a salt as long as the digest. The salt bytes are an input to signing so a
 * caller (and a test) can pin them; verification takes the salt length and
 * recovers the salt from the encoding, the way OpenSSL's verifier does.
 *
 * `ccrsa_verify_pkcs1v15()` for a public context is declared in
 * <corecrypto/ccrsa.h> and defined in src/rsa/rsa.c; including this header
 * includes that one, so signing and verification arrive together. Every
 * verification below returns 0 for a valid signature and -1 otherwise
 * (NULL, bad modulus size, signature longer than the modulus, digest or
 * algorithm mismatch, malformed padding, verification failure).
 */

#ifndef _CORECRYPTO_CCRSA_SIGN_H_
#define _CORECRYPTO_CCRSA_SIGN_H_

#include <corecrypto/cc.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/ccrsa.h>

#include <stddef.h>
#include <stdint.h>

/* The largest p or q for a modulus that fits CCRSA_MAX_MODULUS_BITS. */
#define CCRSA_MAX_PRIME_BYTES (CCRSA_MAX_MODULUS_BYTES / 2)

typedef struct ccrsa_priv_ctx *ccrsa_priv_ctx_t;

#define ccrsa_priv_ctx_decl(_name_) struct ccrsa_priv_ctx _name_[1]

struct ccrsa_priv_ctx {
    int has_crt;
    size_t modulus_bits;
    size_t modulus_len; /* bytes, ceil(modulus_bits / 8) */
    size_t exponent_len;
    size_t d_len;
    size_t p_len;
    size_t q_len;
    size_t dp_len;
    size_t dq_len;
    size_t qinv_len;
    uint8_t modulus[CCRSA_MAX_MODULUS_BYTES];
    uint8_t exponent[CCRSA_MAX_EXPONENT_BYTES];
    uint8_t d[CCRSA_MAX_MODULUS_BYTES];
    uint8_t p[CCRSA_MAX_PRIME_BYTES];
    uint8_t q[CCRSA_MAX_PRIME_BYTES];
    uint8_t dp[CCRSA_MAX_PRIME_BYTES];
    uint8_t dq[CCRSA_MAX_PRIME_BYTES];
    uint8_t qinv[CCRSA_MAX_PRIME_BYTES];
};

/* The key material `ccrsa_priv_ctx_init()` copies. CRT values are optional,
   but either all five are set or none of them is; each pointer is paired with
   its own byte length because a magnitude may be shorter than the modulus. */
struct ccrsa_priv_key {
    size_t modulus_bits;
    const uint8_t *modulus;
    size_t modulus_len;
    const uint8_t *exponent;
    size_t exponent_len;
    const uint8_t *d;
    size_t d_len;
    const uint8_t *p;
    size_t p_len;
    const uint8_t *q;
    size_t q_len;
    const uint8_t *dp;
    size_t dp_len;
    const uint8_t *dq;
    size_t dq_len;
    const uint8_t *qinv;
    size_t qinv_len;
};

/* Fills the caller-owned context. Returns 0, or -1 when the key does not fit
   the fixed context, a length is inconsistent with the modulus, d is missing,
   or the CRT values are only partly present. */
int ccrsa_priv_ctx_init(struct ccrsa_priv_ctx *ctx, const struct ccrsa_priv_key *key);

/* EMSA-PKCS1-v1_5 encoding of `digest` and the private operation. `sig` is
   exactly `sig_len` = modulus_len bytes. Returns 0 or -1. */
int ccrsa_sign_pkcs1v15(const struct ccrsa_priv_ctx *ctx, const struct ccdigest_info *di,
                        const uint8_t *digest, size_t sig_len, uint8_t *sig);

/* RSASSA-PSS with MGF1 over `di` and `salt_len` == di->output_size. `salt` is
   that many bytes. `sig` is exactly `sig_len` = modulus_len bytes. Returns 0
   or -1. */
int ccrsa_sign_pss(const struct ccrsa_priv_ctx *ctx, const struct ccdigest_info *di,
                   const uint8_t *digest, const uint8_t *salt, size_t salt_len, size_t sig_len,
                   uint8_t *sig);

/* RSASSA-PSS verification with the public key. `salt_len` must equal
   di->output_size; the salt itself is recovered from the encoding. Returns 0
   or -1. */
int ccrsa_verify_pss(const struct ccrsa_pub_ctx *ctx, const struct ccdigest_info *di,
                     const uint8_t *digest, size_t salt_len, size_t sig_len, const uint8_t *sig);

#endif /* _CORECRYPTO_CCRSA_SIGN_H_ */
