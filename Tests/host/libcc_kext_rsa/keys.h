/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RSA keys in structures of a fixed size, a digest by its descriptor and a PSS
 * salt by its bytes: the form the test programs have had since before the
 * library took the one CommonCrypto calls. Everything here goes through that.
 */

#ifndef LIBCC_KEXT_RSA_KEYS_H
#define LIBCC_KEXT_RSA_KEYS_H

#include <corecrypto/ccrsa_priv.h>
#include <corecrypto/ccsha.h>

#include <string.h>

struct rsa_public {
    size_t modulus_bits;
    size_t modulus_len;
    size_t exponent_len;
    uint8_t modulus[CCRSA_MAX_MODULUS_BYTES];
    uint8_t exponent[CCRSA_MAX_MODULUS_BYTES];
    cc_unit key[ccrsa_pub_ctx_n_(ccrsa_size_n_(CCRSA_MAX_MODULUS_BYTES))];
};

struct rsa_private {
    size_t modulus_len;
    cc_unit key[ccrsa_full_ctx_n_(ccrsa_size_n_(CCRSA_MAX_MODULUS_BYTES))];
};

/* The numbers of a private key: with p and q, or with only d. */
struct rsa_numbers {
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
};

static inline ccrsa_pub_ctx_t rsa_public_key(struct rsa_public *key)
{
    return key == NULL ? NULL : (ccrsa_pub_ctx_t)(void *)key->key;
}

static inline ccrsa_full_ctx_t rsa_private_key(struct rsa_private *key)
{
    return key == NULL ? NULL : (ccrsa_full_ctx_t)(void *)key->key;
}

static inline int rsa_public_made(struct rsa_public *key, int status)
{
    const ccrsa_pub_ctx_t pub = rsa_public_key(key);

    if (status != 0) {
        return -1;
    }
    key->modulus_len = sizeof(key->modulus);
    key->exponent_len = sizeof(key->exponent);
    key->modulus_bits = ccrsa_pubkeylength(pub);
    return ccrsa_get_pubkey_components(pub, key->modulus, &key->modulus_len, key->exponent,
                                       &key->exponent_len);
}

static inline int rsa_public_init(struct rsa_public *key, size_t e_len, const uint8_t *e,
                                  size_t m_len, const uint8_t *m)
{
    if (key == NULL) {
        return ccrsa_make_pub(NULL, e_len, e, m_len, m) == 0 ? 0 : -1;
    }
    ccrsa_ctx_n(rsa_public_key(key)) = ccn_nof(CCRSA_MAX_MODULUS_BITS);
    return rsa_public_made(key, ccrsa_make_pub(rsa_public_key(key), e_len, e, m_len, m));
}

static inline int rsa_public_import(struct rsa_public *key, const uint8_t *der, size_t len)
{
    if (key == NULL) {
        return ccrsa_import_pub(NULL, len, der) == 0 ? 0 : -1;
    }
    ccrsa_ctx_n(rsa_public_key(key)) = ccn_nof(CCRSA_MAX_MODULUS_BITS);
    return rsa_public_made(key, ccrsa_import_pub(rsa_public_key(key), len, der));
}

/* Gives the bytes it holds over and over. */
struct rsa_salt {
    struct ccrng_state state;
    const uint8_t *bytes;
    size_t len;
};

static inline int rsa_salt_generate(struct ccrng_state *state, size_t len, void *out)
{
    const struct rsa_salt *salt = (const struct rsa_salt *)state;

    if (salt->bytes == NULL || salt->len == 0) {
        return -1;
    }
    for (size_t i = 0; i < len; i++) {
        ((uint8_t *)out)[i] = salt->bytes[i % salt->len];
    }
    return 0;
}

static inline struct rsa_salt rsa_fixed_salt(const uint8_t *bytes, size_t len)
{
    const struct rsa_salt salt = {{.generate = rsa_salt_generate}, bytes, len};

    return salt;
}

static inline int rsa_private_init(struct rsa_private *key, const struct rsa_numbers *from)
{
    static const uint8_t choices[] = "any numbers do where a base is wanted";
    struct rsa_salt bases = rsa_fixed_salt(choices, sizeof(choices));
    const ccrsa_full_ctx_t fk = rsa_private_key(key);
    int status;

    ccrsa_ctx_n(fk) = ccn_nof(CCRSA_MAX_MODULUS_BITS);
    if (from->p != NULL) {
        status = ccrsa_make_priv(fk, from->exponent_len, from->exponent, from->p_len, from->p,
                                 from->q_len, from->q);
    }
    else {
        status = ccrsa_recover_priv(fk, from->modulus_len, from->modulus, from->exponent_len,
                                    from->exponent, from->d_len, from->d, &bases.state);
    }
    if (status != 0) {
        return -1;
    }
    key->modulus_len = ccrsa_block_size(ccrsa_ctx_public(fk));
    return 0;
}

static inline const uint8_t *rsa_oid(const struct ccdigest_info *di)
{
    return di == ccsha1_di()     ? CC_DIGEST_OID_SHA1
           : di == ccsha224_di() ? CC_DIGEST_OID_SHA224
           : di == ccsha256_di() ? CC_DIGEST_OID_SHA256
           : di == ccsha384_di() ? CC_DIGEST_OID_SHA384
           : di == ccsha512_di() ? CC_DIGEST_OID_SHA512
                                 : NULL;
}

static inline int rsa_verify_pkcs1(struct rsa_public *key, const struct ccdigest_info *di,
                                   const uint8_t *digest, size_t sig_len, const uint8_t *sig)
{
    bool valid = true;
    int status;

    if (rsa_oid(di) == NULL) {
        return -1;
    }
    status = ccrsa_verify_pkcs1v15(rsa_public_key(key), rsa_oid(di), di->output_size, digest,
                                   sig_len, sig, &valid);
    return status == 0 && valid ? 0 : -1;
}

static inline int rsa_verify_pss(struct rsa_public *key, const struct ccdigest_info *di,
                                 const uint8_t *digest, size_t salt_len, size_t sig_len,
                                 const uint8_t *sig)
{
    uint8_t canary[sizeof(CCRSA_PSS_FAULT_CANARY)];
    int status = ccrsa_verify_pss_digest(rsa_public_key(key), di, di, di->output_size, digest,
                                         sig_len, sig, salt_len, canary);

    if ((status == 0) != (memcmp(canary, CCRSA_PSS_FAULT_CANARY, sizeof(canary)) == 0)) {
        return -2; /* no answer at all: neither valid nor refused */
    }
    return status == 0 ? 0 : -1;
}

static inline int rsa_sign_pkcs1(struct rsa_private *key, const struct ccdigest_info *di,
                                 const uint8_t *digest, size_t sig_len, uint8_t *sig)
{
    if (rsa_oid(di) == NULL) {
        return -1;
    }
    return ccrsa_sign_pkcs1v15(rsa_private_key(key), rsa_oid(di), di->output_size, digest, &sig_len,
                               sig) == 0
               ? 0
               : -1;
}

static inline int rsa_sign_pss(struct rsa_private *key, const struct ccdigest_info *di,
                               const uint8_t *digest, const uint8_t *salt, size_t salt_len,
                               size_t sig_len, uint8_t *sig)
{
    struct rsa_salt rng = rsa_fixed_salt(salt, salt_len);

    return ccrsa_sign_pss(rsa_private_key(key), di, di, salt_len, &rng.state, di->output_size,
                          digest, &sig_len, sig) == 0
               ? 0
               : -1;
}

#endif /* LIBCC_KEXT_RSA_KEYS_H */
