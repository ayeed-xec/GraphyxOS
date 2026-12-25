/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Table-facing mode accessors that were not in the frozen headers.
 *
 * DES and Triple DES ECB/CBC are thin `ccmode_*` shims over ccdes.c. The two
 * GCM helpers are composed from the mode's own setkey and set_iv entry points,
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

static int des_cbc_set_iv(const struct ccmode_cbc *mode, void *iv, const void *raw_iv)
{
    (void)mode;
    if (raw_iv == NULL) {
        return 0;
    }
    memcpy(iv, raw_iv, CCDES_BLOCK_SIZE);
    return 0;
}

static int des_cbc_crypt(const struct ccmode_cbc *mode, const void *ctx, const void *iv,
                         size_t nblocks, const void *in, void *out)
{
    (void)mode;
    ccdes_cbc_encrypt((const struct ccdes_key *)ctx, (void *)iv, nblocks, in, out);
    return 0;
}

static int des_cbc_decrypt(const struct ccmode_cbc *mode, const void *ctx, const void *iv,
                           size_t nblocks, const void *in, void *out)
{
    (void)mode;
    ccdes_cbc_decrypt((const struct ccdes_key *)ctx, (void *)iv, nblocks, in, out);
    return 0;
}

static int tdes_cbc_crypt(const struct ccmode_cbc *mode, const void *ctx, const void *iv,
                          size_t nblocks, const void *in, void *out)
{
    (void)mode;
    ccdes3_cbc_encrypt((const struct ccdes_key *)ctx, (void *)iv, nblocks, in, out);
    return 0;
}

static int tdes_cbc_decrypt(const struct ccmode_cbc *mode, const void *ctx, const void *iv,
                            size_t nblocks, const void *in, void *out)
{
    (void)mode;
    ccdes3_cbc_decrypt((const struct ccdes_key *)ctx, (void *)iv, nblocks, in, out);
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
    .set_iv = des_cbc_set_iv,
    .crypt = des_cbc_crypt,
};

static const struct ccmode_cbc des_cbc_decrypt_mode = {
    .size = sizeof(struct ccdes_key),
    .block_size = CCDES_BLOCK_SIZE,
    .key_size = CCDES_KEY_SIZE,
    .init = des_cbc_init,
    .set_iv = des_cbc_set_iv,
    .crypt = des_cbc_decrypt,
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
    .set_iv = des_cbc_set_iv,
    .crypt = tdes_cbc_crypt,
};

static const struct ccmode_cbc tdes_cbc_decrypt_mode = {
    .size = sizeof(struct ccdes_key),
    .block_size = CCDES_BLOCK_SIZE,
    .key_size = CCDES3_KEY_SIZE,
    .init = tdes_cbc_init,
    .set_iv = des_cbc_set_iv,
    .crypt = tdes_cbc_decrypt,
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

int ccgcm_init_with_iv(const struct ccmode_gcm *mode, void *ctx, size_t key_len, const void *key,
                       const void *iv)
{
    int rc;

    rc = mode->setkey(mode, ctx, key_len, key);
    if (rc != 0) {
        return rc;
    }
    return mode->set_iv(mode, ctx, CCGCM_IV_SIZE, iv);
}

int ccgcm_inc_iv(const struct ccmode_gcm *mode, void *ctx, void *iv)
{
    struct ccgcm_ctx *gcm = (struct ccgcm_ctx *)ctx;
    uint32_t v;

    if (!(gcm->flags & CCGCM_IV_SET)) {
        return -1;
    }

    v = (uint32_t)gcm->j0[12] << 24 | (uint32_t)gcm->j0[13] << 16 | (uint32_t)gcm->j0[14] << 8 |
        (uint32_t)gcm->j0[15];
    v++;
    gcm->j0[12] = (unsigned char)(v >> 24);
    gcm->j0[13] = (unsigned char)(v >> 16);
    gcm->j0[14] = (unsigned char)(v >> 8);
    gcm->j0[15] = (unsigned char)v;

    memcpy(gcm->counter, gcm->j0, CCAES_BLOCK_SIZE);
    gcm->counter_used = CCAES_BLOCK_SIZE;
    memcpy(iv, gcm->j0, CCAES_BLOCK_SIZE);
    (void)mode;
    return 0;
}
