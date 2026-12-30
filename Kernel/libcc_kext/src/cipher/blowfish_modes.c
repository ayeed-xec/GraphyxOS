/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Blowfish (Schneier, 1993) in the NIST SP 800-38A modes. The cipher looks its S-boxes up by secret
 * bytes, as its specification describes it, so no mode over it is constant
 * time; it is here for data that already exists.
 */

#include <corecrypto/ccblowfish.h>

#include "../modes/block_modes.h"

static int blowfish_init(void *key, size_t key_len, const void *raw)
{
    if (key_len < CCR_BLOWFISH_MIN_KEY || key_len > CCR_BLOWFISH_MAX_KEY) {
        return CCERR_PARAMETER;
    }
    ccblowfish_init((struct ccblowfish_key *)key, key_len, raw);
    return CCERR_OK;
}

/* The block functions take the two halves as numbers, high byte first. */
static uint32_t load32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

static void store32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void blowfish_encrypt(const void *key, size_t nblocks, const uint8_t *in, uint8_t *out)
{
    for (; nblocks > 0; nblocks--, in += CCR_BLOWFISH_BLOCK_SIZE, out += CCR_BLOWFISH_BLOCK_SIZE) {
        uint32_t left = load32(in);
        uint32_t right = load32(in + 4);

        ccblowfish_encrypt_block((const struct ccblowfish_key *)key, &left, &right);
        store32(out, left);
        store32(out + 4, right);
    }
}

static void blowfish_decrypt(const void *key, size_t nblocks, const uint8_t *in, uint8_t *out)
{
    for (; nblocks > 0; nblocks--, in += CCR_BLOWFISH_BLOCK_SIZE, out += CCR_BLOWFISH_BLOCK_SIZE) {
        uint32_t left = load32(in);
        uint32_t right = load32(in + 4);

        ccblowfish_decrypt_block((const struct ccblowfish_key *)key, &left, &right);
        store32(out, left);
        store32(out + 4, right);
    }
}

static void blowfish_cbc_encrypt(const void *key, uint8_t *iv, size_t nblocks, const uint8_t *in,
                                 uint8_t *out)
{
    ccblowfish_encrypt_cbc((const struct ccblowfish_key *)key, iv,
                           nblocks * CCR_BLOWFISH_BLOCK_SIZE, in, out);
}

static void blowfish_cbc_decrypt(const void *key, uint8_t *iv, size_t nblocks, const uint8_t *in,
                                 uint8_t *out)
{
    ccblowfish_decrypt_cbc((const struct ccblowfish_key *)key, iv,
                           nblocks * CCR_BLOWFISH_BLOCK_SIZE, in, out);
}

static const struct block_cipher blowfish = {
    .block = CCR_BLOWFISH_BLOCK_SIZE,
    .init = blowfish_init,
    .encrypt = blowfish_encrypt,
    .decrypt = blowfish_decrypt,
    .cbc_encrypt = blowfish_cbc_encrypt,
    .cbc_decrypt = blowfish_cbc_decrypt,
};

BLOCK_ECB_CBC_MODES(ccblowfish, blowfish, struct ccblowfish_key, CCR_BLOWFISH_BLOCK_SIZE,
                    CCR_BLOWFISH_MAX_KEY)
BLOCK_FEEDBACK_MODES(ccblowfish, blowfish, struct ccblowfish_key, CCR_BLOWFISH_MAX_KEY)
BLOCK_CTR_MODE(ccblowfish, blowfish, CCR_BLOWFISH_BLOCK_SIZE, CCR_BLOWFISH_MAX_KEY)
