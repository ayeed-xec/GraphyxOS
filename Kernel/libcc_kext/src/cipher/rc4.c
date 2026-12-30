/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RC4 (RFC 6229). The key schedule is the identity permutation stirred by the
 * key; the keystream is the RC4 PRGA, one byte per output.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccrc4.h>

static int rc4_init(const struct ccrc4_info *info, struct ccrc4_ctx *ctx, size_t key_len,
                    const void *key)
{
    const uint8_t *k = key;

    (void)info;
    /* The schedule reads 256 bytes of a longer key. CommonCryptor.h allows 512. */
    if (key_len == 0) {
        return -1;
    }
    for (int i = 0; i < 256; i++) {
        ctx->s[i] = (uint8_t)i;
    }
    for (int i = 0, j = 0; i < 256; i++) {
        uint8_t t;

        j = (j + ctx->s[i] + k[(size_t)i % key_len]) & 0xff;
        t = ctx->s[i];
        ctx->s[i] = ctx->s[j];
        ctx->s[j] = t;
    }
    ctx->i = 0;
    ctx->j = 0;
    return 0;
}

static void rc4_crypt(const struct ccrc4_info *info, struct ccrc4_ctx *ctx, size_t nbytes,
                      const void *in, void *out)
{
    const uint8_t *src = in;
    uint8_t *dst = out;

    (void)info;
    for (size_t n = 0; n < nbytes; n++) {
        uint8_t t;

        ctx->i = (uint8_t)(ctx->i + 1);
        ctx->j = (uint8_t)(ctx->j + ctx->s[ctx->i]);
        t = ctx->s[ctx->i];
        ctx->s[ctx->i] = ctx->s[ctx->j];
        ctx->s[ctx->j] = t;
        dst[n] = src[n] ^ ctx->s[(uint8_t)(ctx->s[ctx->i] + ctx->s[ctx->j])];
    }
}

static const struct ccrc4_info rc4_info = {
    sizeof(struct ccrc4_ctx),
    rc4_init,
    rc4_crypt,
};

const struct ccrc4_info *ccrc4(void)
{
    return &rc4_info;
}
