/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RSA (RFC 8017, FIPS 186-5): keys, the raw operations, signatures and
 * encryption.
 *
 * A key is a context its owner allocates with ccrsa_pub_ctx_size() or
 * ccrsa_full_ctx_size() bytes, for a modulus of so many bytes, and tells its
 * length in limbs with ccrsa_ctx_n() before it is filled in. Filling it in sets
 * that length to what the key really has, which is never more.
 *
 * In memory, with n limbs in the modulus and k = n / 2 + 1 for each prime:
 *
 *   public:   zm (header, m[n], R^2[n]), e[n]
 *   full:     public, d[n], zp (header, p[k], R^2[k]), zq (the same),
 *             dp[k], dq[k], qinv[k]
 *
 * p is the larger prime. A function returns CCERR_OK or an error, and moduli
 * have at most CCRSA_MAX_MODULUS_BITS. Time and memory accesses show the
 * lengths of a key and nothing else about its private part.
 */

#ifndef _CORECRYPTO_CCRSA_H_
#define _CORECRYPTO_CCRSA_H_

#include <corecrypto/cc.h>
#include <corecrypto/cc_priv.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/ccn.h>
#include <corecrypto/ccrng.h>
#include <corecrypto/cczp.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 8192, and in the kernel, whose own limit is RSA_MAX_KEY_BITSIZE, 4096. */
#if defined(KERNEL) || defined(__KERNEL__)
#define CCRSA_MAX_MODULUS_BITS 4096
#else
#define CCRSA_MAX_MODULUS_BITS 8192
#endif
#define CCRSA_MAX_MODULUS_BYTES (CCRSA_MAX_MODULUS_BITS / 8)

/* Both are only the header of their modulus; the limbs follow it. */
struct ccrsa_pub_ctx {
    struct cczp zm;
};
struct ccrsa_full_ctx {
    struct cczp zm;
};
typedef struct ccrsa_pub_ctx *ccrsa_pub_ctx_t;
typedef struct ccrsa_full_ctx *ccrsa_full_ctx_t;

#define ccrsa_header_n_ (sizeof(struct cczp) / sizeof(cc_unit))
#define ccrsa_prime_n_(_n_) ((_n_) / 2 + 1)
#define ccrsa_size_n_(_size_) (((_size_) + sizeof(cc_unit) - 1) / sizeof(cc_unit))

#define ccrsa_pub_ctx_n_(_n_) (ccrsa_header_n_ + 3 * (_n_))
#define ccrsa_full_ctx_n_(_n_)                                                                     \
    (ccrsa_pub_ctx_n_(_n_) + (_n_) + 2 * ccrsa_header_n_ + 7 * ccrsa_prime_n_(_n_))

/* Bytes of a context whose modulus takes _size_ bytes. */
#define ccrsa_pub_ctx_size(_size_) ccn_sizeof_n(ccrsa_pub_ctx_n_(ccrsa_size_n_(_size_)))
#define ccrsa_full_ctx_size(_size_) ccn_sizeof_n(ccrsa_full_ctx_n_(ccrsa_size_n_(_size_)))

#define ccrsa_pub_ctx_decl(_size_, _name_)                                                         \
    cc_ctx_decl_vla(struct ccrsa_pub_ctx, ccrsa_pub_ctx_size(_size_), _name_)
#define ccrsa_full_ctx_decl(_size_, _name_)                                                        \
    cc_ctx_decl_vla(struct ccrsa_full_ctx, ccrsa_full_ctx_size(_size_), _name_)

/* What is where. These take either context, as long as it has the field. */
#define ccrsa_unit_(_ctx_, _at_) ((cc_unit *)(void *)(_ctx_) + (_at_))
#define ccrsa_ctx_zm(_ctx_) ((cczp_t)(void *)(_ctx_))
#define ccrsa_ctx_n(_ctx_) (ccrsa_ctx_zm(_ctx_)->n)
#define ccrsa_ctx_m(_ctx_) ccrsa_unit_(_ctx_, ccrsa_header_n_)
#define ccrsa_ctx_e(_ctx_) ccrsa_unit_(_ctx_, ccrsa_header_n_ + 2 * ccrsa_ctx_n(_ctx_))
#define ccrsa_ctx_public(_full_) ((ccrsa_pub_ctx_t)(void *)(_full_))
#define ccrsa_ctx_d(_full_) ccrsa_unit_(_full_, ccrsa_pub_ctx_n_(ccrsa_ctx_n(_full_)))
#define ccrsa_private_(_full_, _headers_, _primes_)                                                \
    ccrsa_unit_(_full_, ccrsa_pub_ctx_n_(ccrsa_ctx_n(_full_)) + ccrsa_ctx_n(_full_) +              \
                            ccrsa_header_n_ * (_headers_) +                                        \
                            ccrsa_prime_n_(ccrsa_ctx_n(_full_)) * (_primes_))
#define ccrsa_ctx_private_zp(_full_) ((cczp_t)(void *)ccrsa_private_(_full_, 0, 0))
#define ccrsa_ctx_private_zq(_full_) ((cczp_t)(void *)ccrsa_private_(_full_, 1, 2))
#define ccrsa_ctx_private_dp(_full_) ccrsa_private_(_full_, 2, 4)
#define ccrsa_ctx_private_dq(_full_) ccrsa_private_(_full_, 2, 5)
#define ccrsa_ctx_private_qinv(_full_) ccrsa_private_(_full_, 2, 6)

/* Bits of the modulus, and the bytes a signature or a ciphertext has. */
static inline size_t ccrsa_pubkeylength(ccrsa_pub_ctx_t pubk)
{
    return cczp_bitlen(ccrsa_ctx_zm(pubk));
}

static inline size_t ccrsa_block_size(ccrsa_pub_ctx_t pubk)
{
    return CC_BITLEN_TO_BYTELEN(ccrsa_pubkeylength(pubk));
}

/* A public key from big-endian bytes, and from limbs. The modulus has to be
   odd, and the exponent odd, above 1 and below the modulus. */
int ccrsa_make_pub(ccrsa_pub_ctx_t pubk, size_t e_nbytes, const uint8_t *e, size_t m_nbytes,
                   const uint8_t *m);
int ccrsa_init_pub(ccrsa_pub_ctx_t pubk, const cc_unit *m, const cc_unit *e);

/* out = in^e and out = in^d mod m, both n limbs, for an in below m. The private
   one gives a result only after checking it with the public exponent. */
int ccrsa_pub_crypt(ccrsa_pub_ctx_t pubk, cc_unit *out, const cc_unit *in);
int ccrsa_priv_crypt(ccrsa_full_ctx_t fk, cc_unit *out, const cc_unit *in);

/*
 * RSASSA-PKCS1-v1_5. `oid` is the digest's, DER with tag and length; NULL signs
 * the bytes with no DigestInfo around them. *sig_len is the room at sig and
 * becomes the signature's length.
 */
int ccrsa_sign_pkcs1v15(ccrsa_full_ctx_t fk, const uint8_t *oid, size_t digest_len,
                        const uint8_t *digest, size_t *sig_len, uint8_t *sig);

/*
 * Verification says CCERR_VALID_SIGNATURE, CCERR_INVALID_SIGNATURE, or
 * CCERR_PARAMETER for what cannot be a signature of this key. Beside the
 * answer, a good signature leaves the constant below at fault_canary, computed
 * from a second comparison, so that skipping one branch is not enough to pass.
 */
extern const uint8_t CCRSA_PKCS1_FAULT_CANARY[16];
extern const uint8_t CCRSA_PSS_FAULT_CANARY[16];

int ccrsa_verify_pkcs1v15_digest(ccrsa_pub_ctx_t pubk, const uint8_t *oid, size_t digest_len,
                                 const uint8_t *digest, size_t sig_len, const uint8_t *sig,
                                 uint8_t *fault_canary);

/* The same in the form of the kernel's table: 0 with the answer at `valid`, or
   an error and false. */
int ccrsa_verify_pkcs1v15(ccrsa_pub_ctx_t pubk, const uint8_t *oid, size_t digest_len,
                          const uint8_t *digest, size_t sig_len, const uint8_t *sig, bool *valid);

/* RSASSA-PSS with MGF1 over mgfdi and a salt of exactly salt_len bytes. */
int ccrsa_sign_pss(ccrsa_full_ctx_t fk, const struct ccdigest_info *hashdi,
                   const struct ccdigest_info *mgfdi, size_t salt_len, struct ccrng_state *rng,
                   size_t digest_len, const uint8_t *digest, size_t *sig_len, uint8_t *sig);
int ccrsa_verify_pss_digest(ccrsa_pub_ctx_t pubk, const struct ccdigest_info *di,
                            const struct ccdigest_info *mgfdi, size_t digest_len,
                            const uint8_t *digest, size_t sig_len, const uint8_t *sig,
                            size_t salt_len, uint8_t *fault_canary);

/*
 * The PKCS #1 forms: RSAPublicKey, also inside a SubjectPublicKeyInfo when it is
 * read, and RSAPrivateKey with two primes. The first function of each three
 * says how many limbs the modulus has, or 0 for anything else than such a key.
 * What follows the key is not looked at. A private key is accepted only when
 * all its numbers belong together.
 */
cc_size ccrsa_import_pub_n(size_t len, const uint8_t *der);
int ccrsa_import_pub(ccrsa_pub_ctx_t pubk, size_t len, const uint8_t *der);
size_t ccrsa_export_pub_size(ccrsa_pub_ctx_t pubk);
int ccrsa_export_pub(ccrsa_pub_ctx_t pubk, size_t len, uint8_t *der);

cc_size ccrsa_import_priv_n(size_t len, const uint8_t *der);
int ccrsa_import_priv(ccrsa_full_ctx_t fk, size_t len, const uint8_t *der);
size_t ccrsa_export_priv_size(ccrsa_full_ctx_t fk);
int ccrsa_export_priv(ccrsa_full_ctx_t fk, size_t len, uint8_t *der);

/* The numbers as big-endian bytes without leading zeros. Each length is the
   room on the way in; `exponent` is e of a public key and d of a full one. */
int ccrsa_get_pubkey_components(ccrsa_pub_ctx_t pubk, uint8_t *modulus, size_t *modulus_len,
                                uint8_t *exponent, size_t *exponent_len);
int ccrsa_get_fullkey_components(ccrsa_full_ctx_t fk, uint8_t *modulus, size_t *modulus_len,
                                 uint8_t *exponent, size_t *exponent_len, uint8_t *p, size_t *p_len,
                                 uint8_t *q, size_t *q_len);

#endif /* _CORECRYPTO_CCRSA_H_ */
