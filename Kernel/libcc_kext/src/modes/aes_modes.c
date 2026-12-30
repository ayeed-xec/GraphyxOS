/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES in CFB128, CFB8 and OFB (NIST SP 800-38A sections 6.3 and 6.4). ECB, CBC
 * and CTR, which the kernel also uses, are in ecb_cbc_ctr.c.
 */

#include <corecrypto/ccaes.h>

#include "aes_priv.h"
#include "block_modes.h"

static int aes_init(void *key, size_t key_len, const void *raw)
{
    return ccaes_mode_key((struct ccaes_key *)key, key_len, raw);
}

static void aes_encrypt(const void *key, size_t nblocks, const uint8_t *in, uint8_t *out)
{
    ccaes_impl()->encrypt_blocks((const struct ccaes_key *)key, nblocks, in, out);
}

static void aes_cbc_encrypt(const void *key, uint8_t *iv, size_t nblocks, const uint8_t *in,
                            uint8_t *out)
{
    ccaes_impl()->cbc_encrypt((const struct ccaes_key *)key, iv, nblocks, in, out);
}

/* None of the three modes runs the cipher backwards. */
static const struct block_cipher aes = {
    .block = CCAES_BLOCK_SIZE,
    .init = aes_init,
    .encrypt = aes_encrypt,
    .cbc_encrypt = aes_cbc_encrypt,
};

BLOCK_FEEDBACK_MODES(ccaes, aes, struct ccaes_key, CCAES_KEY_SIZE_256)
