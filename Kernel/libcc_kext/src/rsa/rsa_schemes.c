/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The schemes of RFC 8017 in one call each: an encoding of rsa_pad.c before or
 * after a raw operation of rsa.c.
 */

#include "rsa_priv.h"

#include <corecrypto/ccasn1.h>
#include <corecrypto/ccmem.h>

const uint8_t CCRSA_PKCS1_FAULT_CANARY[16] = {
    0x9d, 0x2c, 0x5f, 0xe1, 0x47, 0xb8, 0x03, 0x7a, 0xc6, 0x91, 0x5e, 0x34, 0xeb, 0x70, 0xa9, 0x1d,
};
const uint8_t CCRSA_PSS_FAULT_CANARY[16] = {
    0x36, 0xe8, 0x81, 0x4b, 0xd7, 0x1f, 0xa2, 0x65, 0x5c, 0x0b, 0xf4, 0x9e, 0x23, 0xca, 0x78, 0xb1,
};

/* ---- blocks through the raw operations ---------------------------------- */

static size_t block_bytes(ccrsa_pub_ctx_t pubk)
{
    const cc_size n = ccrsa_ctx_n(pubk);

    return n == 0 || n > CCZP_MAX_N ? 0 : ccrsa_block_size(pubk);
}

static int public_block(ccrsa_pub_ctx_t pubk, size_t k, uint8_t *out, const uint8_t *in)
{
    const cc_size n = ccrsa_ctx_n(pubk);
    ccn_ws_decl(n, x);
    int status;

    (void)ccn_read_uint(n, x, k, in);
    status = ccrsa_pub_crypt(pubk, x, x);
    if (status == CCERR_OK) {
        ccn_write_uint(n, x, k, out);
    }
    ccn_clear(n, x);
    return status;
}

static int private_block(ccrsa_full_ctx_t fk, size_t k, uint8_t *out, const uint8_t *in)
{
    const cc_size n = ccrsa_ctx_n(fk);
    ccn_ws_decl(n, x);
    int status;

    (void)ccn_read_uint(n, x, k, in);
    status = ccrsa_priv_crypt(fk, x, x);
    if (status != CCERR_OK) {
        ccn_clear(n, x);
    }
    ccn_write_uint(n, x, k, out);
    ccn_clear(n, x);
    return status;
}

/* ---- signatures --------------------------------------------------------- */

/* Here a digest has to be as long as its hash says, or have some length when no
   hash is named. */
static int digest_fits(const uint8_t *oid, size_t digest_len, const uint8_t *digest)
{
    const struct ccdigest_info *di;

    if (digest == NULL || digest_len == 0 || digest_len > 64) {
        return 0;
    }
    if (oid == NULL) {
        return 1;
    }
    di = oid[1] > 32 ? NULL : ccdigest_oid_lookup(oid, (size_t)oid[1] + 2);
    return di == NULL || di->output_size == digest_len;
}

int ccrsa_sign_pkcs1v15(ccrsa_full_ctx_t fk, const uint8_t *oid, size_t digest_len,
                        const uint8_t *digest, size_t *sig_len, uint8_t *sig)
{
    size_t k;

    if (fk == NULL || sig_len == NULL || sig == NULL) {
        return CCERR_PARAMETER;
    }
    k = block_bytes(ccrsa_ctx_public(fk));
    if (k == 0 || *sig_len < k || !digest_fits(oid, digest_len, digest)) {
        return CCERR_PARAMETER;
    }
    {
        rsa_block_decl(k, em);
        int status = ccrsa_emsa_pkcs1v15_encode(k, em, digest_len, digest, oid);

        if (status == CCERR_OK) {
            status = private_block(fk, k, sig, em);
        }
        if (status == CCERR_OK) {
            *sig_len = k;
        }
        return status;
    }
}

/* The canary again, unless one of the bytes differs. */
static void leave_canary(uint8_t *out, const uint8_t canary[16], size_t len, const uint8_t *a,
                         const uint8_t *b)
{
    volatile uint8_t differs = 0;

    if (out == NULL) {
        return;
    }
    for (size_t i = 0; i < len; i++) {
        differs |= a[i] ^ b[i];
    }
    for (size_t i = 0; i < 16; i++) {
        out[i] = canary[i] ^ (uint8_t)ccn_mask_nonzero(differs);
    }
}

int ccrsa_verify_pkcs1v15_digest(ccrsa_pub_ctx_t pubk, const uint8_t *oid, size_t digest_len,
                                 const uint8_t *digest, size_t sig_len, const uint8_t *sig,
                                 uint8_t *fault_canary)
{
    size_t k;

    if (fault_canary != NULL) {
        memset(fault_canary, 0, sizeof(CCRSA_PKCS1_FAULT_CANARY));
    }
    if (pubk == NULL || sig == NULL) {
        return CCERR_PARAMETER;
    }
    k = block_bytes(pubk);
    if (k == 0 || sig_len != k || !digest_fits(oid, digest_len, digest)) {
        return CCERR_PARAMETER;
    }
    {
        rsa_block_decl(k, em);
        rsa_block_decl(k, want);

        if (ccrsa_emsa_pkcs1v15_encode(k, want, digest_len, digest, oid) != CCERR_OK) {
            return CCERR_PARAMETER;
        }
        if (public_block(pubk, k, em, sig) != CCERR_OK) {
            return CCERR_INVALID_SIGNATURE;
        }
        leave_canary(fault_canary, CCRSA_PKCS1_FAULT_CANARY, k, em, want);
        return cc_cmp_safe(k, em, want) == 0 ? CCERR_VALID_SIGNATURE : CCERR_INVALID_SIGNATURE;
    }
}

int ccrsa_verify_pkcs1v15(ccrsa_pub_ctx_t pubk, const uint8_t *oid, size_t digest_len,
                          const uint8_t *digest, size_t sig_len, const uint8_t *sig, bool *valid)
{
    uint8_t canary[sizeof(CCRSA_PKCS1_FAULT_CANARY)];
    int status;

    if (valid == NULL) {
        return CCERR_PARAMETER;
    }
    *valid = false;
    status = ccrsa_verify_pkcs1v15_digest(pubk, oid, digest_len, digest, sig_len, sig, canary);
    if (status == CCERR_VALID_SIGNATURE &&
        cc_cmp_safe(sizeof(canary), canary, CCRSA_PKCS1_FAULT_CANARY) != 0) {
        status = CCERR_INVALID_SIGNATURE;
    }
    *valid = status == CCERR_VALID_SIGNATURE;
    return status;
}

/* The bytes that digest and salt go into, which are one short of the modulus
   when that has 8 k + 1 bits, or 0 when they do not fit. */
static size_t pss_bytes(ccrsa_pub_ctx_t pubk, const struct ccdigest_info *di,
                        const struct ccdigest_info *mgfdi, size_t digest_len, size_t salt_len)
{
    if (block_bytes(pubk) == 0 || di == NULL || digest_len != di->output_size) {
        return 0;
    }
    return rsa_pss_size(di, mgfdi, salt_len, ccrsa_pubkeylength(pubk) - 1);
}

int ccrsa_sign_pss(ccrsa_full_ctx_t fk, const struct ccdigest_info *hashdi,
                   const struct ccdigest_info *mgfdi, size_t salt_len, struct ccrng_state *rng,
                   size_t digest_len, const uint8_t *digest, size_t *sig_len, uint8_t *sig)
{
    size_t k;

    if (fk == NULL || digest == NULL || sig_len == NULL || sig == NULL) {
        return CCERR_PARAMETER;
    }
    k = block_bytes(ccrsa_ctx_public(fk));
    if (pss_bytes(ccrsa_ctx_public(fk), hashdi, mgfdi, digest_len, salt_len) == 0 || *sig_len < k) {
        return CCERR_PARAMETER;
    }
    {
        rsa_block_decl(k, em);
        rsa_block_decl(salt_len + 1, salt); /* one more, for an empty salt */
        int status = CCERR_OK;

        if (salt_len != 0 && ccrng_generate(rng, salt_len, salt) != 0) {
            status = CCERR_INTERNAL;
        }
        if (status == CCERR_OK) {
            status = ccrsa_emsa_pss_encode(hashdi, mgfdi, salt_len, salt, digest_len, digest,
                                           ccrsa_pubkeylength(ccrsa_ctx_public(fk)) - 1, em);
        }
        if (status == CCERR_OK) {
            status = private_block(fk, k, sig, em);
        }
        if (status == CCERR_OK) {
            *sig_len = k;
        }
        cc_clear(k, em);
        cc_clear(salt_len, salt);
        return status;
    }
}

int ccrsa_verify_pss_digest(ccrsa_pub_ctx_t pubk, const struct ccdigest_info *di,
                            const struct ccdigest_info *mgfdi, size_t digest_len,
                            const uint8_t *digest, size_t sig_len, const uint8_t *sig,
                            size_t salt_len, uint8_t *fault_canary)
{
    size_t k;
    size_t em_len;

    if (fault_canary != NULL) {
        memset(fault_canary, 0, sizeof(CCRSA_PSS_FAULT_CANARY));
    }
    if (pubk == NULL || digest == NULL || sig == NULL) {
        return CCERR_PARAMETER;
    }
    k = block_bytes(pubk);
    em_len = pss_bytes(pubk, di, mgfdi, digest_len, salt_len);
    if (em_len == 0 || sig_len != k) {
        return CCERR_PARAMETER;
    }
    {
        rsa_block_decl(k, block);
        rsa_block_decl(k, want);
        uint8_t *em = block;

        if (public_block(pubk, k, block, sig) != CCERR_OK || (em_len < k && *em++ != 0) ||
            rsa_pss_expect(di, mgfdi, salt_len, digest_len, digest, ccrsa_pubkeylength(pubk) - 1,
                           em, want) != 0) {
            return CCERR_INVALID_SIGNATURE;
        }
        leave_canary(fault_canary, CCRSA_PSS_FAULT_CANARY, em_len, em, want);
        return cc_cmp_safe(em_len, em, want) == 0 ? CCERR_VALID_SIGNATURE : CCERR_INVALID_SIGNATURE;
    }
}

/* ---- encryption --------------------------------------------------------- */

int ccrsa_encrypt_eme_pkcs1v15(ccrsa_pub_ctx_t pubk, struct ccrng_state *rng, size_t *out_len,
                               uint8_t *out, size_t in_len, const uint8_t *in)
{
    size_t k;

    if (pubk == NULL || out_len == NULL || out == NULL) {
        return CCERR_PARAMETER;
    }
    k = block_bytes(pubk);
    if (k == 0 || *out_len < k) {
        return CCERR_PARAMETER;
    }
    {
        rsa_block_decl(k, em);
        int status = rsa_encode_eme_pkcs1v15(rng, k, em, in_len, in);

        if (status == CCERR_OK) {
            status = public_block(pubk, k, out, em);
        }
        if (status == CCERR_OK) {
            *out_len = k;
        }
        cc_clear(k, em);
        return status;
    }
}

int ccrsa_encrypt_oaep(ccrsa_pub_ctx_t pubk, const struct ccdigest_info *di,
                       struct ccrng_state *rng, size_t *out_len, uint8_t *out, size_t in_len,
                       const uint8_t *in, size_t label_len, const uint8_t *label)
{
    size_t k;

    if (pubk == NULL || di == NULL || out_len == NULL || out == NULL) {
        return CCERR_PARAMETER;
    }
    k = block_bytes(pubk);
    if (k == 0 || *out_len < k) {
        return CCERR_PARAMETER;
    }
    {
        rsa_block_decl(k, em);
        int status = rsa_encode_oaep(di, rng, k, em, in_len, in, label_len, label);

        if (status == CCERR_OK) {
            status = public_block(pubk, k, out, em);
        }
        if (status == CCERR_OK) {
            *out_len = k;
        }
        cc_clear(k, em);
        return status;
    }
}

int ccrsa_decrypt_eme_pkcs1v15(ccrsa_full_ctx_t fk, size_t *out_len, uint8_t *out, size_t in_len,
                               const uint8_t *in)
{
    size_t k;

    if (fk == NULL || out_len == NULL || out == NULL || in == NULL) {
        return CCERR_PARAMETER;
    }
    k = block_bytes(ccrsa_ctx_public(fk));
    if (k < 11 || in_len != k) {
        return CCERR_PARAMETER;
    }
    {
        rsa_block_decl(k, em);
        int status = CCERR_RSA_PADDING;

        if (private_block(fk, k, em, in) == CCERR_OK) {
            status = rsa_decode_eme_pkcs1v15(k, em, out_len, out);
        }
        cc_clear(k, em);
        return status;
    }
}

int ccrsa_decrypt_oaep(ccrsa_full_ctx_t fk, const struct ccdigest_info *di, size_t *out_len,
                       uint8_t *out, size_t in_len, const uint8_t *in, size_t label_len,
                       const uint8_t *label)
{
    size_t k;

    if (fk == NULL || di == NULL || out_len == NULL || out == NULL || in == NULL ||
        (label == NULL && label_len != 0)) {
        return CCERR_PARAMETER;
    }
    k = block_bytes(ccrsa_ctx_public(fk));
    if (k < 2 * di->output_size + 2 || in_len != k) {
        return CCERR_PARAMETER;
    }
    {
        rsa_block_decl(k, em);
        int status = CCERR_RSA_PADDING;

        if (private_block(fk, k, em, in) == CCERR_OK) {
            status = rsa_decode_oaep(di, k, em, out_len, out, label_len, label);
        }
        cc_clear(k, em);
        return status;
    }
}
