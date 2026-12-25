/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Luby-Rackoff over AES (see `cclr.h` for the construction and why it is
 * here). The round function is AES-ECB over the round number, the half block
 * and zero fill, whole blocks, read left to right; the halves are whole bytes
 * because `block_nbits` is a multiple of 16. For a block of at most 256 bits
 * that input is one AES block; wider blocks use more.
 */

#include <corecrypto/cclr.h>

#include <corecrypto/ccmem.h>

/* The largest block `cclr` takes, in bytes, and the round input that holds
 * it: the round byte plus a half block, zero-padded to whole AES blocks. */
#define CCLR_MAX_BLOCK 64
#define CCLR_MAX_HALF (CCLR_MAX_BLOCK / 2)
#define CCLR_MAX_ROUND_INPUT (1 + CCLR_MAX_HALF + 15)

/* The round function: AES-ECB over the round number, the half block and zero
 * fill, whole blocks, read left to right; the first `half_nbytes` bytes are
 * the round output. For a half of at most 15 bytes this is one block. */
static void round_function(const struct cclr_info *info, size_t round, const unsigned char *half,
                           size_t half_nbytes, unsigned char *out)
{
    unsigned char in[CCLR_MAX_ROUND_INPUT];
    unsigned char o[CCLR_MAX_ROUND_INPUT];
    size_t in_nbytes = ((1 + half_nbytes + 15) / 16) * 16;

    memset(in, 0, in_nbytes);
    in[0] = (unsigned char)round;
    memmove(in + 1, half, half_nbytes);
    for (size_t off = 0; off < in_nbytes; off += CCAES_BLOCK_SIZE) {
        ccaes_encrypt_block(&info->key, in + off, o + off);
    }
    memmove(out, o, half_nbytes);
    cc_clear(sizeof in, in);
    cc_clear(sizeof o, o);
}

int cclr_aes_init(cclr_ctx_t *ctx, cclr_info_t *info, size_t aes_key_nbytes, const void *aes_key,
                  size_t block_nbits, size_t nrounds)
{
    if (ctx == NULL || info == NULL || aes_key == NULL) {
        return -1;
    }
    /* The key sizes `ccaes_expand_key` accepts (AES-128/192/256). */
    if (aes_key_nbytes != 16 && aes_key_nbytes != 24 && aes_key_nbytes != 32) {
        return -1;
    }
    if (block_nbits == 0 || block_nbits % 16 != 0 || block_nbits < 128 ||
        block_nbits > 8 * CCLR_MAX_BLOCK) {
        return -1;
    }
    if (nrounds == 0) {
        return -1;
    }
    ccaes_expand_key(&info->key, aes_key_nbytes, aes_key);
    ctx->info = info;
    ctx->block_nbits = block_nbits;
    ctx->nrounds = nrounds;
    return 0;
}

size_t cclr_block_nbytes(const cclr_ctx_t *ctx)
{
    if (ctx == NULL || ctx->info == NULL) {
        return 0;
    }
    return ctx->block_nbits / 8;
}

int cclr_encrypt_block(const cclr_ctx_t *ctx, size_t block_nbytes, void *ctext_block,
                       const void *ptext_block)
{
    unsigned char l[CCLR_MAX_HALF];
    unsigned char r[CCLR_MAX_HALF];
    unsigned char f[CCLR_MAX_HALF];
    const unsigned char *p = ptext_block;
    unsigned char *c = ctext_block;
    size_t half;

    if (ctx == NULL || ctx->info == NULL || ctext_block == NULL || ptext_block == NULL) {
        return -1;
    }
    if (block_nbytes != cclr_block_nbytes(ctx) || block_nbytes > CCLR_MAX_BLOCK) {
        return -1;
    }
    half = block_nbytes / 2;
    memcpy(l, p, half);
    memcpy(r, p + half, half);
    for (size_t round = 0; round < ctx->nrounds; round++) {
        round_function(ctx->info, round, r, half, f);
        for (size_t i = 0; i < half; i++) {
            f[i] = (unsigned char)(l[i] ^ f[i]);
        }
        memcpy(l, r, half);
        memcpy(r, f, half);
    }
    memcpy(c, l, half);
    memcpy(c + half, r, half);
    return 0;
}

int cclr_decrypt_block(const cclr_ctx_t *ctx, size_t block_nbytes, void *ptext_block,
                       const void *ctext_block)
{
    unsigned char l[CCLR_MAX_HALF];
    unsigned char r[CCLR_MAX_HALF];
    unsigned char f[CCLR_MAX_HALF];
    const unsigned char *c = ctext_block;
    unsigned char *p = ptext_block;
    size_t half;

    if (ctx == NULL || ctx->info == NULL || ctext_block == NULL || ptext_block == NULL) {
        return -1;
    }
    if (block_nbytes != cclr_block_nbytes(ctx) || block_nbytes > CCLR_MAX_BLOCK) {
        return -1;
    }
    half = block_nbytes / 2;
    memcpy(l, c, half);
    memcpy(r, c + half, half);
    for (size_t round = ctx->nrounds; round-- > 0;) {
        round_function(ctx->info, round, l, half, f);
        for (size_t i = 0; i < half; i++) {
            f[i] = (unsigned char)(r[i] ^ f[i]);
        }
        memcpy(r, l, half);
        memcpy(l, f, half);
    }
    memcpy(p, l, half);
    memcpy(p + half, r, half);
    return 0;
}
