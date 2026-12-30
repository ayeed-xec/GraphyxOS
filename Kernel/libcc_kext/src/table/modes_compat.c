/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Table-facing mode accessors that were not in the frozen headers.
 *
 * DES and Triple DES ECB/CBC are thin `ccmode_*` shims over ccdes.c. The two
 * GCM helpers are composed from the mode's own init and set_iv entry points,
 * so the GCM implementation stays in gcm.c. Nothing here allocates; every mode
 * is a static object and every context is caller-owned.
 */

#include <corecrypto/ccaes.h>
#include <corecrypto/ccdes.h>
#include <corecrypto/ccgcm.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccmode_compat.h>

/* --- DES ------------------------------------------------------------- */

static int des_ecb_init(const struct ccmode_ecb *mode, void *ctx, size_t key_len, const void *key)
{
    (void)mode;
    if (key_len != CCDES_KEY_SIZE) {
        return -1;
    }
    ccdes_init((struct ccdes_key *)ctx, key_len, key);
    return 0;
}

static int tdes_ecb_init(const struct ccmode_ecb *mode, void *ctx, size_t key_len, const void *key)
{
    (void)mode;
    if (key_len != CCDES3_KEY_SIZE) {
        return -1;
    }
    ccdes_init((struct ccdes_key *)ctx, key_len, key);
    return 0;
}

static int des_ecb_crypt(const void *ctx, size_t nblocks, const void *in, void *out)
{
    const struct ccdes_key *key = (const struct ccdes_key *)ctx;
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    size_t i;

    for (i = 0; i < nblocks; i++) {
        ccdes_ecb_encrypt(key, src + i * CCDES_BLOCK_SIZE, dst + i * CCDES_BLOCK_SIZE);
    }
    return 0;
}

static int des_ecb_decrypt(const void *ctx, size_t nblocks, const void *in, void *out)
{
    const struct ccdes_key *key = (const struct ccdes_key *)ctx;
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    size_t i;

    for (i = 0; i < nblocks; i++) {
        ccdes_ecb_decrypt(key, src + i * CCDES_BLOCK_SIZE, dst + i * CCDES_BLOCK_SIZE);
    }
    return 0;
}

static int tdes_ecb_crypt(const void *ctx, size_t nblocks, const void *in, void *out)
{
    const struct ccdes_key *key = (const struct ccdes_key *)ctx;
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    size_t i;

    for (i = 0; i < nblocks; i++) {
        ccdes3_ecb_encrypt(key, src + i * CCDES_BLOCK_SIZE, dst + i * CCDES_BLOCK_SIZE);
    }
    return 0;
}

static int tdes_ecb_decrypt(const void *ctx, size_t nblocks, const void *in, void *out)
{
    const struct ccdes_key *key = (const struct ccdes_key *)ctx;
    const unsigned char *src = (const unsigned char *)in;
    unsigned char *dst = (unsigned char *)out;
    size_t i;

    for (i = 0; i < nblocks; i++) {
        ccdes3_ecb_decrypt(key, src + i * CCDES_BLOCK_SIZE, dst + i * CCDES_BLOCK_SIZE);
    }
    return 0;
}

static int des_cbc_init(const struct ccmode_cbc *mode, void *ctx, size_t key_len, const void *key)
{
    (void)mode;
    if (key_len != CCDES_KEY_SIZE) {
        return -1;
    }
    ccdes_init((struct ccdes_key *)ctx, key_len, key);
    return 0;
}

static int tdes_cbc_init(const struct ccmode_cbc *mode, void *ctx, size_t key_len, const void *key)
{
    (void)mode;
    if (key_len != CCDES3_KEY_SIZE) {
        return -1;
    }
    ccdes_init((struct ccdes_key *)ctx, key_len, key);
    return 0;
}

static int des_cbc_crypt(const void *ctx, void *iv, size_t nblocks, const void *in, void *out)
{
    ccdes_cbc_encrypt((const struct ccdes_key *)ctx, iv, nblocks, in, out);
    return 0;
}

static int des_cbc_decrypt(const void *ctx, void *iv, size_t nblocks, const void *in, void *out)
{
    ccdes_cbc_decrypt((const struct ccdes_key *)ctx, iv, nblocks, in, out);
    return 0;
}

static int tdes_cbc_crypt(const void *ctx, void *iv, size_t nblocks, const void *in, void *out)
{
    ccdes3_cbc_encrypt((const struct ccdes_key *)ctx, iv, nblocks, in, out);
    return 0;
}

static int tdes_cbc_decrypt(const void *ctx, void *iv, size_t nblocks, const void *in, void *out)
{
    ccdes3_cbc_decrypt((const struct ccdes_key *)ctx, iv, nblocks, in, out);
    return 0;
}

static const struct ccmode_ecb des_ecb_encrypt_mode = {
    .size = sizeof(struct ccdes_key),
    .block_size = CCDES_BLOCK_SIZE,
    .key_size = CCDES_KEY_SIZE,
    .init = des_ecb_init,
    .ecb = des_ecb_crypt,
};

static const struct ccmode_ecb des_ecb_decrypt_mode = {
    .size = sizeof(struct ccdes_key),
    .block_size = CCDES_BLOCK_SIZE,
    .key_size = CCDES_KEY_SIZE,
    .init = des_ecb_init,
    .ecb = des_ecb_decrypt,
};

static const struct ccmode_cbc des_cbc_encrypt_mode = {
    .size = sizeof(struct ccdes_key),
    .block_size = CCDES_BLOCK_SIZE,
    .key_size = CCDES_KEY_SIZE,
    .init = des_cbc_init,
    .cbc = des_cbc_crypt,
};

static const struct ccmode_cbc des_cbc_decrypt_mode = {
    .size = sizeof(struct ccdes_key),
    .block_size = CCDES_BLOCK_SIZE,
    .key_size = CCDES_KEY_SIZE,
    .init = des_cbc_init,
    .cbc = des_cbc_decrypt,
};

static const struct ccmode_ecb tdes_ecb_encrypt_mode = {
    .size = sizeof(struct ccdes_key),
    .block_size = CCDES_BLOCK_SIZE,
    .key_size = CCDES3_KEY_SIZE,
    .init = tdes_ecb_init,
    .ecb = tdes_ecb_crypt,
};

static const struct ccmode_ecb tdes_ecb_decrypt_mode = {
    .size = sizeof(struct ccdes_key),
    .block_size = CCDES_BLOCK_SIZE,
    .key_size = CCDES3_KEY_SIZE,
    .init = tdes_ecb_init,
    .ecb = tdes_ecb_decrypt,
};

static const struct ccmode_cbc tdes_cbc_encrypt_mode = {
    .size = sizeof(struct ccdes_key),
    .block_size = CCDES_BLOCK_SIZE,
    .key_size = CCDES3_KEY_SIZE,
    .init = tdes_cbc_init,
    .cbc = tdes_cbc_crypt,
};

static const struct ccmode_cbc tdes_cbc_decrypt_mode = {
    .size = sizeof(struct ccdes_key),
    .block_size = CCDES_BLOCK_SIZE,
    .key_size = CCDES3_KEY_SIZE,
    .init = tdes_cbc_init,
    .cbc = tdes_cbc_decrypt,
};

const struct ccmode_ecb *ccdes_ecb_encrypt_mode(void)
{
    return &des_ecb_encrypt_mode;
}

const struct ccmode_ecb *ccdes_ecb_decrypt_mode(void)
{
    return &des_ecb_decrypt_mode;
}

const struct ccmode_cbc *ccdes_cbc_encrypt_mode(void)
{
    return &des_cbc_encrypt_mode;
}

const struct ccmode_cbc *ccdes_cbc_decrypt_mode(void)
{
    return &des_cbc_decrypt_mode;
}

const struct ccmode_ecb *cctdes_ecb_encrypt_mode(void)
{
    return &tdes_ecb_encrypt_mode;
}

const struct ccmode_ecb *cctdes_ecb_decrypt_mode(void)
{
    return &tdes_ecb_decrypt_mode;
}

const struct ccmode_cbc *cctdes_cbc_encrypt_mode(void)
{
    return &tdes_cbc_encrypt_mode;
}

const struct ccmode_cbc *cctdes_cbc_decrypt_mode(void)
{
    return &tdes_cbc_decrypt_mode;
}

/* --- GCM helpers ----------------------------------------------------- */

/* Makes `iv` the last IV of the context's sequence. */
static void gcm_iv_remember(struct ccgcm_ctx *ctx, const unsigned char iv[CCGCM_IV_SIZE])
{
    memcpy(ctx->iv, iv, CCGCM_IV_SIZE);
    ctx->flags |= CCGCM_IV_COUNTS;
}

int ccgcm_init_with_iv(const struct ccmode_gcm *mode, void *ctx, size_t key_len, const void *key,
                       const void *iv)
{
    struct ccgcm_ctx *gcm = (struct ccgcm_ctx *)ctx;
    int rc;

    rc = mode->init(mode, ctx, key_len, key);
    if (rc != 0) {
        return rc;
    }
    rc = mode->set_iv(mode, ctx, CCGCM_IV_SIZE, iv);
    if (rc != 0) {
        return rc;
    }
    gcm_iv_remember(gcm, (const unsigned char *)iv);
    memcpy(gcm->iv_first, gcm->iv + CCGCM_IV_FIXED, sizeof(gcm->iv_first));
    return 0;
}

int ccgcm_inc_iv(const struct ccmode_gcm *mode, void *ctx, void *iv)
{
    struct ccgcm_ctx *gcm = (struct ccgcm_ctx *)ctx;
    unsigned char next[CCGCM_IV_SIZE];
    size_t i = CCGCM_IV_SIZE;
    int rc;

    /* Whatever happens below, the message under the last IV is over: a caller
     * that ignores a refusal must not go on encrypting with it. */
    gcm->flags &= ~CCGCM_IV_SET;
    if (!(gcm->flags & CCGCM_IV_COUNTS)) {
        return CCERR_PARAMETER;
    }

    memcpy(next, gcm->iv, sizeof(next));
    do {
        i--;
        next[i]++;
    } while (next[i] == 0 && i > CCGCM_IV_FIXED);
    if (memcmp(next + CCGCM_IV_FIXED, gcm->iv_first, sizeof(gcm->iv_first)) == 0) {
        return CCERR_PARAMETER; /* every value has been used under this key */
    }

    rc = mode->set_iv(mode, ctx, sizeof(next), next);
    if (rc != 0) {
        return rc;
    }
    gcm_iv_remember(gcm, next);
    memcpy(iv, next, sizeof(next));
    return 0;
}
