/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The digest and HMAC half of the g_crypto_funcs dispatch layer (M8): every
 * entry point switches on crypto_digest_alg_t to the ccdigest_info built in
 * Kernel/libcc_kext, so the table can be filled without a single line of
 * copied Apple code. The signatures are register_crypto.h's field types.
 *
 * No allocation: one-shot operations use a context on the caller's stack.
 * No asserts: an unknown algorithm, a short ctx_size or a short output buffer
 * makes the call a no-op (false for verification); size queries return
 * (size_t)-1. HMAC tags are compared with cc_cmp_safe, never memcmp.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccmd5.h>
#include <corecrypto/ccmode_compat.h>
#include <corecrypto/ccsha.h>
#include <corecrypto/cryptodispatch.h>

static const struct ccdigest_info *cck_di_for_alg(crypto_digest_alg_t alg)
{
    switch (alg) {
    case CRYPTO_DIGEST_ALG_MD5:
        return ccmd5_di();
    case CRYPTO_DIGEST_ALG_SHA1:
        return cckeckext_sha1_di();
    case CRYPTO_DIGEST_ALG_SHA256:
        return ccsha256_di();
    case CRYPTO_DIGEST_ALG_SHA384:
        return ccsha384_di();
    case CRYPTO_DIGEST_ALG_SHA512:
        return ccsha512_di();
    case CRYPTO_DIGEST_ALG_NONE:
    default:
        return NULL;
    }
}

/* A context is usable only when it is at least as large as ccdigest_ctx. */
static struct ccdigest_ctx *cck_digest_ctx(const struct ccdigest_info *di, void *ctx,
                                           size_t ctx_size)
{
    if (di == NULL || ctx == NULL || ctx_size < ccdigest_di_size(di)) {
        return NULL;
    }
    return (struct ccdigest_ctx *)ctx;
}

static struct cchmac_ctx *cck_hmac_ctx(const struct ccdigest_info *di, void *ctx, size_t ctx_size)
{
    if (di == NULL || ctx == NULL || ctx_size < cchmac_di_size(di)) {
        return NULL;
    }
    return (struct cchmac_ctx *)ctx;
}

size_t crypto_digest_ctx_size(crypto_digest_alg_t alg)
{
    const struct ccdigest_info *di = cck_di_for_alg(alg);

    if (di == NULL) {
        return (size_t)-1;
    }
    return ccdigest_di_size(di);
}

void crypto_digest_init(crypto_digest_alg_t alg, void *ctx, size_t ctx_size)
{
    const struct ccdigest_info *di = cck_di_for_alg(alg);
    struct ccdigest_ctx *dctx = cck_digest_ctx(di, ctx, ctx_size);

    if (dctx != NULL) {
        ccdigest_init(di, dctx);
    }
}

void crypto_digest_update(crypto_digest_alg_t alg, void *ctx, size_t ctx_size, const void *data,
                          size_t data_size)
{
    const struct ccdigest_info *di = cck_di_for_alg(alg);
    struct ccdigest_ctx *dctx = cck_digest_ctx(di, ctx, ctx_size);

    if (dctx == NULL || (data == NULL && data_size != 0)) {
        return;
    }
    ccdigest_update(di, dctx, data_size, data);
}

void crypto_digest_final(crypto_digest_alg_t alg, void *ctx, size_t ctx_size, void *digest,
                         size_t digest_size)
{
    const struct ccdigest_info *di = cck_di_for_alg(alg);
    struct ccdigest_ctx *dctx = cck_digest_ctx(di, ctx, ctx_size);

    if (dctx == NULL || digest == NULL || digest_size < di->output_size) {
        return;
    }
    ccdigest_final(di, dctx, (unsigned char *)digest);
}

void crypto_digest(crypto_digest_alg_t alg, const void *data, size_t data_size, void *digest,
                   size_t digest_size)
{
    const struct ccdigest_info *di = cck_di_for_alg(alg);

    if (di == NULL || digest == NULL || digest_size < di->output_size ||
        (data == NULL && data_size != 0)) {
        return;
    }
    ccdigest(di, data_size, data, (unsigned char *)digest);
}

size_t crypto_hmac_ctx_size(crypto_digest_alg_t alg)
{
    const struct ccdigest_info *di = cck_di_for_alg(alg);

    if (di == NULL) {
        return (size_t)-1;
    }
    return cchmac_di_size(di);
}

size_t crypto_hmac_di_size(crypto_digest_alg_t alg)
{
    return crypto_hmac_ctx_size(alg);
}

void crypto_hmac_init(crypto_digest_alg_t alg, void *ctx, size_t ctx_size, const void *key,
                      size_t key_size)
{
    const struct ccdigest_info *di = cck_di_for_alg(alg);
    struct cchmac_ctx *hctx = cck_hmac_ctx(di, ctx, ctx_size);

    if (hctx == NULL || (key == NULL && key_size != 0)) {
        return;
    }
    cchmac_init(di, hctx, key_size, key);
}

void crypto_hmac_update(crypto_digest_alg_t alg, void *ctx, size_t ctx_size, const void *data,
                        size_t data_size)
{
    const struct ccdigest_info *di = cck_di_for_alg(alg);
    struct cchmac_ctx *hctx = cck_hmac_ctx(di, ctx, ctx_size);

    if (hctx == NULL || (data == NULL && data_size != 0)) {
        return;
    }
    cchmac_update(di, hctx, data_size, data);
}

void crypto_hmac_final(crypto_digest_alg_t alg, void *ctx, size_t ctx_size, void *tag,
                       size_t tag_size)
{
    const struct ccdigest_info *di = cck_di_for_alg(alg);
    struct cchmac_ctx *hctx = cck_hmac_ctx(di, ctx, ctx_size);

    if (hctx == NULL || tag == NULL || tag_size < di->output_size) {
        return;
    }
    cchmac_final(di, hctx, (unsigned char *)tag);
}

bool crypto_hmac_final_verify(crypto_digest_alg_t alg, void *ctx, size_t ctx_size, const void *tag,
                              size_t tag_size)
{
    const struct ccdigest_info *di = cck_di_for_alg(alg);
    struct cchmac_ctx *hctx = cck_hmac_ctx(di, ctx, ctx_size);
    unsigned char mac[CCK_MAX_STATE];
    bool ok;

    if (hctx == NULL || tag == NULL || tag_size != di->output_size) {
        return false;
    }
    cchmac_final(di, hctx, mac);
    ok = cc_cmp_safe(di->output_size, tag, mac) == 0;
    cc_clear(sizeof(mac), mac);
    return ok;
}

void crypto_hmac_oneshot(crypto_digest_alg_t alg, const void *key, size_t key_size,
                         const void *data, size_t data_size, void *tag, size_t tag_size)
{
    const struct ccdigest_info *di = cck_di_for_alg(alg);

    if (di == NULL || tag == NULL || tag_size < di->output_size || (key == NULL && key_size != 0) ||
        (data == NULL && data_size != 0)) {
        return;
    }
    cchmac(di, key_size, key, data_size, data, (unsigned char *)tag);
}

bool crypto_hmac_verify(crypto_digest_alg_t alg, const void *key, size_t key_size, const void *data,
                        size_t data_size, const void *tag, size_t tag_size)
{
    const struct ccdigest_info *di = cck_di_for_alg(alg);
    unsigned char mac[CCK_MAX_STATE];
    bool ok;

    if (di == NULL || tag == NULL || tag_size != di->output_size ||
        (key == NULL && key_size != 0) || (data == NULL && data_size != 0)) {
        return false;
    }
    cchmac(di, key_size, key, data_size, data, mac);
    ok = cc_cmp_safe(di->output_size, tag, mac) == 0;
    cc_clear(sizeof(mac), mac);
    return ok;
}
