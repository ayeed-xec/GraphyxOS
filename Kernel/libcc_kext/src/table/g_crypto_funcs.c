/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * g_crypto_funcs: the table XNU's crypto consumers reach cryptography through
 * (M8, the milestone that makes this library the kernel's provider).
 *
 * XNU owns the symbol. `libkern/crypto/register_crypto.c` defines
 * `g_crypto_funcs` as NULL and publishes a table through
 * `register_crypto_functions()`; this file is what that call is handed.
 *
 * Every field is a real entry point of this library: nothing is NULL and
 * nothing forwards to a stub. The table is built on the first call, before any
 * thread can race it, and is never rebuilt.
 *
 * The few adapters below exist because Apple's header spells a parameter as
 * `void *` or names the digest by DER OID where this library's own prototype is
 * narrower. Each one is an exact forward: no policy, no defaulting, no
 * behaviour of its own.
 */

#include <corecrypto/cckext.h>

#include <corecrypto/ccaes.h>
#include <corecrypto/ccchacha_compat.h>
#include <corecrypto/ccdes.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/ccgcm.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccmd5.h>
#include <corecrypto/ccmode_compat.h>
#include <corecrypto/ccpad_compat.h>
#include <corecrypto/ccrand.h>
#include <corecrypto/ccrsa.h>
#include <corecrypto/ccsha.h>
#include <corecrypto/ccxts.h>
#include <corecrypto/cryptodispatch.h>

#include <corecrypto/ccmem.h>

/* ---- digests ------------------------------------------------------------ */

static void gcf_digest_final(const struct ccdigest_info *di, ccdigest_ctx_t ctx, void *digest)
{
    ccdigest_final(di, ctx, digest);
}

static void gcf_digest(const struct ccdigest_info *di, unsigned long len, const void *data,
                       void *digest)
{
    ccdigest(di, (size_t)len, data, digest);
}

/* ---- hmac --------------------------------------------------------------- */

static void gcf_hmac_init(const struct ccdigest_info *di, cchmac_ctx_t ctx, unsigned long key_len,
                          const void *key)
{
    cchmac_init(di, ctx, (size_t)key_len, key);
}

static void gcf_hmac_update(const struct ccdigest_info *di, cchmac_ctx_t ctx,
                            unsigned long data_len, const void *data)
{
    cchmac_update(di, ctx, (size_t)data_len, data);
}

static void gcf_hmac_final(const struct ccdigest_info *di, cchmac_ctx_t ctx, unsigned char *mac)
{
    cchmac_final(di, ctx, mac);
}

static void gcf_hmac(const struct ccdigest_info *di, unsigned long key_len, const void *key,
                     unsigned long data_len, const void *data, unsigned char *mac)
{
    cchmac(di, (size_t)key_len, key, (size_t)data_len, data, mac);
}

/* ---- gcm helpers -------------------------------------------------------- */

static int gcf_gcm_init_with_iv(const struct ccmode_gcm *mode, ccgcm_ctx *ctx, size_t key_nbytes,
                                const void *key, const void *iv)
{
    return ccgcm_init_with_iv(mode, ctx, key_nbytes, key, iv);
}

static int gcf_gcm_inc_iv(const struct ccmode_gcm *mode, ccgcm_ctx *ctx, void *iv)
{
    return ccgcm_inc_iv(mode, ctx, iv);
}

/* ---- DES key helpers ---------------------------------------------------- */

static int gcf_des_key_is_weak(void *key, unsigned long length)
{
    return ccdes_key_is_weak(key, (size_t)length);
}

static void gcf_des_key_set_odd_parity(void *key, unsigned long length)
{
    cckeckext_des_key_set_odd_parity(key, (size_t)length);
}

/* ---- the table ---------------------------------------------------------- */

static struct crypto_functions g_cckext_crypto;
static bool g_cckext_crypto_built;

crypto_functions_t cckeckext_crypto_functions(void)
{
    if (!g_cckext_crypto_built) {
        g_cckext_crypto = (struct crypto_functions){
            /* digest common functions */
            .ccdigest_init_fn = ccdigest_init,
            .ccdigest_update_fn = ccdigest_update,
            .ccdigest_final_fn = gcf_digest_final,
            .ccdigest_fn = gcf_digest,
            /* digest implementations */
            .ccmd5_di = ccmd5_di(),
            .ccsha1_di = cckeckext_sha1_di(),
            .ccsha256_di = ccsha256_di(),
            .ccsha384_di = ccsha384_di(),
            .ccsha512_di = ccsha512_di(),

            /* hmac common functions */
            .cchmac_init_fn = gcf_hmac_init,
            .cchmac_update_fn = gcf_hmac_update,
            .cchmac_final_fn = gcf_hmac_final,
            .cchmac_fn = gcf_hmac,

            /* AES, ecb, cbc, ctr, xts and gcm */
            .ccaes_ecb_encrypt = ccaes_ecb_encrypt_mode(),
            .ccaes_ecb_decrypt = ccaes_ecb_decrypt_mode(),
            .ccaes_cbc_encrypt = cckeckext_aes_cbc_encrypt_mode(),
            .ccaes_cbc_decrypt = cckeckext_aes_cbc_decrypt_mode(),
            .ccaes_ctr_crypt = ccaes_ctr_crypt_mode(),
            .ccaes_xts_encrypt = ccaes_xts_encrypt_mode(),
            .ccaes_xts_decrypt = ccaes_xts_decrypt_mode(),
            .ccaes_gcm_encrypt = ccaes_gcm_encrypt_mode(),
            .ccaes_gcm_decrypt = ccaes_gcm_decrypt_mode(),

            .ccgcm_init_with_iv_fn = gcf_gcm_init_with_iv,
            .ccgcm_inc_iv_fn = gcf_gcm_inc_iv,

            .ccchacha20poly1305_fns = &ccchacha20poly1305_fns,

            /* DES, ecb and cbc */
            .ccdes_ecb_encrypt = ccdes_ecb_encrypt_mode(),
            .ccdes_ecb_decrypt = ccdes_ecb_decrypt_mode(),
            .ccdes_cbc_encrypt = ccdes_cbc_encrypt_mode(),
            .ccdes_cbc_decrypt = ccdes_cbc_decrypt_mode(),
            /* Triple DES, ecb and cbc */
            .cctdes_ecb_encrypt = cctdes_ecb_encrypt_mode(),
            .cctdes_ecb_decrypt = cctdes_ecb_decrypt_mode(),
            .cctdes_cbc_encrypt = cctdes_cbc_encrypt_mode(),
            .cctdes_cbc_decrypt = cctdes_cbc_decrypt_mode(),
            /* DES key helpers */
            .ccdes_key_is_weak_fn = gcf_des_key_is_weak,
            .ccdes_key_set_odd_parity_fn = gcf_des_key_set_odd_parity,
            /* CTS3 */
            .ccpad_cts3_encrypt_fn = ccpad_cts3_encrypt_compat,
            .ccpad_cts3_decrypt_fn = ccpad_cts3_decrypt_compat,

            /* rng */
            .ccrng_fn = ccrng_get_fn,

            /* rsa */
            .ccrsa_make_pub_fn = ccrsa_make_pub,
            .ccrsa_verify_pkcs1v15_fn = ccrsa_verify_pkcs1v15,

            /* random */
            .random_generate_fn = random_generate,
            .random_uniform_fn = random_uniform,
            .random_kmem_ctx_size_fn = random_kmem_ctx_size,
            .random_kmem_init_fn = random_kmem_init,

            /* digest dispatch */
            .digest_ctx_size_fn = crypto_digest_ctx_size,
            .digest_init_fn = crypto_digest_init,
            .digest_update_fn = crypto_digest_update,
            .digest_final_fn = crypto_digest_final,
            .digest_fn = crypto_digest,

            /* hmac dispatch */
            .hmac_ctx_size_fn = crypto_hmac_ctx_size,
            .hmac_init_fn = crypto_hmac_init,
            .hmac_update_fn = crypto_hmac_update,
            .hmac_final_generate_fn = crypto_hmac_final,
            .hmac_final_verify_fn = crypto_hmac_final_verify,
            .hmac_generate_fn = crypto_hmac_oneshot,
            .hmac_verify_fn = crypto_hmac_verify,
        };
        g_cckext_crypto_built = true;
    }
    return &g_cckext_crypto;
}
