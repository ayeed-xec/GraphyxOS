/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * HPKE (RFC 9180) for one ciphersuite: DHKEM(X25519, HKDF-SHA256), HKDF-SHA256
 * and AES-128-GCM, in base and PSK mode. The labels, suite identifiers and
 * key schedule are section 5.1's, the KEM is section 4.1's, and the AEAD is
 * section 6.1's, with the sequence number fixed at zero so the nonce is the
 * key schedule's base_nonce.
 *
 * There is no composed buffer anywhere: the labelled HKDF functions feed
 * "HPKE-v1", the suite identifier, the label and the input to HMAC in
 * sequence, so a pre-shared key or info string of any length is accepted.
 * Only outputs of one hash block or less are asked for (key, nonce, secret),
 * which is why Expand is a single HMAC here; a longer request is refused by
 * the argument check rather than answered with a truncated value.
 */

#include <corecrypto/cc.h>
#include <corecrypto/cccurve25519.h>
#include <corecrypto/ccgcm.h>
#include <corecrypto/cchkdf.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/cchpke.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha2.h>

#define HPKE_VERSION_LEN 7 /* "HPKE-v1" */
#define HPKE_SUITE_KEM_LEN 5
#define HPKE_SUITE_HPKE_LEN 10

/* "KEM" || I2OSP(kem_id, 2) */
static const uint8_t suite_id_kem[HPKE_SUITE_KEM_LEN] = {'K', 'E', 'M', 0x00, CCHPKE_KEM_ID};

/* "HPKE" || I2OSP(kem_id, 2) || I2OSP(kdf_id, 2) || I2OSP(aead_id, 2) */
static const uint8_t suite_id_hpke[HPKE_SUITE_HPKE_LEN] = {
    'H', 'P', 'K', 'E', 0x00, CCHPKE_KEM_ID, 0x00, CCHPKE_KDF_ID, 0x00, CCHPKE_AEAD_ID,
};

static const uint8_t hpke_version[HPKE_VERSION_LEN] = {'H', 'P', 'K', 'E', '-', 'v', '1'};

static size_t label_len(const char *label)
{
    size_t n = strlen(label);

    return n;
}

/*
 * Extract() over salt and the four pieces this file has to hash together:
 * the version string, the suite identifier, the label and the input keying
 * material. A zero-length salt is HashLen zero bytes (RFC 5869 section 2.2),
 * which is what an absent psk_id and an absent info ask for.
 */
static void labelled_extract(uint8_t *prk, const uint8_t *salt, size_t salt_len,
                             const uint8_t *suite_id, size_t suite_id_len, const char *label,
                             const void *ikm, size_t ikm_len)
{
    static const uint8_t zero_salt[CCHPKE_NH];
    cchmac_di_decl(&ccsha256_ltc_di, ctx);

    if (salt_len == 0) {
        salt = zero_salt;
        salt_len = sizeof(zero_salt);
    }
    cchmac_init(&ccsha256_ltc_di, ctx, salt_len, salt);
    cchmac_update(&ccsha256_ltc_di, ctx, HPKE_VERSION_LEN, hpke_version);
    cchmac_update(&ccsha256_ltc_di, ctx, suite_id_len, suite_id);
    cchmac_update(&ccsha256_ltc_di, ctx, label_len(label), label);
    if (ikm_len != 0) {
        cchmac_update(&ccsha256_ltc_di, ctx, ikm_len, ikm);
    }
    cchmac_final(&ccsha256_ltc_di, ctx, prk);
    cchmac_di_clear(&ccsha256_ltc_di, ctx);
}

/*
 * Expand() over the same four pieces, with I2OSP(L, 2) in front of them. The
 * two callers ask for 16 and 12 bytes, inside one hash block, so this is the
 * first and only T(1) = HMAC(prk, info || 0x01).
 */
static int labelled_expand(uint8_t *out, size_t len, const uint8_t *prk, const uint8_t *suite_id,
                           size_t suite_id_len, const char *label, const void *info,
                           size_t info_len)
{
    uint8_t length[2] = {(uint8_t)(len >> 8), (uint8_t)(len & 0xff)};
    uint8_t counter = 1;
    uint8_t block[CCHPKE_NH];
    cchmac_di_decl(&ccsha256_ltc_di, ctx);

    if (len == 0 || len > CCHPKE_NH) {
        return -1;
    }
    cchmac_init(&ccsha256_ltc_di, ctx, CCHPKE_NH, prk);
    cchmac_update(&ccsha256_ltc_di, ctx, sizeof(length), length);
    cchmac_update(&ccsha256_ltc_di, ctx, HPKE_VERSION_LEN, hpke_version);
    cchmac_update(&ccsha256_ltc_di, ctx, suite_id_len, suite_id);
    cchmac_update(&ccsha256_ltc_di, ctx, label_len(label), label);
    if (info_len != 0) {
        cchmac_update(&ccsha256_ltc_di, ctx, info_len, info);
    }
    cchmac_update(&ccsha256_ltc_di, ctx, 1, &counter);
    cchmac_final(&ccsha256_ltc_di, ctx, block);
    cchmac_di_clear(&ccsha256_ltc_di, ctx);

    /* The MAC is HashLen bytes; the caller keeps the first `len`. */
    memcpy(out, block, len);
    cc_clear(sizeof(block), block);
    return 0;
}

/*
 * ExtractAndExpand(dh, kem_context) of section 4.1: eae_prk is a labelled
 * extract of the DH result, and the shared secret a labelled expand of that
 * with the kem_context as info. The labels are the KEM suite's.
 */
static void extract_and_expand(uint8_t *out, size_t len, const uint8_t *dh,
                               const uint8_t *kem_context, size_t kem_context_len)
{
    uint8_t eae_prk[CCHPKE_NH];

    labelled_extract(eae_prk, NULL, 0, suite_id_kem, sizeof(suite_id_kem), "eae_prk", dh,
                     CCHPKE_NENC);
    (void)labelled_expand(out, len, eae_prk, suite_id_kem, sizeof(suite_id_kem), "shared_secret",
                          kem_context, kem_context_len);
    cc_clear(sizeof(eae_prk), eae_prk);
}

int cchpke_dhkem_encap(uint8_t *enc, uint8_t *shared_secret, const uint8_t *pkR, const uint8_t *skE)
{
    uint8_t dh[CCHPKE_NENC];
    uint8_t kem_context[2 * CCHPKE_NENC];

    if (enc == NULL || shared_secret == NULL || pkR == NULL || skE == NULL) {
        return -1;
    }
    if (ccx25519_base(enc, skE) != 0) {
        return -1;
    }
    if (ccx25519(dh, skE, pkR) != 0) {
        return -1;
    }
    /* Section 7.1.4: a low-order public key gives an all-zero DH, which the
     * KEM must reject rather than combine. */
    if (ccx25519_verify_zero(dh) != 0) {
        cc_clear(sizeof(dh), dh);
        return -1;
    }
    memcpy(kem_context, enc, CCHPKE_NENC);
    memcpy(kem_context + CCHPKE_NENC, pkR, CCHPKE_NPK);
    extract_and_expand(shared_secret, CCHPKE_NSECRET, dh, kem_context, sizeof(kem_context));
    cc_clear(sizeof(dh), dh);
    return 0;
}

int cchpke_dhkem_decap(uint8_t *shared_secret, const uint8_t *enc, const uint8_t *skR)
{
    uint8_t dh[CCHPKE_NENC];
    uint8_t pkR[CCHPKE_NPK];
    uint8_t kem_context[2 * CCHPKE_NENC];

    if (shared_secret == NULL || enc == NULL || skR == NULL) {
        return -1;
    }
    if (ccx25519_base(pkR, skR) != 0) {
        return -1;
    }
    if (ccx25519(dh, skR, enc) != 0) {
        return -1;
    }
    if (ccx25519_verify_zero(dh) != 0) {
        cc_clear(sizeof(dh), dh);
        return -1;
    }
    memcpy(kem_context, enc, CCHPKE_NENC);
    memcpy(kem_context + CCHPKE_NENC, pkR, CCHPKE_NPK);
    extract_and_expand(shared_secret, CCHPKE_NSECRET, dh, kem_context, sizeof(kem_context));
    cc_clear(sizeof(dh), dh);
    cc_clear(sizeof(pkR), pkR);
    return 0;
}

/*
 * Base mode carries neither a pre-shared key nor its identifier, and PSK mode
 * carries both (section 5.1: psk and psk_id are empty or both non-empty).
 */
static int mode_psk_ok(uint8_t mode, const void *psk, size_t psk_len, const void *psk_id,
                       size_t psk_id_len)
{
    switch (mode) {
    case CCHPKE_MODE_BASE:
        return psk_len == 0 && psk_id_len == 0;
    case CCHPKE_MODE_PSK:
        return psk_len != 0 && psk_id_len != 0 && psk != NULL && psk_id != NULL;
    default:
        return 0;
    }
}

int cchpke_key_schedule_context(uint8_t mode, const void *psk_id, size_t psk_id_len,
                                const void *info, size_t info_len, uint8_t *context)
{
    uint8_t psk_id_hash[CCHPKE_NH];
    uint8_t info_hash[CCHPKE_NH];

    if (context == NULL) {
        return -1;
    }
    if (psk_id_len != 0 && psk_id == NULL) {
        return -1;
    }
    if (info_len != 0 && info == NULL) {
        return -1;
    }
    if ((mode == CCHPKE_MODE_BASE && psk_id_len != 0) ||
        (mode == CCHPKE_MODE_PSK && psk_id_len == 0) ||
        (mode != CCHPKE_MODE_BASE && mode != CCHPKE_MODE_PSK)) {
        return -1;
    }
    labelled_extract(psk_id_hash, NULL, 0, suite_id_hpke, sizeof(suite_id_hpke), "psk_id_hash",
                     psk_id, psk_id_len);
    labelled_extract(info_hash, NULL, 0, suite_id_hpke, sizeof(suite_id_hpke), "info_hash", info,
                     info_len);
    context[0] = mode;
    memcpy(context + 1, psk_id_hash, sizeof(psk_id_hash));
    memcpy(context + 1 + sizeof(psk_id_hash), info_hash, sizeof(info_hash));
    cc_clear(sizeof(psk_id_hash), psk_id_hash);
    cc_clear(sizeof(info_hash), info_hash);
    return 0;
}

int cchpke_key_schedule(uint8_t mode, const uint8_t *shared_secret, const void *info,
                        size_t info_len, const void *psk, size_t psk_len, const void *psk_id,
                        size_t psk_id_len, uint8_t *secret, uint8_t *key, uint8_t *base_nonce)
{
    uint8_t context[CCHPKE_KEY_SCHEDULE_CONTEXT_SIZE];
    int rc = -1;

    if (shared_secret == NULL || secret == NULL || key == NULL || base_nonce == NULL) {
        return -1;
    }
    if (!mode_psk_ok(mode, psk, psk_len, psk_id, psk_id_len)) {
        return -1;
    }
    if (cchpke_key_schedule_context(mode, psk_id, psk_id_len, info, info_len, context) != 0) {
        return -1;
    }
    labelled_extract(secret, shared_secret, CCHPKE_NSECRET, suite_id_hpke, sizeof(suite_id_hpke),
                     "secret", psk, psk_len);
    if (labelled_expand(key, CCHPKE_NK, secret, suite_id_hpke, sizeof(suite_id_hpke), "key",
                        context, sizeof(context)) != 0) {
        goto out;
    }
    if (labelled_expand(base_nonce, CCHPKE_NN, secret, suite_id_hpke, sizeof(suite_id_hpke),
                        "base_nonce", context, sizeof(context)) != 0) {
        goto out;
    }
    rc = 0;
out:
    cc_clear(sizeof(context), context);
    if (rc != 0) {
        cc_clear(CCHPKE_NSECRET, secret);
    }
    return rc;
}

/* Seal() of section 6.1: the tag follows the ciphertext in `ct`. */
static int aead_seal(uint8_t *ct, size_t pt_len, const uint8_t *key, const uint8_t *nonce,
                     const void *aad, size_t aad_len, const void *pt)
{
    if (pt_len == 0) {
        pt = NULL;
    }
    return ccgcm_one_shot(ccaes_gcm_encrypt_mode(), key, CCHPKE_NK, nonce, CCHPKE_NN, aad, aad_len,
                          pt, pt_len, ct, ct + pt_len, CCHPKE_NT);
}

/* Open() of section 6.1, with a constant-time tag comparison. */
static int aead_open(uint8_t *pt, size_t pt_len, const uint8_t *key, const uint8_t *nonce,
                     const void *aad, size_t aad_len, const uint8_t *ct)
{
    uint8_t tag[CCHPKE_NT];
    int rc;

    if (pt_len == 0) {
        pt = NULL;
    }
    /* The call writes to the tag, and the ciphertext is not ours to change. */
    memcpy(tag, ct + pt_len, sizeof(tag));
    rc = ccgcm_one_shot(ccaes_gcm_decrypt_mode(), key, CCHPKE_NK, nonce, CCHPKE_NN, aad, aad_len,
                        ct, pt_len, pt, tag, sizeof(tag));
    if (rc != 0) {
        if (pt != NULL) {
            cc_clear(pt_len, pt);
        }
        return -1;
    }
    return 0;
}

/* Both seal functions: one KEM secret, one key schedule, one AEAD call. */
static int seal_common(uint8_t *enc, uint8_t *ct, size_t pt_len, const uint8_t *pkR,
                       const uint8_t *skE, const void *info, size_t info_len, const void *aad,
                       size_t aad_len, const void *pt, uint8_t mode, const void *psk,
                       size_t psk_len, const void *psk_id, size_t psk_id_len)
{
    uint8_t shared_secret[CCHPKE_NSECRET];
    uint8_t secret[CCHPKE_NSECRET];
    uint8_t key[CCHPKE_NK];
    uint8_t base_nonce[CCHPKE_NN];
    int rc = -1;

    if (enc == NULL || ct == NULL || pkR == NULL || skE == NULL) {
        return -1;
    }
    if ((pt_len != 0 && pt == NULL) || (info_len != 0 && info == NULL) ||
        (aad_len != 0 && aad == NULL)) {
        return -1;
    }
    if (!mode_psk_ok(mode, psk, psk_len, psk_id, psk_id_len)) {
        return -1;
    }
    if (cchpke_dhkem_encap(enc, shared_secret, pkR, skE) != 0) {
        goto out;
    }
    if (cchpke_key_schedule(mode, shared_secret, info, info_len, psk, psk_len, psk_id, psk_id_len,
                            secret, key, base_nonce) != 0) {
        goto out;
    }
    rc = aead_seal(ct, pt_len, key, base_nonce, aad, aad_len, pt);
out:
    cc_clear(sizeof(shared_secret), shared_secret);
    cc_clear(sizeof(secret), secret);
    cc_clear(sizeof(key), key);
    cc_clear(sizeof(base_nonce), base_nonce);
    return rc;
}

static int open_common(uint8_t *pt, size_t pt_len, const uint8_t *enc, const uint8_t *skR,
                       const void *info, size_t info_len, const void *aad, size_t aad_len,
                       const uint8_t *ct, uint8_t mode, const void *psk, size_t psk_len,
                       const void *psk_id, size_t psk_id_len)
{
    uint8_t shared_secret[CCHPKE_NSECRET];
    uint8_t secret[CCHPKE_NSECRET];
    uint8_t key[CCHPKE_NK];
    uint8_t base_nonce[CCHPKE_NN];
    int rc = -1;

    if (enc == NULL || skR == NULL || ct == NULL) {
        return -1;
    }
    if ((pt_len != 0 && pt == NULL) || (info_len != 0 && info == NULL) ||
        (aad_len != 0 && aad == NULL)) {
        return -1;
    }
    if (!mode_psk_ok(mode, psk, psk_len, psk_id, psk_id_len)) {
        return -1;
    }
    if (cchpke_dhkem_decap(shared_secret, enc, skR) != 0) {
        goto out;
    }
    if (cchpke_key_schedule(mode, shared_secret, info, info_len, psk, psk_len, psk_id, psk_id_len,
                            secret, key, base_nonce) != 0) {
        goto out;
    }
    rc = aead_open(pt, pt_len, key, base_nonce, aad, aad_len, ct);
out:
    cc_clear(sizeof(shared_secret), shared_secret);
    cc_clear(sizeof(secret), secret);
    cc_clear(sizeof(key), key);
    cc_clear(sizeof(base_nonce), base_nonce);
    return rc;
}

int cchpke_seal(uint8_t *enc, uint8_t *ct, size_t pt_len, const uint8_t *pkR, const uint8_t *skE,
                const void *info, size_t info_len, const void *aad, size_t aad_len, const void *pt)
{
    return seal_common(enc, ct, pt_len, pkR, skE, info, info_len, aad, aad_len, pt,
                       CCHPKE_MODE_BASE, NULL, 0, NULL, 0);
}

int cchpke_open(uint8_t *pt, size_t pt_len, const uint8_t *enc, const uint8_t *skR,
                const void *info, size_t info_len, const void *aad, size_t aad_len,
                const uint8_t *ct)
{
    return open_common(pt, pt_len, enc, skR, info, info_len, aad, aad_len, ct, CCHPKE_MODE_BASE,
                       NULL, 0, NULL, 0);
}

int cchpke_seal_psk(uint8_t *enc, uint8_t *ct, size_t pt_len, const uint8_t *pkR,
                    const uint8_t *skE, const void *info, size_t info_len, const void *aad,
                    size_t aad_len, const void *pt, const void *psk, size_t psk_len,
                    const void *psk_id, size_t psk_id_len)
{
    return seal_common(enc, ct, pt_len, pkR, skE, info, info_len, aad, aad_len, pt, CCHPKE_MODE_PSK,
                       psk, psk_len, psk_id, psk_id_len);
}

int cchpke_open_psk(uint8_t *pt, size_t pt_len, const uint8_t *enc, const uint8_t *skR,
                    const void *info, size_t info_len, const void *aad, size_t aad_len,
                    const uint8_t *ct, const void *psk, size_t psk_len, const void *psk_id,
                    size_t psk_id_len)
{
    return open_common(pt, pt_len, enc, skR, info, info_len, aad, aad_len, ct, CCHPKE_MODE_PSK, psk,
                       psk_len, psk_id, psk_id_len);
}
