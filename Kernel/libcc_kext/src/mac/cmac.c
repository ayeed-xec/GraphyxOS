/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-CMAC as NIST SP 800-38B and RFC 4493 define it.
 *
 * The message is split into 16-byte blocks and all but the last are XORed
 * into a running value and encrypted. The last block is XORed with K1 when it
 * is complete and with K2 after 10* padding otherwise; the subkeys come from
 * doubling `AES_K(0^128)` once and twice in GF(2^128). Streaming calls hold
 * the last block back, since only `cccmac_final` can tell whether it needs
 * padding.
 *
 * Vectors: RFC 4493 section 4 and SP 800-38B appendix D.1 (AES-128, messages
 * of 0, 16, 40 and 64 bytes: BB1D6929E95937287FA37D129B756746,
 * 070A16B46B4D4144F79BDD9DD04A287C, DFA66747DE9AE63030CA32611497C827 and
 * 51F0BEBF7E3B9D92FC49741779363CFE), D.2 (AES-192: D17DDF46ADAACDE531CAC483DE7A9367
 * for the empty message) and D.3 (AES-256: 028962F61B7BF89EFC6B551F4667D983).
 */

#include <corecrypto/cccmac.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccmode_compat.h>

#include "../modes/aes_priv.h"

/* Multiply by x in GF(2^128) with SP 800-38B's reduction polynomial. */
static void dbl(const unsigned char in[CCCMAC_BLOCK_SIZE], unsigned char out[CCCMAC_BLOCK_SIZE])
{
    unsigned carry = 0;
    unsigned mask;

    for (size_t i = CCCMAC_BLOCK_SIZE; i-- > 0;) {
        unsigned v = ((unsigned)in[i] << 1) | carry;

        out[i] = (unsigned char)(v & 0xff);
        carry = v >> 8;
    }
    /* The subkeys are secret, so apply the reduction polynomial with a mask
       instead of a branch: all ones when bit 127 was set, zero otherwise. */
    mask = 0u - (carry & 1u);
    out[CCCMAC_BLOCK_SIZE - 1] ^= (unsigned char)(0x87u & mask);
}

static int make_subkeys(struct cccmac_ctx *ctx, size_t key_len, const void *key)
{
    unsigned char l[CCCMAC_BLOCK_SIZE];
    unsigned char zero[CCCMAC_BLOCK_SIZE] = {0};

    if (key_len != 16 && key_len != 24 && key_len != 32) {
        return -1;
    }
    ccaes_expand_key(&ctx->key, key_len, key);
    ccaes_encrypt_block(&ctx->key, zero, l);
    dbl(l, ctx->k1);
    dbl(ctx->k1, ctx->k2);
    cc_clear(sizeof(l), l);
    return 0;
}

/* Commit the full block in `buf`: x = AES_K(x xor buf). */
static void chain(struct cccmac_ctx *ctx)
{
    for (size_t i = 0; i < CCCMAC_BLOCK_SIZE; i++) {
        ctx->buf[i] = (unsigned char)(ctx->buf[i] ^ ctx->x[i]);
    }
    ccaes_encrypt_block(&ctx->key, ctx->buf, ctx->x);
    ctx->used = 0;
}

int cccmac_init(const struct ccmode_cbc *cbc, struct cccmac_ctx *ctx, size_t key_len,
                const void *key)
{
    memset(ctx, 0, sizeof(*ctx));
    if (cbc == NULL || cbc->block_size != CCCMAC_BLOCK_SIZE) {
        return -1;
    }
    ctx->cbc = cbc;
    return make_subkeys(ctx, key_len, key);
}

void cccmac_update(struct cccmac_ctx *ctx, size_t len, const void *data)
{
    const unsigned char *p = (const unsigned char *)data;

    while (len > 0) {
        size_t take;

        if (ctx->used == CCCMAC_BLOCK_SIZE) {
            chain(ctx);
        }
        if (ctx->used == 0 && len > CCCMAC_BLOCK_SIZE) {
            const size_t blocks = (len - 1) / CCCMAC_BLOCK_SIZE;

            ccaes_cbcmac(&ctx->key, ctx->x, blocks, p);
            p += blocks * CCCMAC_BLOCK_SIZE;
            len -= blocks * CCCMAC_BLOCK_SIZE;
        }
        take = CCCMAC_BLOCK_SIZE - ctx->used;
        if (take > len) {
            take = len;
        }
        memcpy(ctx->buf + ctx->used, p, take);
        ctx->used += take;
        p += take;
        len -= take;
    }
}

void cccmac_final(struct cccmac_ctx *ctx, void *tag)
{
    const struct ccmode_cbc *cbc;
    unsigned char out[CCCMAC_BLOCK_SIZE];

    if (ctx->used == CCCMAC_BLOCK_SIZE) {
        for (size_t i = 0; i < CCCMAC_BLOCK_SIZE; i++) {
            ctx->buf[i] = (unsigned char)(ctx->buf[i] ^ ctx->k1[i]);
        }
    }
    else {
        ctx->buf[ctx->used] = 0x80;
        memset(ctx->buf + ctx->used + 1, 0, CCCMAC_BLOCK_SIZE - ctx->used - 1);
        for (size_t i = 0; i < CCCMAC_BLOCK_SIZE; i++) {
            ctx->buf[i] = (unsigned char)(ctx->buf[i] ^ ctx->k2[i]);
        }
    }
    for (size_t i = 0; i < CCCMAC_BLOCK_SIZE; i++) {
        ctx->buf[i] = (unsigned char)(ctx->buf[i] ^ ctx->x[i]);
    }
    ccaes_encrypt_block(&ctx->key, ctx->buf, out);
    cbc = ctx->cbc;
    cc_clear(sizeof(*ctx), ctx);
    ctx->cbc = cbc;
    memcpy(tag, out, sizeof(out));
    cc_clear(sizeof(out), out);
}

int cccmac_final_generate(struct cccmac_ctx *ctx, size_t tag_len, void *tag)
{
    unsigned char whole[CCCMAC_TAG_SIZE];

    if (tag_len == 0 || tag_len > sizeof(whole)) {
        return -1;
    }
    cccmac_final(ctx, whole);
    memcpy(tag, whole, tag_len);
    cc_clear(sizeof(whole), whole);
    return 0;
}

int cccmac_one_shot(size_t key_len, const void *key, size_t len, const void *data, void *tag)
{
    struct cccmac_ctx ctx;
    int err = cccmac_init(cckeckext_aes_cbc_encrypt_mode(), &ctx, key_len, key);

    if (err != 0) {
        return err;
    }
    cccmac_update(&ctx, len, data);
    cccmac_final(&ctx, tag);
    return 0;
}
