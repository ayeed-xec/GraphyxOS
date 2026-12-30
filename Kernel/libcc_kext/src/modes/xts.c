/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-XTS as specified by IEEE 1619-2007. The tweak is the AES encryption of
 * the data unit number under the second key; every block uses the next power
 * of x in GF(2^128), and the final short block steals ciphertext from the
 * block before it.
 */

#include <corecrypto/ccpad.h>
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

static int xts_init(const struct ccmode_xts *mode, void *ctx, size_t key_len, const void *data_key,
                    const void *tweak_key)
{
    struct ccxts_ctx *state = ctx;
    int rc;

    (void)mode;
    rc = ccaes_mode_key(&state->data_key, key_len, data_key);
    if (rc == 0) {
        rc = ccaes_mode_key(&state->tweak_key, key_len, tweak_key);
    }
    /* Reported with both schedules in place: see <corecrypto/ccxts.h>. */
    if (rc == 0 && cc_cmp_safe(key_len, data_key, tweak_key) == 0) {
        rc = CCERR_PARAMETER;
    }
    return rc;
}

static int xts_set_tweak(const void *ctx, void *tweak, const void *iv)
{
    static const uint8_t zero[XTS_BLOCK];
    const struct ccxts_ctx *state = ctx;

    ccaes_encrypt_block(&state->tweak_key, iv != NULL ? iv : zero, tweak);
    return 0;
}

static void xts_encrypt(const void *ctx, void *tweak, size_t nblocks, const void *in, void *out)
{
    if (nblocks != 0) {
        xts_xex_run(ctx, tweak, 0, in, out, nblocks);
    }
}

static void xts_decrypt(const void *ctx, void *tweak, size_t nblocks, const void *in, void *out)
{
    if (nblocks != 0) {
        xts_xex_run(ctx, tweak, 1, in, out, nblocks);
    }
}

/* The two calls below return nothing, so one that cannot run writes nothing. */
static int xts_unit_ok(const struct ccmode_xts *mode, const void *ctx, const void *tweak,
                       size_t nbytes, const void *in, const void *out)
{
    return mode != NULL && mode->xts != NULL && ctx != NULL && tweak != NULL && in != NULL &&
           out != NULL && nbytes >= XTS_BLOCK;
}

/*
 * Ciphertext stealing. Of a data unit of m whole blocks and a tail of `rem`
 * bytes, all m go through XEX; the tail's ciphertext is the head of the last
 * one, and the block in its place is the encryption, under the next tweak, of
 * the tail followed by the rest of it. The tail is read before anything is
 * written over it, so `in == out` is safe.
 */
void ccpad_xts_encrypt(const struct ccmode_xts *mode, const void *ctx, void *tweak, size_t nbytes,
                       const void *in, void *out)
{
    const size_t whole = nbytes / XTS_BLOCK;
    const size_t rem = nbytes % XTS_BLOCK;
    const uint8_t *src = in;
    uint8_t *dst = out;
    uint8_t block[XTS_BLOCK];

    if (!xts_unit_ok(mode, ctx, tweak, nbytes, in, out)) {
        return;
    }
    mode->xts(ctx, tweak, whole, src, dst);
    if (rem == 0) {
        return;
    }
    src += whole * XTS_BLOCK;
    dst += whole * XTS_BLOCK;
    cc_memcpy(block, src, rem);
    cc_memcpy(block + rem, dst - XTS_BLOCK + rem, XTS_BLOCK - rem);
    cc_memcpy(dst, dst - XTS_BLOCK, rem);
    mode->xts(ctx, tweak, 1, block, dst - XTS_BLOCK);
    cc_clear(sizeof(block), block);
}

/* The last whole block was encrypted under the tweak after the one it stands
 * at, so the two tweaks are used in the opposite order. */
void ccpad_xts_decrypt(const struct ccmode_xts *mode, const void *ctx, void *tweak, size_t nbytes,
                       const void *in, void *out)
{
    const size_t whole = nbytes / XTS_BLOCK;
    const size_t rem = nbytes % XTS_BLOCK;
    const uint8_t *src = in;
    uint8_t *dst = out;
    uint8_t next[XTS_BLOCK];
    uint8_t last[XTS_BLOCK];
    uint8_t block[XTS_BLOCK];

    if (!xts_unit_ok(mode, ctx, tweak, nbytes, in, out)) {
        return;
    }
    if (rem == 0) {
        mode->xts(ctx, tweak, whole, src, dst);
        return;
    }
    mode->xts(ctx, tweak, whole - 1, src, dst);
    src += (whole - 1) * XTS_BLOCK;
    dst += (whole - 1) * XTS_BLOCK;

    cc_memcpy(next, tweak, sizeof(next));
    xts_mul_alpha(next);
    mode->xts(ctx, next, 1, src, last);
    cc_memcpy(block, src + XTS_BLOCK, rem);
    cc_memcpy(block + rem, last + rem, XTS_BLOCK - rem);
    mode->xts(ctx, tweak, 1, block, dst);
    cc_memcpy(dst + XTS_BLOCK, last, rem);

    cc_clear(sizeof(next), next);
    cc_clear(sizeof(last), last);
    cc_clear(sizeof(block), block);
}

static const struct ccmode_xts ccaes_xts_encrypt = {
    .size = sizeof(struct ccxts_ctx),
    .block_size = XTS_BLOCK,
    .tweak_size = XTS_BLOCK,
    .key_size = CCAES_KEY_SIZE_256,
    .init = xts_init,
    .set_tweak = xts_set_tweak,
    .xts = xts_encrypt,
};

static const struct ccmode_xts ccaes_xts_decrypt = {
    .size = sizeof(struct ccxts_ctx),
    .block_size = XTS_BLOCK,
    .tweak_size = XTS_BLOCK,
    .key_size = CCAES_KEY_SIZE_256,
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
