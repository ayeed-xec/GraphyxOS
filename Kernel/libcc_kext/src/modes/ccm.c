/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-CCM as SP 800-38C defines it.
 *
 * CCM is CBC-MAC over B0 || A || P and counter-mode encryption under the
 * same key. B0 carries the flags (AAD present, tag size, L-1), the nonce and
 * the payload length in L bytes. A counter block A_i is flags | nonce | i, with
 * A_0 reserved for the tag mask and data starting at counter 1.
 *
 * Both lengths go into the MAC before the data does, so `set_iv` takes them and
 * the later steps are held to them: a message that turns out longer or shorter
 * ends without a tag.
 */

#include <corecrypto/ccccm.h>
#include <corecrypto/ccmem.h>

#include "aes_priv.h"
#include "block_modes.h"

#define BLOCK CCAES_BLOCK_SIZE
/* Bytes per pass of the two halves. The second one then finds the data in the
 * first level cache. */
#define CCM_PASS 4096

/* Where a message stands. The values are ones that a context nobody set up is
 * unlikely to hold. */
enum {
    CCM_NONE = 0,
    CCM_AAD = 0x43434d41,  /* taking associated data */
    CCM_TEXT = 0x43434d54, /* taking the payload */
};

/* CBC-MAC over any number of bytes; a partial block stays open in the chain. */
static void mac_bytes(const struct ccaes_key *key, ccccm_nonce *n, const uint8_t *p, size_t len)
{
    size_t whole;

    while (len > 0 && n->mac_used != 0) {
        n->mac[n->mac_used++] ^= *p++;
        len--;
        if (n->mac_used == BLOCK) {
            ccaes_encrypt_block(key, n->mac, n->mac);
            n->mac_used = 0;
        }
    }
    whole = len / BLOCK;
    if (whole != 0) {
        ccaes_cbcmac(key, n->mac, whole, p);
        p += whole * BLOCK;
        len -= whole * BLOCK;
    }
    for (; len > 0; len--) {
        n->mac[n->mac_used++] ^= *p++;
    }
}

/* Closes an open block with zero bytes, which are what the chain has there. */
static void mac_pad(const struct ccaes_key *key, ccccm_nonce *n)
{
    if (n->mac_used != 0) {
        ccaes_encrypt_block(key, n->mac, n->mac);
        n->mac_used = 0;
    }
}

/* The counter field is the last L bytes. It never overflows, because `set_iv`
 * bounds the payload by what L bytes can count, so adding in the last eight
 * bytes leaves the nonce alone. */
static void ctr_bytes(const struct ccaes_key *key, ccccm_nonce *n, const uint8_t *in, uint8_t *out,
                      size_t len)
{
    uint8_t ks[BLOCK_BATCH_BYTES];
    size_t most = 0;

    for (; len > 0 && n->keystream_used < BLOCK; len--) {
        *out++ = (uint8_t)(*in++ ^ n->keystream[n->keystream_used++]);
    }
    if (len >= BLOCK && ccaes_impl()->ctr_blocks != 0) {
        const size_t whole = len / BLOCK;
        const uint64_t low = (uint64_t)n->counter[12] << 24 | (uint64_t)n->counter[13] << 16 |
                             (uint64_t)n->counter[14] << 8 | (uint64_t)n->counter[15];

        if (low + (uint64_t)whole <= 0xffffffffULL) {
            ccaes_impl()->ctr_blocks(key, n->counter, whole, in, out);
            in += whole * BLOCK;
            out += whole * BLOCK;
            len -= whole * BLOCK;
        }
    }
    while (len >= BLOCK) {
        const size_t take = block_min(len / BLOCK, sizeof(ks) / BLOCK) * BLOCK;

        block_counters(BLOCK, n->counter, take / BLOCK, ks);
        ccaes_impl()->encrypt_blocks(key, take / BLOCK, ks, ks);
        block_xor(out, in, ks, take);
        most = most > take ? most : take;
        in += take;
        out += take;
        len -= take;
    }
    if (len > 0) {
        block_counters(BLOCK, n->counter, 1, n->keystream);
        ccaes_encrypt_block(key, n->keystream, n->keystream);
        for (n->keystream_used = 0; len > 0; len--) {
            *out++ = (uint8_t)(*in++ ^ n->keystream[n->keystream_used++]);
        }
    }
    if (most != 0) {
        cc_clear(most, ks);
    }
}

static int ccm_init(const struct ccmode_ccm *mode, struct ccccm_ctx *ctx, size_t key_len,
                    const void *key)
{
    (void)mode;
    return ccaes_mode_key(&ctx->key, key_len, key);
}

/* Big-endian `v` in the last `len` bytes before `end`. */
static void store_be(uint8_t *end, uint64_t v, size_t len)
{
    for (; len > 0; len--, v >>= 8) {
        *--end = (uint8_t)v;
    }
}

static int ccm_set_iv(const struct ccmode_ccm *mode, struct ccccm_ctx *ctx, ccccm_nonce *n,
                      size_t nonce_len, const void *nonce, size_t mac_size, size_t aad_len,
                      size_t data_len)
{
    const size_t l = 15 - nonce_len;
    uint8_t block[BLOCK] = {0};

    (void)mode;
    memset(n, 0, sizeof(*n));
    if (nonce == NULL || nonce_len < 7 || nonce_len > 13 || mac_size < 4 || mac_size > BLOCK ||
        (mac_size & 1) != 0 || (l < 8 && ((uint64_t)data_len >> (8 * l)) != 0)) {
        return CCERR_PARAMETER;
    }
    n->mac_size = mac_size;
    n->nonce_size = nonce_len;
    n->aad_left = aad_len;
    n->data_left = data_len;

    /* A_1, the first counter block of the payload (SP 800-38C A.3). */
    n->counter[0] = (uint8_t)(l - 1);
    memcpy(n->counter + 1, nonce, nonce_len);
    n->counter[BLOCK - 1] = 1;
    n->keystream_used = BLOCK;

    /* B_0 (A.2.1). */
    block[0] =
        (uint8_t)((aad_len != 0 ? 0x40u : 0u) | ((unsigned)(mac_size - 2) / 2) << 3 | (l - 1));
    memcpy(block + 1, nonce, nonce_len);
    store_be(block + BLOCK, data_len, l);
    mac_bytes(&ctx->key, n, block, BLOCK);

    /* The length of the associated data, in the shortest of three forms (A.2.2). */
    if (aad_len != 0) {
        size_t used = 2;

        if (aad_len < 0xff00u) {
            store_be(block + used, aad_len, 2);
        }
        else if ((uint64_t)aad_len >> 32 == 0) {
            used = 6;
            store_be(block + used, aad_len, 4);
            block[0] = 0xff;
            block[1] = 0xfe;
        }
        else {
            used = 10;
            store_be(block + used, aad_len, 8);
            block[0] = 0xff;
            block[1] = 0xff;
        }
        mac_bytes(&ctx->key, n, block, used);
    }
    n->state = CCM_AAD;
    return CCERR_OK;
}

static int ccm_cbcmac(const struct ccmode_ccm *mode, struct ccccm_ctx *ctx, ccccm_nonce *n,
                      size_t nbytes, const void *in)
{
    (void)mode;
    if (n->state != CCM_AAD || nbytes > n->aad_left) {
        n->state = CCM_NONE;
        return CCMODE_INVALID_CALL_SEQUENCE;
    }
    n->aad_left -= nbytes;
    mac_bytes(&ctx->key, n, (const uint8_t *)in, nbytes);
    return CCERR_OK;
}

/* From the associated data to the payload, once all of the first is there. */
static void ccm_begin_text(const struct ccaes_key *key, ccccm_nonce *n)
{
    if (n->state == CCM_AAD && n->aad_left == 0) {
        mac_pad(key, n);
        n->state = CCM_TEXT;
    }
}

/* The MAC covers the plaintext: what goes in on encryption, and what came out
 * on decryption. */
static int ccm_crypt(struct ccccm_ctx *ctx, ccccm_nonce *n, size_t nbytes, const void *in,
                     void *out, int decrypt)
{
    const uint8_t *src = (const uint8_t *)in;
    uint8_t *dst = (uint8_t *)out;

    ccm_begin_text(&ctx->key, n);
    if (n->state != CCM_TEXT || nbytes > n->data_left) {
        n->state = CCM_NONE;
        return CCMODE_INVALID_CALL_SEQUENCE;
    }
    n->data_left -= nbytes;
    while (nbytes > 0) {
        const size_t take = block_min(nbytes, CCM_PASS);

        if (!decrypt) {
            mac_bytes(&ctx->key, n, src, take);
        }
        ctr_bytes(&ctx->key, n, src, dst, take);
        if (decrypt) {
            mac_bytes(&ctx->key, n, dst, take);
        }
        src += take;
        dst += take;
        nbytes -= take;
    }
    return CCERR_OK;
}

static int ccm_encrypt_update(struct ccccm_ctx *ctx, ccccm_nonce *n, size_t nbytes, const void *in,
                              void *out)
{
    return ccm_crypt(ctx, n, nbytes, in, out, 0);
}

static int ccm_decrypt_update(struct ccccm_ctx *ctx, ccccm_nonce *n, size_t nbytes, const void *in,
                              void *out)
{
    return ccm_crypt(ctx, n, nbytes, in, out, 1);
}

static int ccm_finalize(struct ccccm_ctx *ctx, ccccm_nonce *n, void *mac)
{
    const size_t mac_size = n->mac_size;
    int rc = CCERR_OK;

    ccm_begin_text(&ctx->key, n);
    if (n->state == CCM_TEXT && n->data_left == 0) {
        mac_pad(&ctx->key, n);
        /* A_0 masks the tag. */
        memset(n->counter + 1 + n->nonce_size, 0, BLOCK - 1 - n->nonce_size);
        ccaes_encrypt_block(&ctx->key, n->counter, n->keystream);
        block_xor((uint8_t *)mac, n->mac, n->keystream, mac_size);
    }
    else {
        rc = CCMODE_INVALID_CALL_SEQUENCE;
    }
    cc_clear(sizeof(*n), n);
    if (rc == CCERR_OK) {
        n->mac_size = mac_size;
    }
    return rc;
}

static const struct ccmode_ccm ccm_encrypt_mode = {
    .size = sizeof(struct ccccm_ctx),
    .block_size = 1,
    .key_size = CCAES_KEY_SIZE_256,
    .init = ccm_init,
    .set_iv = ccm_set_iv,
    .cbcmac = ccm_cbcmac,
    .ccm = ccm_encrypt_update,
    .finalize = ccm_finalize,
};

static const struct ccmode_ccm ccm_decrypt_mode = {
    .size = sizeof(struct ccccm_ctx),
    .block_size = 1,
    .key_size = CCAES_KEY_SIZE_256,
    .init = ccm_init,
    .set_iv = ccm_set_iv,
    .cbcmac = ccm_cbcmac,
    .ccm = ccm_decrypt_update,
    .finalize = ccm_finalize,
};

const struct ccmode_ccm *ccaes_ccm_encrypt_mode(void)
{
    return &ccm_encrypt_mode;
}

const struct ccmode_ccm *ccaes_ccm_decrypt_mode(void)
{
    return &ccm_decrypt_mode;
}

/* One message through the steps above, up to the computed tag. */
static int ccm_run(const struct ccmode_ccm *mode, size_t key_len, const void *key,
                   const void *nonce, size_t nonce_len, const void *aad, size_t aad_len,
                   const void *in, size_t nbytes, void *out, size_t tag_len, uint8_t tag[BLOCK])
{
    struct ccccm_ctx ctx;
    ccccm_nonce n;
    int rc = -1;

    if (key == NULL || (nbytes != 0 && (in == NULL || out == NULL)) ||
        (aad_len != 0 && aad == NULL) || mode->init(mode, &ctx, key_len, key) != 0) {
        return -1;
    }
    if (mode->set_iv(mode, &ctx, &n, nonce_len, nonce, tag_len, aad_len, nbytes) == 0 &&
        mode->cbcmac(mode, &ctx, &n, aad_len, aad) == 0 &&
        mode->ccm(&ctx, &n, nbytes, in, out) == 0 && mode->finalize(&ctx, &n, tag) == 0) {
        rc = 0;
    }
    cc_clear(sizeof(ctx), &ctx);
    return rc;
}

int ccm_encrypt(size_t key_len, const void *key, const void *nonce, size_t nonce_len,
                const void *aad, size_t aad_len, const void *in, size_t nbytes, void *out,
                size_t tag_len)
{
    uint8_t tag[BLOCK];

    if (ccm_run(&ccm_encrypt_mode, key_len, key, nonce, nonce_len, aad, aad_len, in, nbytes, out,
                tag_len, tag) != 0) {
        return -1;
    }
    memcpy((uint8_t *)out + nbytes, tag, tag_len);
    return 0;
}

int ccm_decrypt(size_t key_len, const void *key, const void *nonce, size_t nonce_len,
                const void *aad, size_t aad_len, const void *in, size_t nbytes, void *out,
                size_t tag_len)
{
    uint8_t tag[BLOCK];
    int rc = 0;

    if (ccm_run(&ccm_decrypt_mode, key_len, key, nonce, nonce_len, aad, aad_len, in, nbytes, out,
                tag_len, tag) != 0) {
        return -1;
    }
    if (cc_cmp_safe(tag_len, (const uint8_t *)in + nbytes, tag) != 0) {
        if (nbytes != 0) {
            cc_clear(nbytes, out);
        }
        rc = -1;
    }
    cc_clear(sizeof(tag), tag);
    return rc;
}
