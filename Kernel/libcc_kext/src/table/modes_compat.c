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
    struct ccgcm_ctx *gcm = (struct ccgcm_ctx *)ctx;
    int rc;

    rc = mode->setkey(mode, ctx, key_len, key);
    if (rc != 0) {
        return rc;
    }
    rc = mode->set_iv(mode, ctx, CCGCM_IV_SIZE, iv);
    if (rc != 0) {
        return rc;
    }
    memcpy(gcm->next_iv, iv, CCGCM_IV_SIZE);
    gcm->flags |= CCGCM_NEXT_IV_SET;
    return 0;
}

/* SP 800-38D 8.2.1: the IV is a 32-bit fixed field, ESP's salt, and a 64-bit
 * invocation field. The IV of init_with_iv may have served a message, so the
 * field is incremented before it is used. */
int ccgcm_inc_iv(const struct ccmode_gcm *mode, void *ctx, void *iv)
{
    struct ccgcm_ctx *gcm = (struct ccgcm_ctx *)ctx;
    int rc;

    if (!(gcm->flags & CCGCM_NEXT_IV_SET)) {
        return -1;
    }
    for (size_t i = CCGCM_IV_SIZE; i-- > CCGCM_IV_SIZE - 8;) {
        gcm->next_iv[i]++;
        if (gcm->next_iv[i] != 0) {
            break;
        }
    }
    rc = mode->set_iv(mode, ctx, CCGCM_IV_SIZE, gcm->next_iv);
    if (rc != 0) {
        return rc;
    }
    memcpy(iv, gcm->next_iv, CCGCM_IV_SIZE);
    return 0;
}
