/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The registry: `cckeckext_crypto_functions()` compiled against XNU's own
 * register_crypto.h, every field checked non-NULL, and the entries exercised
 * through the table the way XNU calls them.
 *
 * This is the check that the mirror in cryptodispatch.h and the real header
 * describe the same table: the same source builds against both, and this build
 * is the one with the real header.
 */

#include <corecrypto/cckext.h>

#include <corecrypto/ccdigest.h>
#include <corecrypto/ccsha.h>

#include <stdio.h>
#include <string.h>

/* Defined in flip.c, which includes the headers in XNU's order. */
const struct ccmode_ecb *cckext_flip_ecb(void);

static int passed;
static int failed;

static void ok(int cond, const char *what)
{
    if (cond) {
        passed++;
    }
    else {
        failed++;
        printf("FAIL: %s\n", what);
    }
}

static void hex(const char *s, unsigned char *out, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++) {
        unsigned v;

        sscanf(s + 2 * i, "%2x", &v);
        out[i] = (unsigned char)v;
    }
}

int main(void)
{
    crypto_functions_t t = cckeckext_crypto_functions();
    unsigned char digest[32];
    unsigned char expected[32];
    unsigned char ctx_bytes[512];
    struct ccdigest_ctx *ctx = (struct ccdigest_ctx *)ctx_bytes;
    const struct ccdigest_info *di;
    unsigned char weak[8] = {0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01};

    ok(t != NULL, "registry: the table is returned");
    ok(cckext_flip_ecb() == t->ccaes_ecb_encrypt,
       "registry: the flipped headers describe one mode table");
    ok(sizeof(struct crypto_functions) == 56 * sizeof(void *),
       "registry: fifty-six pointer fields, no others");

    /* every field is real */
    ok(t->ccdigest_init_fn != NULL, "field: ccdigest_init_fn");
    ok(t->ccdigest_update_fn != NULL, "field: ccdigest_update_fn");
    ok(t->ccdigest_final_fn != NULL, "field: ccdigest_final_fn");
    ok(t->ccdigest_fn != NULL, "field: ccdigest_fn");
    ok(t->ccmd5_di != NULL, "field: ccmd5_di");
    ok(t->ccsha1_di != NULL, "field: ccsha1_di");
    ok(t->ccsha256_di != NULL, "field: ccsha256_di");
    ok(t->ccsha384_di != NULL, "field: ccsha384_di");
    ok(t->ccsha512_di != NULL, "field: ccsha512_di");
    ok(t->cchmac_init_fn != NULL, "field: cchmac_init_fn");
    ok(t->cchmac_update_fn != NULL, "field: cchmac_update_fn");
    ok(t->cchmac_final_fn != NULL, "field: cchmac_final_fn");
    ok(t->cchmac_fn != NULL, "field: cchmac_fn");
    ok(t->ccaes_ecb_encrypt != NULL, "field: ccaes_ecb_encrypt");
    ok(t->ccaes_ecb_decrypt != NULL, "field: ccaes_ecb_decrypt");
    ok(t->ccaes_cbc_encrypt != NULL, "field: ccaes_cbc_encrypt");
    ok(t->ccaes_cbc_decrypt != NULL, "field: ccaes_cbc_decrypt");
    ok(t->ccaes_ctr_crypt != NULL, "field: ccaes_ctr_crypt");
    ok(t->ccaes_xts_encrypt != NULL, "field: ccaes_xts_encrypt");
    ok(t->ccaes_xts_decrypt != NULL, "field: ccaes_xts_decrypt");
    ok(t->ccaes_gcm_encrypt != NULL, "field: ccaes_gcm_encrypt");
    ok(t->ccaes_gcm_decrypt != NULL, "field: ccaes_gcm_decrypt");
    ok(t->ccgcm_init_with_iv_fn != NULL, "field: ccgcm_init_with_iv_fn");
    ok(t->ccgcm_inc_iv_fn != NULL, "field: ccgcm_inc_iv_fn");
    ok(t->ccchacha20poly1305_fns != NULL, "field: ccchacha20poly1305_fns");
    ok(t->ccdes_ecb_encrypt != NULL, "field: ccdes_ecb_encrypt");
    ok(t->ccdes_ecb_decrypt != NULL, "field: ccdes_ecb_decrypt");
    ok(t->ccdes_cbc_encrypt != NULL, "field: ccdes_cbc_encrypt");
    ok(t->ccdes_cbc_decrypt != NULL, "field: ccdes_cbc_decrypt");
    ok(t->cctdes_ecb_encrypt != NULL, "field: cctdes_ecb_encrypt");
    ok(t->cctdes_ecb_decrypt != NULL, "field: cctdes_ecb_decrypt");
    ok(t->cctdes_cbc_encrypt != NULL, "field: cctdes_cbc_encrypt");
    ok(t->cctdes_cbc_decrypt != NULL, "field: cctdes_cbc_decrypt");
    ok(t->ccdes_key_is_weak_fn != NULL, "field: ccdes_key_is_weak_fn");
    ok(t->ccdes_key_set_odd_parity_fn != NULL, "field: ccdes_key_set_odd_parity_fn");
    ok(t->ccpad_cts3_encrypt_fn != NULL, "field: ccpad_cts3_encrypt_fn");
    ok(t->ccpad_cts3_decrypt_fn != NULL, "field: ccpad_cts3_decrypt_fn");
    ok(t->ccrng_fn != NULL, "field: ccrng_fn");
    ok(t->ccrsa_make_pub_fn != NULL, "field: ccrsa_make_pub_fn");
    ok(t->ccrsa_verify_pkcs1v15_fn != NULL, "field: ccrsa_verify_pkcs1v15_fn");
    ok(t->random_generate_fn != NULL, "field: random_generate_fn");
    ok(t->random_uniform_fn != NULL, "field: random_uniform_fn");
    ok(t->random_kmem_ctx_size_fn != NULL, "field: random_kmem_ctx_size_fn");
    ok(t->random_kmem_init_fn != NULL, "field: random_kmem_init_fn");
    ok(t->digest_ctx_size_fn != NULL, "field: digest_ctx_size_fn");
    ok(t->digest_init_fn != NULL, "field: digest_init_fn");
    ok(t->digest_update_fn != NULL, "field: digest_update_fn");
    ok(t->digest_final_fn != NULL, "field: digest_final_fn");
    ok(t->digest_fn != NULL, "field: digest_fn");
    ok(t->hmac_ctx_size_fn != NULL, "field: hmac_ctx_size_fn");
    ok(t->hmac_init_fn != NULL, "field: hmac_init_fn");
    ok(t->hmac_update_fn != NULL, "field: hmac_update_fn");
    ok(t->hmac_final_generate_fn != NULL, "field: hmac_final_generate_fn");
    ok(t->hmac_final_verify_fn != NULL, "field: hmac_final_verify_fn");
    ok(t->hmac_generate_fn != NULL, "field: hmac_generate_fn");
    ok(t->hmac_verify_fn != NULL, "field: hmac_verify_fn");

    /* the entries behave: SHA-256("abc") through the one-shot entry point */
    di = t->ccsha256_di;
    ok(di != NULL && di->output_size == 32, "registry: sha256 descriptor");
    hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", expected, 32);
    t->ccdigest_fn(di, 3, "abc", digest);
    ok(memcmp(digest, expected, 32) == 0, "registry: ccdigest_fn SHA-256(abc)");

    /* and through init/update/final split across two updates */
    memset(ctx_bytes, 0, sizeof(ctx_bytes));
    t->ccdigest_init_fn(di, ctx);
    t->ccdigest_update_fn(di, ctx, 1, "a");
    t->ccdigest_update_fn(di, ctx, 2, "bc");
    t->ccdigest_final_fn(di, ctx, digest);
    ok(memcmp(digest, expected, 32) == 0, "registry: init/update/final SHA-256(abc)");

    /* the digest dispatch agrees with the descriptor */
    ok(t->digest_ctx_size_fn(CRYPTO_DIGEST_ALG_SHA256) <= sizeof(ctx_bytes),
       "registry: digest_ctx_size_fn fits the declared context");
    memset(ctx_bytes, 0, sizeof(ctx_bytes));
    t->digest_init_fn(CRYPTO_DIGEST_ALG_SHA256, ctx, sizeof(ctx_bytes));
    t->digest_update_fn(CRYPTO_DIGEST_ALG_SHA256, ctx, sizeof(ctx_bytes), "abc", 3);
    t->digest_final_fn(CRYPTO_DIGEST_ALG_SHA256, ctx, sizeof(ctx_bytes), digest, di->output_size);
    ok(memcmp(digest, expected, 32) == 0, "registry: digest dispatch SHA-256(abc)");

    /* a real entry, not a forward to a stub: 0101..01 is a DES weak key */
    ok(t->ccdes_key_is_weak_fn(weak, 8) == 1, "registry: DES weak key seen");

    /* built once: the second call is the same table, not a rebuild */
    ok(cckeckext_crypto_functions() == t, "registry: the table is stable");

    /* the RSA entry refuses what it cannot do rather than guessing: an OID it
     * does not verify, and a digest of the wrong length, are both failures */
    {
        bool valid = true;
        int rc;

        rc = t->ccrsa_verify_pkcs1v15_fn(NULL, CC_DIGEST_OID_MD5, 16, digest, 0, digest, &valid);
        ok(rc == CCERR_PARAMETER && !valid, "registry: rsa refuses an unverifiable OID");
        valid = true;
        rc = t->ccrsa_verify_pkcs1v15_fn(NULL, CC_DIGEST_OID_SHA256, 20, digest, 0, digest, &valid);
        ok(rc == CCERR_PARAMETER && !valid, "registry: rsa refuses a digest of the wrong length");
    }

    printf("libcc_kext_registry: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
