/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ChaCha20-Poly1305 AEAD, written from RFC 8439 section 2.8. Setting the IV
 * also derives the one-time Poly1305 key from the counter-0 block and moves
 * the stream to counter 1, so a context is used for exactly one message.
 *
 * The MAC input is AAD || pad16 || ciphertext || pad16 || len(AAD) ||
 * len(ciphertext), the two lengths 64-bit little-endian. The encrypting and
 * decrypting paths differ only in which buffer the ciphertext is read from,
 * so both modes share everything else.
 */

#include <corecrypto/cc_priv.h>
#include <corecrypto/ccchacha20poly1305.h>
#include <corecrypto/ccmem.h>

#if defined(__aarch64__)
#include "../cpu/cc_cpu.h"
size_t ccchacha20poly1305_bulk_neon(struct ccchacha20_ctx *ctx, struct ccpoly1305_ctx *poly,
                                    size_t nbytes, const void *in, void *out, int encrypt);
#endif

static int setkey(const struct ccmode_chacha20poly1305 *mode, void *vctx, size_t key_len,
                  const void *key)
{
    struct ccchacha20poly1305_ctx *ctx = (struct ccchacha20poly1305_ctx *)vctx;

    (void)mode;
    if (ctx == NULL || key == NULL || key_len != CCCHACHA20POLY1305_KEY_SIZE) {
        return CCERR_PARAMETER;
    }
    memset(ctx, 0, sizeof(*ctx));
    if (ccchacha20_init(&ctx->chacha, key_len, key) != 0) {
        return CCERR_PARAMETER;
    }
    ctx->flags = CCCHACHA20POLY1305_KEY_SET;
    return 0;
}

static int set_iv(const struct ccmode_chacha20poly1305 *mode, void *vctx, const void *nonce)
{
    struct ccchacha20poly1305_ctx *ctx = (struct ccchacha20poly1305_ctx *)vctx;
    unsigned char block[CCCHACHA20_BLOCK_SIZE];

    (void)mode;
    if (ctx == NULL || nonce == NULL) {
        return CCERR_PARAMETER;
    }
    if ((ctx->flags & CCCHACHA20POLY1305_KEY_SET) == 0) {
        return CCERR_CALL_SEQUENCE;
    }
    if (ccchacha20_set_nonce(&ctx->chacha, nonce) != 0 ||
        ccchacha20_set_counter(&ctx->chacha, 0) != 0) {
        return CCERR_CALL_SEQUENCE;
    }
    ccchacha20_block(ctx->chacha.state, block);
    ctx->chacha.state[12] = ctx->chacha.state[12] + 1;
    ctx->chacha.blocks = 1;
    ctx->chacha.used = CCCHACHA20_BLOCK_SIZE; /* the counter-0 block is fully consumed */
    ccpoly1305_init(&ctx->poly, block);
    cc_clear(sizeof(block), block);
    ctx->flags |= CCCHACHA20POLY1305_IV_SET;
    return 0;
}

static void flush_padding(struct ccchacha20poly1305_ctx *ctx, unsigned char *buf, size_t used)
{
    if (used != 0) {
        memset(buf + used, 0, CCPOLY1305_BLOCK_SIZE - used);
        ccpoly1305_update(&ctx->poly, CCPOLY1305_BLOCK_SIZE, buf);
    }
}

static int aad(const struct ccmode_chacha20poly1305 *mode, void *vctx, size_t aad_len,
               const void *vaad)
{
    struct ccchacha20poly1305_ctx *ctx = (struct ccchacha20poly1305_ctx *)vctx;
    const unsigned char *p = (const unsigned char *)vaad;
    size_t left = aad_len;

    (void)mode;
    if (ctx == NULL) {
        return CCERR_PARAMETER;
    }
    if ((ctx->flags & CCCHACHA20POLY1305_IV_SET) == 0 ||
        (ctx->flags & CCCHACHA20POLY1305_AAD_DONE) != 0) {
        return CCERR_CALL_SEQUENCE;
    }
    if (aad_len != 0 && vaad == NULL) {
        return CCERR_PARAMETER;
    }
    if (aad_len > UINT64_MAX - ctx->aad_len) {
        return CCERR_PARAMETER;
    }
    ctx->aad_len += (uint64_t)aad_len;
    while (left > 0) {
        size_t take = CCPOLY1305_BLOCK_SIZE - ctx->aad_used;

        if (take > left) {
            take = left;
        }
        memcpy(ctx->aad_buf + ctx->aad_used, p, take);
        ctx->aad_used += take;
        p += take;
        left -= take;
        if (ctx->aad_used == CCPOLY1305_BLOCK_SIZE) {
            ccpoly1305_update(&ctx->poly, CCPOLY1305_BLOCK_SIZE, ctx->aad_buf);
            ctx->aad_used = 0;
        }
    }
    return 0;
}

/* Close the AAD on the first crypt call: pad it, then the text begins. */
static void close_aad(struct ccchacha20poly1305_ctx *ctx)
{
    if ((ctx->flags & CCCHACHA20POLY1305_AAD_DONE) == 0) {
        flush_padding(ctx, ctx->aad_buf, ctx->aad_used);
        ctx->aad_used = 0;
        ctx->flags |= CCCHACHA20POLY1305_AAD_DONE;
    }
}

#define CHACHAPOLY_RUN 16384

static int crypt_common(void *vctx, size_t nbytes, const void *in, void *out, int encrypt)
{
    struct ccchacha20poly1305_ctx *ctx = (struct ccchacha20poly1305_ctx *)vctx;
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    size_t left = nbytes;

    if (ctx == NULL) {
        return CCERR_PARAMETER;
    }
    if ((ctx->flags & CCCHACHA20POLY1305_IV_SET) == 0) {
        return CCERR_CALL_SEQUENCE;
    }
    if (nbytes != 0 && (in == NULL || out == NULL)) {
        return CCERR_PARAMETER;
    }
    if (nbytes > UINT64_MAX - ctx->text_len) {
        return CCERR_PARAMETER;
    }
    close_aad(ctx);
    ctx->text_len += (uint64_t)nbytes;

#if defined(__aarch64__)
    if (ctx->text_used == 0 && left >= 4 * CCCHACHA20_BLOCK_SIZE && cc_cpu_has(CC_CPU_ARM_NEON)) {
        const size_t done =
            ccchacha20poly1305_bulk_neon(&ctx->chacha, &ctx->poly, left, src, dst, encrypt);

        src += done;
        dst += done;
        left -= done;
    }
#endif

    /* Whole blocks go straight through in 16 KiB runs: short enough that the
     * MAC reads the ciphertext from the first-level cache, long enough that
     * the powers of r the vector MAC derives on each call are a small part of
     * the run. */
    while (left >= CCPOLY1305_BLOCK_SIZE && ctx->text_used == 0) {
        size_t take = left & ~(size_t)(CCPOLY1305_BLOCK_SIZE - 1);

        if (take > CHACHAPOLY_RUN) {
            take = CHACHAPOLY_RUN;
        }
        if (!encrypt) {
            ccpoly1305_update(&ctx->poly, take, src);
        }
        if (ccchacha20_crypt(&ctx->chacha, take, src, dst) != 0) {
            return CCERR_PARAMETER;
        }
        if (encrypt) {
            ccpoly1305_update(&ctx->poly, take, dst);
        }
        src += take;
        dst += take;
        left -= take;
    }

    while (left > 0) {
        size_t take = CCPOLY1305_BLOCK_SIZE - ctx->text_used;

        if (take > left) {
            take = left;
        }
        if (!encrypt) {
            memcpy(ctx->text_buf + ctx->text_used, src, take);
        }
        if (ccchacha20_crypt(&ctx->chacha, take, src, dst) != 0) {
            return CCERR_PARAMETER;
        }
        if (encrypt) {
            memcpy(ctx->text_buf + ctx->text_used, dst, take);
        }
        ctx->text_used += take;
        if (ctx->text_used == CCPOLY1305_BLOCK_SIZE) {
            ccpoly1305_update(&ctx->poly, CCPOLY1305_BLOCK_SIZE, ctx->text_buf);
            ctx->text_used = 0;
        }
        src += take;
        dst += take;
        left -= take;
    }
    return 0;
}

static int encrypt_crypt(const struct ccmode_chacha20poly1305 *mode, void *ctx, size_t nbytes,
                         const void *in, void *out)
{
    (void)mode;
    return crypt_common(ctx, nbytes, in, out, 1);
}

static int decrypt_crypt(const struct ccmode_chacha20poly1305 *mode, void *ctx, size_t nbytes,
                         const void *in, void *out)
{
    (void)mode;
    return crypt_common(ctx, nbytes, in, out, 0);
}

static int encrypt_finalize(const struct ccmode_chacha20poly1305 *mode, void *vctx, size_t tag_size,
                            void *tag)
{
    struct ccchacha20poly1305_ctx *ctx = (struct ccchacha20poly1305_ctx *)vctx;
    unsigned char lens[16];

    (void)mode;
    if (ctx == NULL || tag == NULL || tag_size != CCCHACHA20POLY1305_TAG_SIZE) {
        return CCERR_PARAMETER;
    }
    if ((ctx->flags & CCCHACHA20POLY1305_IV_SET) == 0) {
        return CCERR_CALL_SEQUENCE;
    }
    close_aad(ctx);
    flush_padding(ctx, ctx->text_buf, ctx->text_used);
    ctx->text_used = 0;

    for (unsigned i = 0; i < 8; i++) {
        lens[i] = (unsigned char)(ctx->aad_len >> (8 * i));
        lens[8 + i] = (unsigned char)(ctx->text_len >> (8 * i));
    }
    ccpoly1305_update(&ctx->poly, sizeof(lens), lens);
    ccpoly1305_finalize(&ctx->poly, tag);
    cc_clear(sizeof(lens), lens);
    /* Drop what the message derived and keep the key schedule, so `reset` can
       start a new message from the same key (the contract in
       ccchacha_compat.h). The IV flag goes, so a second finalize is out of
       sequence. */
    memset(&ctx->poly, 0, sizeof(ctx->poly));
    cc_clear(sizeof(ctx->aad_buf), ctx->aad_buf);
    cc_clear(sizeof(ctx->text_buf), ctx->text_buf);
    cc_clear(sizeof(ctx->chacha.keystream), ctx->chacha.keystream);
    ctx->chacha.blocks = 0;
    ctx->chacha.used = 0;
    ctx->aad_len = 0;
    ctx->text_len = 0;
    ctx->aad_used = 0;
    ctx->text_used = 0;
    ctx->flags = CCCHACHA20POLY1305_KEY_SET;
    return 0;
}

/* The received tag comes in `tag` and the computed one goes out in its place,
   as with GCM: the mode compares, so that a caller who reads the result alone
   never takes a changed message for a genuine one. */
static int decrypt_finalize(const struct ccmode_chacha20poly1305 *mode, void *vctx, size_t tag_size,
                            void *tag)
{
    unsigned char computed[CCCHACHA20POLY1305_TAG_SIZE];
    int differ;
    int status = encrypt_finalize(mode, vctx, tag_size, computed);

    if (status != 0 || tag == NULL) {
        cc_clear(sizeof(computed), computed);
        return status != 0 ? status : CCERR_PARAMETER;
    }
    differ = cc_cmp_safe(sizeof(computed), computed, tag);
    memcpy(tag, computed, sizeof(computed));
    cc_clear(sizeof(computed), computed);
    return differ != 0 ? CCERR_INTEGRITY : CCERR_OK;
}

static const struct ccmode_chacha20poly1305 encrypt_mode = {
    sizeof(struct ccchacha20poly1305_ctx),
    CCCHACHA20_BLOCK_SIZE,
    CCCHACHA20POLY1305_KEY_SIZE,
    CCCHACHA20POLY1305_NONCE_SIZE,
    setkey,
    set_iv,
    aad,
    encrypt_crypt,
    encrypt_finalize,
};

static const struct ccmode_chacha20poly1305 decrypt_mode = {
    sizeof(struct ccchacha20poly1305_ctx),
    CCCHACHA20_BLOCK_SIZE,
    CCCHACHA20POLY1305_KEY_SIZE,
    CCCHACHA20POLY1305_NONCE_SIZE,
    setkey,
    set_iv,
    aad,
    decrypt_crypt,
    decrypt_finalize,
};

const struct ccmode_chacha20poly1305 *ccchacha20poly1305_encrypt_mode(void)
{
    return &encrypt_mode;
}

const struct ccmode_chacha20poly1305 *ccchacha20poly1305_decrypt_mode(void)
{
    return &decrypt_mode;
}

int ccchacha20poly1305_one_shot_impl(const struct ccmode_chacha20poly1305 *mode, const void *key,
                                     size_t key_len, const void *nonce, const void *aad_in,
                                     size_t aad_len, const void *in, size_t nbytes, void *out,
                                     void *tag, size_t tag_len)
{
    const int decrypt = mode == &decrypt_mode;
    unsigned char received[CCCHACHA20POLY1305_TAG_SIZE] = {0};
    struct ccchacha20poly1305_ctx ctx;
    int rc;

    if (mode == NULL) {
        return CCERR_PARAMETER;
    }
    /* The caller's tag is only read, so `finalize` gets a copy to replace. */
    if (decrypt) {
        if (tag == NULL || tag_len != sizeof(received)) {
            return CCERR_PARAMETER;
        }
        memcpy(received, tag, sizeof(received));
    }
    rc = mode->setkey(mode, &ctx, key_len, key);
    if (rc == 0) {
        rc = mode->set_iv(mode, &ctx, nonce);
    }
    if (rc == 0) {
        rc = mode->aad(mode, &ctx, aad_len, aad_in);
    }
    if (rc == 0) {
        rc = mode->crypt(mode, &ctx, nbytes, in, out);
    }
    if (rc == 0) {
        rc = mode->finalize(mode, &ctx, tag_len, decrypt ? received : tag);
        if (decrypt && rc != 0 && nbytes != 0) {
            cc_clear(nbytes, out);
        }
    }
    cc_clear(sizeof(ctx), &ctx);
    cc_clear(sizeof(received), received);
    return rc;
}
