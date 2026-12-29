/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The P-256 ECIES. The KEM is our flat ccp256 API, the KDF is HKDF-SHA256
 * over Z (the 32-byte ECDH output) concatenated with the ephemeral public
 * key (so the key never depends on a replayable Z alone), and the DEM is
 * AES-128-GCM with a zero nonce and the MAC key fed as associated data —
 * ccgcm_finalize writes the tag into the composite, and the decryption mode's
 * compares it in constant time.
 */

#include <corecrypto/ccaes.h>
#include <corecrypto/ccecies.h>
#include <corecrypto/ccgcm.h>
#include <corecrypto/cchkdf.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha2.h>
#include <stddef.h>

size_t ccecies_ciphertext_size(size_t plaintext_nbytes)
{
    return CCECIES_COMPOSITE_NBYTES(plaintext_nbytes);
}

size_t ccecies_plaintext_size(size_t ciphertext_nbytes)
{
    if (ciphertext_nbytes < CCECIES_TAG_NBYTES + CCECIES_EPHEM_NBYTES) {
        return 0;
    }

    return ciphertext_nbytes - CCECIES_TAG_NBYTES - CCECIES_EPHEM_NBYTES;
}

/* (kE, kM) from Z and the ephemeral public key. */
static int derive_keys(const unsigned char z[32], const unsigned char ephem[64],
                       const unsigned char *salt, size_t salt_nbytes, unsigned char kE[16],
                       unsigned char kM[16])
{
    unsigned char okm[32];

    {
        unsigned char ikm[32 + 64];

        memcpy(ikm, z, 32);
        memcpy(ikm + 32, ephem, 64);
        if (cchkdf(ccsha256_di(), sizeof ikm, ikm, salt_nbytes, salt, 0, NULL, sizeof okm, okm) !=
            0) {
            cc_clear(sizeof ikm, ikm);

            return -1;
        }
        cc_clear(sizeof ikm, ikm);
    }
    memcpy(kE, okm, 16);
    memcpy(kM, okm + 16, 16);
    cc_clear(sizeof okm, okm);

    return 0;
}

static const unsigned char zero_nonce[12];

int ccecies_encrypt_gcm(const unsigned char pub[CCEC_P256_PUBKEY_NBYTES], struct ccrng_state *rng,
                        const unsigned char *salt, size_t salt_nbytes, size_t plaintext_nbytes,
                        const void *plaintext, size_t ciphertext_nbytes, void *ciphertext,
                        unsigned char *ephemeral32)
{
    unsigned char eph_priv[32];
    unsigned char eph_pub[64];
    unsigned char z[32];
    unsigned char kE[16];
    unsigned char kM[16];
    unsigned char own32[32];
    unsigned char *out = ciphertext;
    int rc = -1;

    if (pub == NULL || rng == NULL || plaintext == NULL || out == NULL ||
        ciphertext_nbytes != ccecies_ciphertext_size(plaintext_nbytes)) {
        return -1;
    }

    if (ephemeral32 == NULL) {
        if (ccrng_generate(rng, sizeof own32, own32) != 0) {
            return -1;
        }
        ephemeral32 = own32;
    }
    if (ccp256_keygen(eph_pub, eph_priv, ephemeral32) != 0 || ccp256_ecdh(z, pub, eph_priv) != 0 ||
        derive_keys(z, eph_pub, salt, salt_nbytes, kE, kM) != 0) {
        goto out;
    }

    memcpy(out + plaintext_nbytes + CCECIES_TAG_NBYTES, eph_pub, CCECIES_EPHEM_NBYTES);
    {
        const struct ccmode_gcm *m = ccaes_gcm_encrypt_mode();
        ccgcm_ctx_decl(m, ctx);

        if (ccgcm_init(m, ctx, 16, kE) != 0 ||
            ccgcm_set_iv(m, ctx, sizeof zero_nonce, zero_nonce) != 0 ||
            ccgcm_aad(m, ctx, 16, kM) != 0 ||
            ccgcm_update(m, ctx, plaintext_nbytes, plaintext, out) != 0 ||
            ccgcm_finalize(m, ctx, CCECIES_TAG_NBYTES, out + plaintext_nbytes) != 0) {
            goto out;
        }
    }
    rc = 0;

out:
    cc_clear(sizeof eph_priv, eph_priv);
    cc_clear(sizeof z, z);
    cc_clear(sizeof kE, kE);
    cc_clear(sizeof kM, kM);
    cc_clear(sizeof own32, own32);

    return rc;
}

int ccecies_decrypt_gcm(const unsigned char priv[CCEC_P256_PRIVKEY_NBYTES],
                        const unsigned char *salt, size_t salt_nbytes, size_t ciphertext_nbytes,
                        const void *ciphertext, size_t plaintext_nbytes, void *plaintext)
{
    const unsigned char *in = ciphertext;
    const unsigned char *tag = in + plaintext_nbytes;
    const unsigned char *ephem = in + plaintext_nbytes + CCECIES_TAG_NBYTES;
    unsigned char z[32];
    unsigned char kE[16];
    unsigned char kM[16];
    unsigned char check[CCECIES_TAG_NBYTES];
    int rc = -1;

    if (priv == NULL || ciphertext == NULL || plaintext == NULL ||
        ciphertext_nbytes != ccecies_ciphertext_size(plaintext_nbytes)) {
        return -1;
    }
    if (ccp256_ecdh(z, ephem, priv) != 0 || derive_keys(z, ephem, salt, salt_nbytes, kE, kM) != 0) {
        goto out;
    }
    /* finalize writes to the tag, and the ciphertext is not ours to change. */
    memcpy(check, tag, sizeof check);
    {
        const struct ccmode_gcm *m = ccaes_gcm_decrypt_mode();
        ccgcm_ctx_decl(m, ctx);

        if (ccgcm_init(m, ctx, 16, kE) != 0 ||
            ccgcm_set_iv(m, ctx, sizeof zero_nonce, zero_nonce) != 0 ||
            ccgcm_aad(m, ctx, 16, kM) != 0 ||
            ccgcm_update(m, ctx, plaintext_nbytes, in, plaintext) != 0 ||
            ccgcm_finalize(m, ctx, sizeof check, check) != 0) {
            goto out;
        }
    }
    rc = 0;

out:
    cc_clear(sizeof z, z);
    cc_clear(sizeof kE, kE);
    cc_clear(sizeof kM, kM);
    cc_clear(sizeof check, check);

    return rc;
}
