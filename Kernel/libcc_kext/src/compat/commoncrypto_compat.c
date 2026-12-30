/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The small corecrypto entry points the published CommonCrypto sources call
 * (Docs/spec/commoncrypto.md). Every algorithm here is defined by a public
 * document named at the function; nothing is taken from Apple's corecrypto.
 */

#include <string.h>

#include <corecrypto/cc.h>
#include <corecrypto/cc_priv.h>
#include <corecrypto/ccchacha20poly1305_priv.h>
#include <corecrypto/cccmac.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccnistkdf.h>
#include <corecrypto/ccpad.h>
#include <corecrypto/ccpbkdf2.h>
#include <corecrypto/ccrc4.h>
#include <corecrypto/ccwrap_priv.h>

static void be32(unsigned char out[4], uint32_t value)
{
    out[0] = (unsigned char)(value >> 24);
    out[1] = (unsigned char)(value >> 16);
    out[2] = (unsigned char)(value >> 8);
    out[3] = (unsigned char)value;
}

/* RFC 8018 section 5.2 (PKCS #5 v2.1). CommonCrypto calls this name. */
int ccpbkdf2_hmac(const struct ccdigest_info *di, size_t password_len, const void *password,
                  size_t salt_len, const void *salt, unsigned rounds, size_t dk_len, void *dk)
{
    return ccpbkdf2(di, password_len, password, salt_len, salt, rounds, dk_len, dk);
}

/*
 * NIST SP 800-108 section 5.1 counter mode with fixed input data as the
 * published CommonCrypto answers define it:
 *   K(i) = HMAC(K, [i]_4 || fixed_input), with no [L]_2 appended.
 * CommonKeyDerivationSPI builds the fixed input (`label || 0x00 || context`).
 */
int ccnistkdf_ctr_hmac_fixed(const struct ccdigest_info *hmac_di, size_t prf_key_nbytes,
                             const void *prf_key, size_t fixed_nbytes, const void *fixed,
                             size_t key_nbytes, void *key)
{
    unsigned char *out = (unsigned char *)key;
    unsigned char header[4];
    unsigned char block[CCK_MAX_DIGEST_OUTPUT];
    size_t filled = 0;
    uint32_t index = 1;

    if (hmac_di == NULL || key == NULL || (prf_key == NULL && prf_key_nbytes != 0) ||
        (fixed == NULL && fixed_nbytes != 0)) {
        return -1;
    }
    if (key_nbytes == 0) {
        return 0;
    }
    if ((uint64_t)key_nbytes > (uint64_t)0xffffffffu * (uint64_t)hmac_di->output_size) {
        return -1;
    }

    while (filled < key_nbytes) {
        cchmac_ctx_decl(hmac_di->state_size, hmac_di->block_size, hctx);
        size_t take = key_nbytes - filled;

        be32(header, index++);
        cchmac_init(hmac_di, hctx, prf_key_nbytes, prf_key);
        cchmac_update(hmac_di, hctx, sizeof(header), header);
        if (fixed_nbytes != 0) {
            cchmac_update(hmac_di, hctx, fixed_nbytes, fixed);
        }
        cchmac_final(hmac_di, hctx, block);
        if (take > hmac_di->output_size) {
            take = hmac_di->output_size;
        }
        memcpy(out + filled, block, take);
        filled += take;
        cc_clear(sizeof(block), block);
    }
    return 0;
}

/* NIST SP 800-38B / RFC 4493 one-shot AES-CMAC, CommonCMAC.c's name. */
int cccmac_one_shot_generate(const struct ccmode_cbc *cbc, size_t key_len, const void *key,
                             size_t len, const void *data, size_t tag_len, void *tag)
{
    if (cbc == NULL || key == NULL || tag == NULL || tag_len != CCCMAC_TAG_SIZE) {
        return -1;
    }
    return cccmac_one_shot(key_len, key, len, data, tag);
}

/*
 * RFC 8439 section 2.8. The one-shot helper already returns the computed tag
 * even in decrypt mode; the received tag is compared here so a failed check
 * never leaves plaintext behind.
 */
const struct ccchacha20poly1305_info *ccchacha20poly1305_info(void)
{
    static const struct ccchacha20poly1305_info info = {
        NULL,
        NULL,
        CCCHACHA20POLY1305_KEY_SIZE,
        CCCHACHA20POLY1305_NONCE_SIZE,
        CCCHACHA20POLY1305_TAG_SIZE,
    };

    return &info;
}

int ccchacha20poly1305_encrypt_oneshot(const struct ccchacha20poly1305_info *info, const void *key,
                                       const void *iv, size_t aad_len, const void *aad,
                                       size_t nbytes, const void *in, void *out, void *tag)
{
    const struct ccmode_chacha20poly1305 *mode =
        info != NULL && info->encrypt != NULL ? info->encrypt : ccchacha20poly1305_encrypt_mode();

    if (key == NULL || iv == NULL || tag == NULL || (aad_len != 0 && aad == NULL) ||
        (nbytes != 0 && (in == NULL || out == NULL))) {
        return CCERR_PARAMETER;
    }
    if (ccchacha20poly1305_one_shot(mode, key, CCCHACHA20POLY1305_KEY_SIZE, iv, aad, aad_len, in,
                                    nbytes, out, tag, CCPOLY1305_TAG_SIZE) != 0) {
        return CCERR_PARAMETER;
    }
    return CCERR_OK;
}

int ccchacha20poly1305_decrypt_oneshot(const struct ccchacha20poly1305_info *info, const void *key,
                                       const void *iv, size_t aad_len, const void *aad,
                                       size_t nbytes, const void *in, void *out, const void *tag)
{
    const struct ccmode_chacha20poly1305 *mode =
        info != NULL && info->decrypt != NULL ? info->decrypt : ccchacha20poly1305_decrypt_mode();
    unsigned char expected[CCPOLY1305_TAG_SIZE];
    int rc;

    if (key == NULL || iv == NULL || tag == NULL || (aad_len != 0 && aad == NULL) ||
        (nbytes != 0 && (in == NULL || out == NULL))) {
        return CCERR_PARAMETER;
    }
    rc = ccchacha20poly1305_one_shot(mode, key, CCCHACHA20POLY1305_KEY_SIZE, iv, aad, aad_len, in,
                                     nbytes, out, expected, sizeof(expected));
    if (rc == 0 && cc_cmp_safe(sizeof(expected), expected, tag) != 0) {
        if (nbytes != 0) {
            cc_clear(nbytes, out);
        }
        rc = CCERR_INTEGRITY;
    }
    else if (rc == 0) {
        rc = CCERR_OK;
    }
    else {
        rc = CCERR_PARAMETER;
    }
    cc_clear(sizeof(expected), expected);
    return rc;
}

/* RFC 3394 section 2.2: 64-bit A followed by n 64-bit register blocks. */
int ccwrap_auth_encrypt_withiv(const struct ccmode_ecb *mode, const void *ctx, size_t raw_key_len,
                               const void *raw_key, size_t *wrapped_key_len, void *wrapped_key,
                               const uint8_t *iv)
{
    unsigned char a[8];
    unsigned char block[16];
    unsigned char out[16];
    unsigned char *r;
    size_t n;
    int rc = 0;

    if (mode == NULL || mode->ecb == NULL || ctx == NULL || raw_key == NULL ||
        wrapped_key_len == NULL || wrapped_key == NULL || iv == NULL) {
        return CCERR_PARAMETER;
    }
    if (raw_key_len < 16 || (raw_key_len % CCWRAP_SEMIBLOCK) != 0 ||
        *wrapped_key_len < raw_key_len + CCWRAP_SEMIBLOCK) {
        return CCERR_PARAMETER;
    }
    n = raw_key_len / CCWRAP_SEMIBLOCK;
    r = (unsigned char *)wrapped_key + CCWRAP_SEMIBLOCK;
    memmove(r, raw_key, raw_key_len);
    memcpy(a, iv, sizeof(a));

    for (size_t j = 0; j < 6; j++) {
        for (size_t i = 0; i < n; i++) {
            uint64_t t = (uint64_t)n * (uint64_t)j + (uint64_t)i + 1;
            uint64_t av;
            memcpy(block, a, 8);
            memcpy(block + 8, r + i * 8, 8);
            if (mode->ecb(ctx, 1, block, out) != 0) {
                rc = CCERR_PARAMETER;
                goto fail;
            }
            av = 0;
            for (size_t k = 0; k < 8; k++) {
                av = (av << 8) | out[k];
            }
            av ^= t;
            for (size_t k = 0; k < 8; k++) {
                a[7 - k] = (unsigned char)(av >> (8 * k));
            }
            memcpy(r + i * 8, out + 8, 8);
        }
    }
    memcpy(wrapped_key, a, 8);
    *wrapped_key_len = raw_key_len + CCWRAP_SEMIBLOCK;
    cc_clear(sizeof(block), block);
    cc_clear(sizeof(out), out);
    return CCERR_OK;

fail:
    cc_clear(*wrapped_key_len, wrapped_key);
    *wrapped_key_len = 0;
    cc_clear(sizeof(block), block);
    cc_clear(sizeof(out), out);
    return rc;
}

int ccwrap_auth_decrypt_withiv(const struct ccmode_ecb *mode, const void *ctx,
                               size_t wrapped_key_len, const void *wrapped_key, size_t *raw_key_len,
                               void *raw_key, const uint8_t *iv)
{
    const unsigned char *w = (const unsigned char *)wrapped_key;
    unsigned char a[8];
    unsigned char block[16];
    unsigned char out[16];
    unsigned char *r;
    size_t n;
    size_t out_len;
    int rc = CCERR_INTEGRITY;

    if (mode == NULL || mode->ecb == NULL || ctx == NULL || wrapped_key == NULL ||
        raw_key_len == NULL || raw_key == NULL || iv == NULL) {
        return CCERR_PARAMETER;
    }
    if (wrapped_key_len < 24 || (wrapped_key_len % CCWRAP_SEMIBLOCK) != 0) {
        return CCERR_PARAMETER;
    }
    out_len = wrapped_key_len - CCWRAP_SEMIBLOCK;
    if (*raw_key_len < out_len) {
        return CCERR_PARAMETER;
    }
    n = out_len / CCWRAP_SEMIBLOCK;
    memcpy(a, w, 8);
    r = (unsigned char *)raw_key;
    memmove(r, w + 8, out_len);

    for (size_t j = 6; j-- > 0;) {
        for (size_t i = n; i-- > 0;) {
            uint64_t t = (uint64_t)n * (uint64_t)j + (uint64_t)i + 1;
            uint64_t av = 0;
            for (size_t k = 0; k < 8; k++) {
                av |= (uint64_t)a[k] << (56 - 8 * k);
            }
            av ^= t;
            for (size_t k = 0; k < 8; k++) {
                block[k] = (unsigned char)(av >> (56 - 8 * k));
            }
            memcpy(block + 8, r + i * 8, 8);
            if (mode->ecb(ctx, 1, block, out) != 0) {
                rc = CCERR_PARAMETER;
                goto fail;
            }
            memcpy(a, out, 8);
            memcpy(r + i * 8, out + 8, 8);
        }
    }
    if (cc_cmp_safe(8, a, iv) != 0) {
        rc = CCERR_INTEGRITY;
        goto fail;
    }
    *raw_key_len = out_len;
    cc_clear(sizeof(block), block);
    cc_clear(sizeof(out), out);
    return CCERR_OK;

fail:
    cc_clear(out_len, raw_key);
    *raw_key_len = 0;
    cc_clear(sizeof(block), block);
    cc_clear(sizeof(out), out);
    return rc;
}

/*
 * RFC 5652 section 6.3 (PKCS #7 padding). On decrypt the caller passes the
 * whole ciphertext; the pad scan reads every byte of the final block and
 * returns the pad value, 0 when the padding is malformed.
 */
static size_t pkcs7_pad_len(const unsigned char *p, size_t block_size)
{
    size_t pad = p[block_size - 1];
    uint8_t valid = (uint8_t)((pad != 0) & (pad <= block_size));
    uint8_t bad = (uint8_t)!valid;

    for (size_t i = 0; i < block_size; i++) {
        size_t remaining = block_size - i;
        uint8_t in_pad = (uint8_t)((remaining <= pad) & valid);
        bad |= in_pad & (uint8_t)(p[i] ^ (unsigned char)pad);
    }
    if (bad != 0) {
        return 0;
    }
    return pad;
}

/*
 * The CBC callback updates the IV buffer in place for the kernel's streaming
 * updates. These entry points take `const void *iv`, so give the callback a
 * private copy and leave the caller's IV alone.
 */
#define CCPAD_CBC_IV_MAX 16

/*
 * RFC 5652 section 6.3: a message of n bytes pads to the next multiple of the
 * block size with `pad` bytes of value `pad`, where pad is 1..block_size, so a
 * multiple of the block size pads with one full block. The caller (the
 * ccpkcs7_*_pad callbacks in corecryptoSymmetricBridge.c) passes the unpadded
 * remainder, 0 to block_size - 1 bytes, and expects one full block out; this
 * encrypts the complete blocks, then builds and encrypts the padded final
 * block. The copy of the final block is wiped.
 */
void ccpad_pkcs7_encrypt(const struct ccmode_cbc *mode, void *ctx, const void *iv, size_t nbytes,
                         const void *in, void *out)
{
    unsigned char chain[CCPAD_CBC_IV_MAX];
    unsigned char last[CCPAD_CBC_IV_MAX];
    size_t bs;
    size_t full;
    size_t rem;
    unsigned char pad;

    if (mode == NULL || mode->crypt == NULL || mode->block_size == 0 ||
        mode->block_size > sizeof(chain) || ctx == NULL || iv == NULL || in == NULL ||
        out == NULL) {
        return;
    }
    bs = mode->block_size;
    full = (nbytes / bs) * bs;
    rem = nbytes - full;
    pad = (unsigned char)(bs - rem);

    memcpy(chain, iv, bs);
    if (full != 0) {
        (void)mode->crypt(mode, ctx, chain, full / bs, in, out);
    }
    memcpy(last, (const unsigned char *)in + full, rem);
    memset(last + rem, pad, bs - rem);
    (void)mode->crypt(mode, ctx, chain, 1, last, (unsigned char *)out + full);
    cc_clear(sizeof(chain), chain);
    cc_clear(sizeof(last), last);
}

size_t ccpad_pkcs7_decrypt(const struct ccmode_cbc *mode, void *ctx, const void *iv, size_t nbytes,
                           const void *in, void *out)
{
    unsigned char chain[CCPAD_CBC_IV_MAX];
    size_t pad;

    if (mode == NULL || mode->crypt == NULL || mode->block_size == 0 ||
        mode->block_size > sizeof(chain) || ctx == NULL || iv == NULL || in == NULL ||
        out == NULL || nbytes < mode->block_size || (nbytes % mode->block_size) != 0) {
        return 0;
    }
    memcpy(chain, iv, mode->block_size);
    if (mode->crypt(mode, ctx, chain, nbytes / mode->block_size, in, out) != 0) {
        cc_clear(sizeof(chain), chain);
        cc_clear(nbytes, out);
        return 0;
    }
    cc_clear(sizeof(chain), chain);
    /* Validate only the final block, as PKCS #7 specifies. */
    pad = pkcs7_pad_len((const unsigned char *)out + nbytes - mode->block_size, mode->block_size);
    if (pad == 0) {
        cc_clear(nbytes, out);
        return 0;
    }
    return nbytes - pad;
}

/*
 * ECB form of ccpad_pkcs7_encrypt: same padding, no IV.
 */
void ccpad_pkcs7_ecb_encrypt(const struct ccmode_ecb *mode, void *ctx, size_t nbytes,
                             const void *in, void *out)
{
    unsigned char last[CCPAD_CBC_IV_MAX];
    size_t bs;
    size_t full;
    size_t rem;
    unsigned char pad;

    if (mode == NULL || mode->ecb == NULL || mode->block_size == 0 ||
        mode->block_size > sizeof(last) || ctx == NULL || in == NULL || out == NULL) {
        return;
    }
    bs = mode->block_size;
    full = (nbytes / bs) * bs;
    rem = nbytes - full;
    pad = (unsigned char)(bs - rem);

    if (full != 0) {
        (void)mode->ecb(ctx, full / bs, in, out);
    }
    memcpy(last, (const unsigned char *)in + full, rem);
    memset(last + rem, pad, bs - rem);
    (void)mode->ecb(ctx, 1, last, (unsigned char *)out + full);
    cc_clear(sizeof(last), last);
}

size_t ccpad_pkcs7_ecb_decrypt(const struct ccmode_ecb *mode, void *ctx, size_t nbytes,
                               const void *in, void *out)
{
    size_t pad;

    if (mode == NULL || mode->ecb == NULL || mode->block_size == 0 || ctx == NULL || in == NULL ||
        out == NULL || nbytes < mode->block_size || (nbytes % mode->block_size) != 0) {
        return 0;
    }
    if (mode->ecb(ctx, nbytes / mode->block_size, in, out) != 0) {
        cc_clear(nbytes, out);
        return 0;
    }
    pad = pkcs7_pad_len((const unsigned char *)out + nbytes - mode->block_size, mode->block_size);
    if (pad == 0) {
        cc_clear(nbytes, out);
        return 0;
    }
    return nbytes - pad;
}

/* IEEE 1619-2007 section 5; the existing XTS context already does CTS. */
void ccpad_xts_encrypt(const struct ccmode_xts *mode, void *ctx, const void *tweak, size_t nbytes,
                       const void *in, void *out)
{
    if (mode != NULL && mode->xts != NULL && ctx != NULL && tweak != NULL && in != NULL &&
        out != NULL && nbytes >= mode->block_size) {
        mode->xts(ctx, tweak, nbytes, in, out);
    }
}

void ccpad_xts_decrypt(const struct ccmode_xts *mode, void *ctx, const void *tweak, size_t nbytes,
                       const void *in, void *out)
{
    if (mode != NULL && mode->xts != NULL && ctx != NULL && tweak != NULL && in != NULL &&
        out != NULL && nbytes >= mode->block_size) {
        mode->xts(ctx, tweak, nbytes, in, out);
    }
}

/* RFC 6229 RC4 through the caller's info-less two-function descriptor. */
static int rc4_eay_init(ccrc4_ctx *ctx, size_t key_len, const void *key)
{
    const struct ccrc4_info *info = ccrc4();

    if (info == NULL || ctx == NULL || key == NULL) {
        return -1;
    }
    return info->init(info, ctx, key_len, key);
}

static void rc4_eay_crypt(ccrc4_ctx *ctx, size_t nbytes, const void *in, void *out)
{
    const struct ccrc4_info *info = ccrc4();

    if (info != NULL && ctx != NULL && (nbytes == 0 || (in != NULL && out != NULL))) {
        info->crypt(info, ctx, nbytes, in, out);
    }
}

const struct ccrc4_eay_info ccrc4_eay = {
    sizeof(struct ccrc4_ctx),
    rc4_eay_init,
    rc4_eay_crypt,
};
