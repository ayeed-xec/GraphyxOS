/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RSA public-key operations the kernel needs: RSASSA-PKCS1-v1_5 signature
 * verification (RFC 8017 §8.2.2) and the modular exponentiation behind it.
 *
 * The arithmetic works on `uint32_t` limbs in big-endian order: limb 0 holds
 * the most significant 32 bits. Every operand of `ccbn_mod_exp()` is exactly
 * `len_words` limbs, so the caller can pass shorter values left-aligned with
 * zero limbs. No function allocates; all working space lives in the context or
 * on the caller's stack.
 */

#ifndef _CORECRYPTO_CCRSA_H_
#define _CORECRYPTO_CCRSA_H_

#include <corecrypto/cc.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/ccn.h>

#include <stddef.h>
#include <stdint.h>

#define CCRSA_MAX_MODULUS_BITS 4096
#define CCRSA_MAX_MODULUS_BYTES (CCRSA_MAX_MODULUS_BITS / 8)
#define CCRSA_MAX_MODULUS_WORDS (CCRSA_MAX_MODULUS_BITS / 32)
/* 65537 is three bytes; leave room for larger public exponents. */
#define CCRSA_MAX_EXPONENT_BYTES 64

typedef struct ccrsa_pub_ctx *ccrsa_pub_ctx_t;

#define ccrsa_pub_ctx_decl(_size_, _name_) struct ccrsa_pub_ctx _name_[1]
#define ccrsa_ctx_n(_ctx_) ((_ctx_)->n)

struct ccrsa_pub_ctx {
    size_t n; /* modulus words, as `ccrsa_ctx_n()` writes it */
    size_t modulus_bits;
    size_t modulus_len; /* bytes, ceil(modulus_bits / 8) */
    size_t exponent_len;
    uint8_t modulus[CCRSA_MAX_MODULUS_BYTES];
    uint8_t exponent[CCRSA_MAX_EXPONENT_BYTES];
};

/*
 * Copies the public key into `ctx`. `modulus` is `ceil(modulus_bits / 8)`
 * big-endian bytes (the DER INTEGER magnitude, without a leading zero) and
 * `exponent` is `exponent_len` big-endian bytes. Returns 0, or -1 when the key
 * does not fit the fixed context or is structurally unusable.
 */
int ccrsa_pub_ctx_init(struct ccrsa_pub_ctx *ctx, size_t modulus_bits, const uint8_t *modulus,
                       const uint8_t *exponent, size_t exponent_len);

/*
 * EMSA-PKCS1-v1_5 verification. `di` selects the DigestInfo prefix and must be
 * `ccsha256_di()` or `ccsha1_di()`; `expected_digest` is `di->output_size`
 * bytes of the caller's own hash of the message; `sig` is the `sig_len`-byte
 * signature. Returns 0 when the signature is valid and -1 otherwise, including
 * a wrong length, s >= n, missing/short 0x01 padding, an unknown digest and a
 * digest mismatch. The recovered message is never compared byte by byte.
 */
int ccrsa_verify_pkcs1v15(const struct ccrsa_pub_ctx *ctx, const struct ccdigest_info *di,
                          const uint8_t *expected_digest, size_t sig_len, const uint8_t *sig);

/*
 * dst = base^exp mod modulus over `len_words` big-endian limbs, by Montgomery
 * square-and-multiply. `modulus` must be odd and at least 3, `len_words` in
 * 1..CCRSA_MAX_MODULUS_WORDS, and `base` below 2^(32*len_words). Returns 0, or
 * -1 for an unusable modulus or length. `dst` may alias `base`.
 */
int ccbn_mod_exp(uint32_t *dst, const uint32_t *base, const uint32_t *exp, const uint32_t *modulus,
                 size_t len_words);

#endif /* _CORECRYPTO_CCRSA_H_ */
