/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * g_crypto_funcs ChaCha20-Poly1305 vtable over ccmode_chacha20poly1305.
 * Nothing here allocates: a caller supplies its own context.
 */

#include <corecrypto/cc_priv.h>
#include <corecrypto/ccchacha_compat.h>

#include <corecrypto/ccmem.h>

static const struct ccchacha20poly1305_info info_stub = {0};

static const struct ccchacha20poly1305_info *chacha_info(void)
{
    return &info_stub;
}

static int chacha_init(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx,
                       const uint8_t *key)
{
    (void)info;
    if (ctx == NULL || key == NULL) {
        return CCERR_PARAMETER;
    }
    return ccchacha20poly1305_encrypt_mode()->setkey(ccchacha20poly1305_encrypt_mode(), ctx,
                                                     CCCHACHA20POLY1305_KEY_SIZE, key);
}

static int chacha_reset(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx)
{
    (void)info;
    if (ctx == NULL) {
        return CCERR_PARAMETER;
    }
    if ((ctx->flags & CCCHACHA20POLY1305_KEY_SET) == 0) {
        return CCERR_CALL_SEQUENCE;
    }
    /* The key schedule lives in ctx->chacha; keep it and drop the message. */
    ctx->aad_len = 0;
    ctx->text_len = 0;
    ctx->aad_used = 0;
    ctx->text_used = 0;
    memset(&ctx->poly, 0, sizeof(ctx->poly));
    ctx->flags = CCCHACHA20POLY1305_KEY_SET;
    return 0;
}

static int chacha_setnonce(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx,
                           const uint8_t *nonce)
{
    (void)info;
    if (ctx == NULL || nonce == NULL) {
        return CCERR_PARAMETER;
    }
    return ccchacha20poly1305_encrypt_mode()->set_iv(ccchacha20poly1305_encrypt_mode(), ctx, nonce);
}

static int chacha_incnonce(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx,
                           uint8_t *nonce)
{
    unsigned i;

    (void)info;
    if (ctx == NULL || nonce == NULL) {
        return CCERR_PARAMETER;
    }
    /* 96-bit little-endian increment, the representation Apple's helper
     * uses.  Carry stops at the first byte that does not wrap. */
    for (i = 0; i < CCCHACHA20POLY1305_NONCE_SIZE; i++) {
        nonce[i] = (uint8_t)(nonce[i] + 1u);
        if (nonce[i] != 0) {
            break;
        }
    }
    return ccchacha20poly1305_encrypt_mode()->set_iv(ccchacha20poly1305_encrypt_mode(), ctx, nonce);
}

static int chacha_aad(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx,
                      size_t nbytes, const void *aad)
{
    (void)info;
    return ccchacha20poly1305_encrypt_mode()->aad(ccchacha20poly1305_encrypt_mode(), ctx, nbytes,
                                                  aad);
}

static int chacha_encrypt(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx,
                          size_t nbytes, const void *ptext, void *ctext)
{
    (void)info;
    return ccchacha20poly1305_encrypt_mode()->crypt(ccchacha20poly1305_encrypt_mode(), ctx, nbytes,
                                                    ptext, ctext);
}

static int chacha_finalize(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx,
                           uint8_t *tag)
{
    (void)info;
    return ccchacha20poly1305_encrypt_mode()->finalize(ccchacha20poly1305_encrypt_mode(), ctx,
                                                       CCCHACHA20POLY1305_TAG_SIZE, tag);
}

static int chacha_decrypt(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx,
                          size_t nbytes, const void *ctext, void *ptext)
{
    (void)info;
    return ccchacha20poly1305_decrypt_mode()->crypt(ccchacha20poly1305_decrypt_mode(), ctx, nbytes,
                                                    ctext, ptext);
}

static int chacha_verify(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx,
                         const uint8_t *tag)
{
    uint8_t expected[CCCHACHA20POLY1305_TAG_SIZE];
    int rc;

    (void)info;
    if (ctx == NULL || tag == NULL) {
        return CCERR_PARAMETER;
    }
    rc = ccchacha20poly1305_decrypt_mode()->finalize(ccchacha20poly1305_decrypt_mode(), ctx,
                                                     sizeof(expected), expected);
    if (rc == 0) {
        rc = (cc_cmp_safe(sizeof(expected), expected, tag) == 0) ? CCERR_OK : CCERR_INTEGRITY;
    }
    cc_clear(sizeof(expected), expected);
    return rc;
}

const struct ccchacha20poly1305_fns ccchacha20poly1305_fns = {
    chacha_info, chacha_init,    chacha_reset,    chacha_setnonce, chacha_incnonce,
    chacha_aad,  chacha_encrypt, chacha_finalize, chacha_decrypt,  chacha_verify,
};
