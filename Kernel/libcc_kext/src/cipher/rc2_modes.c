/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RC2 (RFC 2268) in the NIST SP 800-38A modes. The cipher looks its S-boxes up by secret
 * bytes, as its specification describes it, so no mode over it is constant
 * time; it is here for data that already exists.
 */

#include <corecrypto/ccrc2.h>

#include "../modes/block_modes.h"

/* RFC 2268 section 2: one byte up to 128. */
#define RC2_KEY_MAX 128

/* The effective key length is the whole key, and at most the 1024 bits the RFC
 * defines, which 128 bytes reach exactly. */
static int rc2_init(void *key, size_t key_len, const void *raw)
{
    if (key_len == 0 || key_len > RC2_KEY_MAX) {
        return CCERR_PARAMETER;
    }
    ccrc2_init((struct ccrc2_key *)key, key_len, raw, key_len * 8);
    return CCERR_OK;
}

static void rc2_encrypt(const void *key, size_t nblocks, const uint8_t *in, uint8_t *out)
{
    for (size_t i = 0; i < nblocks; i++) {
        ccrc2_encrypt_block((const struct ccrc2_key *)key, in + i * CCR2_BLOCK_SIZE,
                            out + i * CCR2_BLOCK_SIZE);
    }
}

static void rc2_decrypt(const void *key, size_t nblocks, const uint8_t *in, uint8_t *out)
{
    for (size_t i = 0; i < nblocks; i++) {
        ccrc2_decrypt_block((const struct ccrc2_key *)key, in + i * CCR2_BLOCK_SIZE,
                            out + i * CCR2_BLOCK_SIZE);
    }
}

static void rc2_cbc_encrypt(const void *key, uint8_t *iv, size_t nblocks, const uint8_t *in,
                            uint8_t *out);
static void rc2_cbc_decrypt(const void *key, uint8_t *iv, size_t nblocks, const uint8_t *in,
                            uint8_t *out);

static const struct block_cipher rc2 = {
    .block = CCR2_BLOCK_SIZE,
    .init = rc2_init,
    .encrypt = rc2_encrypt,
    .decrypt = rc2_decrypt,
    .cbc_encrypt = rc2_cbc_encrypt,
    .cbc_decrypt = rc2_cbc_decrypt,
};

static void rc2_cbc_encrypt(const void *key, uint8_t *iv, size_t nblocks, const uint8_t *in,
                            uint8_t *out)
{
    block_cbc_encrypt(&rc2, key, iv, nblocks, in, out);
}

static void rc2_cbc_decrypt(const void *key, uint8_t *iv, size_t nblocks, const uint8_t *in,
                            uint8_t *out)
{
    block_cbc_decrypt(&rc2, key, iv, nblocks, in, out);
}

BLOCK_ECB_CBC_MODES(ccrc2, rc2, struct ccrc2_key, CCR2_BLOCK_SIZE, RC2_KEY_MAX)
BLOCK_FEEDBACK_MODES(ccrc2, rc2, struct ccrc2_key, RC2_KEY_MAX)
BLOCK_CTR_MODE(ccrc2, rc2, CCR2_BLOCK_SIZE, RC2_KEY_MAX)
