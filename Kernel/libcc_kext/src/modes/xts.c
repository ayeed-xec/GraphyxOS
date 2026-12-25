/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-XTS as specified by IEEE 1619-2007. The tweak is the AES encryption of
 * the data unit number under the second key; every block uses the next power
 * of x in GF(2^128), and the final short block steals ciphertext from the
 * block before it. Layout and names are our own.
 */

#include <corecrypto/ccxts.h>

#include "aes_priv.h"

#define XTS_BLOCK CCAES_BLOCK_SIZE

/* Blocks per batched call. The AES back-end keeps eight blocks in flight, so
 * eight is the depth at which the tweak walk stops being the bottleneck; the
 * tweak itself is still computed one block at a time, because each one is the
 * previous one times x. */
#define XTS_BATCH 8

/* t = alpha * t, with t read as a little-endian 128-bit field element and
 * x^128 reduced by x^7 + x^2 + x + 1. */
static void xts_mul_alpha(uint8_t t[XTS_BLOCK])
{
    unsigned carry = (unsigned)(t[XTS_BLOCK - 1] >> 7);

    for (size_t i = XTS_BLOCK - 1; i > 0; i--) {
        t[i] = (uint8_t)((unsigned)(t[i] << 1) | (unsigned)(t[i - 1] >> 7));
    }
    t[0] = (uint8_t)((unsigned)t[0] << 1);
    if (carry != 0) {
        t[0] ^= 0x87;
    }
}

/* One XEX block: E(in ^ t) ^ t, or the decryption equivalent. */
static void xts_xex(const struct ccaes_key *key, const uint8_t t[XTS_BLOCK], int decrypt,
                    const uint8_t *in, uint8_t *out)
{
    uint8_t tmp[XTS_BLOCK];

    for (size_t i = 0; i < XTS_BLOCK; i++) {
        tmp[i] = (uint8_t)(in[i] ^ t[i]);
    }
    if (decrypt != 0) {
        ccaes_decrypt_block(key, tmp, tmp);
    }
    else {
        ccaes_encrypt_block(key, tmp, tmp);
    }
    for (size_t i = 0; i < XTS_BLOCK; i++) {
        out[i] = (uint8_t)(tmp[i] ^ t[i]);
    }
    cc_clear(sizeof(tmp), tmp);
}

/* A run of whole blocks, eight at a time: the eight tweaks come from walking
 * the same power of x, then one batched AES call covers them and the XORs are
 * the same masked loads the single-block path does. */
static void xts_xex_run(const struct ccxts_ctx *state, uint8_t t[XTS_BLOCK], int decrypt,
                        const uint8_t *src, uint8_t *dst, size_t blocks)
{
    uint8_t tweaks[XTS_BATCH][XTS_BLOCK];
    uint8_t buf[XTS_BATCH][XTS_BLOCK];
    size_t done = 0;

    if (ccaes_impl()->xts_blocks != NULL &&
        ccaes_impl()->xts_blocks(&state->data_key, t, decrypt, blocks, src, dst) == 0) {
        return;
    }

    while (done < blocks) {
        size_t n = blocks - done < XTS_BATCH ? blocks - done : XTS_BATCH;
        size_t j, i;

        for (j = 0; j < n; j++) {
            for (i = 0; i < XTS_BLOCK; i++) {
                tweaks[j][i] = t[i];
            }
            xts_mul_alpha(t);
        }
        for (j = 0; j < n; j++) {
            for (i = 0; i < XTS_BLOCK; i++) {
                buf[j][i] = (uint8_t)(src[(done + j) * XTS_BLOCK + i] ^ tweaks[j][i]);
            }
        }
        if (decrypt != 0) {
            ccaes_impl()->decrypt_blocks(&state->data_key, n, buf, buf);
        }
        else {
            ccaes_impl()->encrypt_blocks(&state->data_key, n, buf, buf);
        }
        for (j = 0; j < n; j++) {
            for (i = 0; i < XTS_BLOCK; i++) {
                dst[(done + j) * XTS_BLOCK + i] = (uint8_t)(buf[j][i] ^ tweaks[j][i]);
            }
        }
        done += n;
    }
    cc_clear(sizeof(tweaks), tweaks);
    cc_clear(sizeof(buf), buf);
}

static int xts_init(const struct ccmode_xts *mode, void *ctx, size_t key_len, const void *key1,
                    const void *key2)
{
    struct ccxts_ctx *state = ctx;

    (void)mode;

    if (key_len != 16 && key_len != 24 && key_len != 32) {
        return -1;
    }
    ccaes_expand_key(&state->data_key, key_len, key1);
    ccaes_expand_key(&state->tweak_key, key_len, key2);
    return 0;
}

static int xts_set_tweak(const void *ctx, void *tweak, const void *raw)
{
    uint8_t *dst = tweak;
    const uint8_t *src = raw;

    (void)ctx;
    for (size_t i = 0; i < XTS_BLOCK; i++) {
        dst[i] = src[i];
    }
    return 0;
}

static void xts_encrypt(const void *ctx, const void *tweak, size_t nbytes, const void *in,
                        void *out)
{
    const struct ccxts_ctx *state = ctx;
    const uint8_t *src = in;
    uint8_t *dst = out;
    uint8_t t[XTS_BLOCK];
    uint8_t pn[XTS_BLOCK];
    uint8_t tail[XTS_BLOCK];
    uint8_t pp[XTS_BLOCK];
    uint8_t keep[XTS_BLOCK];
    size_t full = nbytes / XTS_BLOCK;
    size_t rem = nbytes % XTS_BLOCK;
    size_t bulk;

    if (nbytes < XTS_BLOCK) {
        return;
    }

    ccaes_encrypt_block(&state->tweak_key, tweak, t);

    /* With no tail every block is a plain XEX block; with a tail the last one
     * belongs to the stealing step below. */
    bulk = rem == 0 ? full : full - 1;
    if (bulk != 0) {
        xts_xex_run(state, t, 0, src, dst, bulk);
    }
    if (rem == 0) {
        return;
    }

    /* Ciphertext stealing over the last full block P_n and the r-byte tail:
     * C = XEX(P_n), the tail emits C's first r bytes, and C_n encrypts
     * tail || C[r..15] under the next tweak. */
    for (size_t i = 0; i < XTS_BLOCK; i++) {
        pn[i] = src[(full - 1) * XTS_BLOCK + i];
    }
    for (size_t i = 0; i < rem; i++) {
        tail[i] = src[full * XTS_BLOCK + i];
    }
    xts_xex(&state->data_key, t, 0, pn, keep);
    for (size_t i = 0; i < rem; i++) {
        pp[i] = tail[i];
    }
    for (size_t i = rem; i < XTS_BLOCK; i++) {
        pp[i] = keep[i];
    }
    xts_mul_alpha(t);
    xts_xex(&state->data_key, t, 0, pp, pn);
    for (size_t i = 0; i < XTS_BLOCK; i++) {
        dst[(full - 1) * XTS_BLOCK + i] = pn[i];
    }
    for (size_t i = 0; i < rem; i++) {
        dst[full * XTS_BLOCK + i] = keep[i];
    }

    cc_clear(sizeof(pn), pn);
    cc_clear(sizeof(tail), tail);
    cc_clear(sizeof(pp), pp);
    cc_clear(sizeof(keep), keep);
    cc_clear(sizeof(t), t);
}

static void xts_decrypt(const void *ctx, const void *tweak, size_t nbytes, const void *in,
                        void *out)
{
    const struct ccxts_ctx *state = ctx;
    const uint8_t *src = in;
    uint8_t *dst = out;
    uint8_t t[XTS_BLOCK];
    uint8_t tn[XTS_BLOCK];
    uint8_t cn[XTS_BLOCK];
    uint8_t tail[XTS_BLOCK];
    uint8_t pp[XTS_BLOCK];
    uint8_t keep[XTS_BLOCK];
    size_t full = nbytes / XTS_BLOCK;
    size_t rem = nbytes % XTS_BLOCK;
    size_t bulk;

    if (nbytes < XTS_BLOCK) {
        return;
    }

    ccaes_encrypt_block(&state->tweak_key, tweak, t);

    /* Same split as encrypt: the stealing step owns the last block when the
     * length is not a multiple of the block size. */
    bulk = rem == 0 ? full : full - 1;
    if (bulk != 0) {
        xts_xex_run(state, t, 1, src, dst, bulk);
    }
    if (rem == 0) {
        return;
    }

    /* Undo the stealing: decrypt the last full ciphertext block under the next
     * tweak to recover the tail and the stolen bytes, then rebuild the block
     * C = tail || stolen that the last plaintext block was encrypted into. */
    for (size_t i = 0; i < XTS_BLOCK; i++) {
        tn[i] = t[i];
        cn[i] = src[(full - 1) * XTS_BLOCK + i];
    }
    for (size_t i = 0; i < rem; i++) {
        tail[i] = src[full * XTS_BLOCK + i];
    }
    xts_mul_alpha(t);
    xts_xex(&state->data_key, t, 1, cn, pp);
    for (size_t i = 0; i < rem; i++) {
        keep[i] = pp[i];
    }
    for (size_t i = 0; i < rem; i++) {
        pp[i] = tail[i];
    }
    xts_xex(&state->data_key, tn, 1, pp, cn);
    for (size_t i = 0; i < XTS_BLOCK; i++) {
        dst[(full - 1) * XTS_BLOCK + i] = cn[i];
    }
    for (size_t i = 0; i < rem; i++) {
        dst[full * XTS_BLOCK + i] = keep[i];
    }

    cc_clear(sizeof(tn), tn);
    cc_clear(sizeof(cn), cn);
    cc_clear(sizeof(tail), tail);
    cc_clear(sizeof(pp), pp);
    cc_clear(sizeof(keep), keep);
    cc_clear(sizeof(t), t);
}

static const struct ccmode_xts ccaes_xts_encrypt = {
    .size = sizeof(struct ccxts_ctx),
    .block_size = CCAES_BLOCK_SIZE,
    .key_size = 32,
    .custom = 0,
    .init = xts_init,
    .set_tweak = xts_set_tweak,
    .xts = xts_encrypt,
};

static const struct ccmode_xts ccaes_xts_decrypt = {
    .size = sizeof(struct ccxts_ctx),
    .block_size = CCAES_BLOCK_SIZE,
    .key_size = 32,
    .custom = 0,
    .init = xts_init,
    .set_tweak = xts_set_tweak,
    .xts = xts_decrypt,
};

const struct ccmode_xts *ccaes_xts_encrypt_mode(void)
{
    return &ccaes_xts_encrypt;
}

const struct ccmode_xts *ccaes_xts_decrypt_mode(void)
{
    return &ccaes_xts_decrypt;
}
