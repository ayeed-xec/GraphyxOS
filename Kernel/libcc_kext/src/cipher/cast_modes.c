/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CAST-128 (RFC 2144) in the NIST SP 800-38A modes. The cipher looks its S-boxes up by secret
 * bytes, as its specification describes it, so no mode over it is constant
 * time; it is here for data that already exists.
 */

#include <corecrypto/cccast.h>

#include "../modes/block_modes.h"

/* RFC 2144 section 2.5: 40 to 128 bits. */
#define CAST_KEY_MIN 5

static int cast_init(void *key, size_t key_len, const void *raw)
{
    if (key_len < CAST_KEY_MIN || key_len > CCCA_KEY_SIZE) {
        return CCERR_PARAMETER;
    }
    cccast_init((struct cccast_key *)key, key_len, raw);
    return CCERR_OK;
}

static void cast_encrypt(const void *key, size_t nblocks, const uint8_t *in, uint8_t *out)
{
    for (size_t i = 0; i < nblocks; i++) {
        cccast_encrypt_block((const struct cccast_key *)key, in + i * CCCA_BLOCK_SIZE,
                             out + i * CCCA_BLOCK_SIZE);
    }
}

static void cast_decrypt(const void *key, size_t nblocks, const uint8_t *in, uint8_t *out)
{
    for (size_t i = 0; i < nblocks; i++) {
        cccast_decrypt_block((const struct cccast_key *)key, in + i * CCCA_BLOCK_SIZE,
                             out + i * CCCA_BLOCK_SIZE);
    }
}

static void cast_cbc_encrypt(const void *key, uint8_t *iv, size_t nblocks, const uint8_t *in,
                             uint8_t *out);
static void cast_cbc_decrypt(const void *key, uint8_t *iv, size_t nblocks, const uint8_t *in,
                             uint8_t *out);

static const struct block_cipher cast = {
    .block = CCCA_BLOCK_SIZE,
    .init = cast_init,
    .encrypt = cast_encrypt,
    .decrypt = cast_decrypt,
    .cbc_encrypt = cast_cbc_encrypt,
    .cbc_decrypt = cast_cbc_decrypt,
};

static void cast_cbc_encrypt(const void *key, uint8_t *iv, size_t nblocks, const uint8_t *in,
                             uint8_t *out)
{
    block_cbc_encrypt(&cast, key, iv, nblocks, in, out);
}

static void cast_cbc_decrypt(const void *key, uint8_t *iv, size_t nblocks, const uint8_t *in,
                             uint8_t *out)
{
    block_cbc_decrypt(&cast, key, iv, nblocks, in, out);
}

BLOCK_ECB_CBC_MODES(cccast, cast, struct cccast_key, CCCA_BLOCK_SIZE, CCCA_KEY_SIZE)
BLOCK_FEEDBACK_MODES(cccast, cast, struct cccast_key, CCCA_KEY_SIZE)
BLOCK_CTR_MODE(cccast, cast, CCCA_BLOCK_SIZE, CCCA_KEY_SIZE)
