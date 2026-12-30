/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * DES and Triple DES in CFB64, CFB8, OFB and CTR (NIST SP 800-38A), and Triple
 * DES in ECB and CBC under its `ccdes3` names. The ECB and CBC modes themselves
 * are in table/modes_compat.c, where the kernel's table takes them from.
 */

#include <corecrypto/ccdes.h>
#include <corecrypto/ccmode_compat.h>

#include "../modes/block_modes.h"

static int des_init(void *key, size_t key_len, const void *raw)
{
    if (key_len != CCDES_KEY_SIZE) {
        return CCERR_PARAMETER;
    }
    ccdes_init((struct ccdes_key *)key, key_len, raw);
    return CCERR_OK;
}

static int des3_init(void *key, size_t key_len, const void *raw)
{
    if (key_len != CCDES3_KEY_SIZE) {
        return CCERR_PARAMETER;
    }
    ccdes_init((struct ccdes_key *)key, key_len, raw);
    return CCERR_OK;
}

static void des_encrypt(const void *key, size_t nblocks, const uint8_t *in, uint8_t *out)
{
    for (size_t i = 0; i < nblocks; i++) {
        ccdes_ecb_encrypt((const struct ccdes_key *)key, in + i * CCDES_BLOCK_SIZE,
                          out + i * CCDES_BLOCK_SIZE);
    }
}

static void des3_encrypt(const void *key, size_t nblocks, const uint8_t *in, uint8_t *out)
{
    for (size_t i = 0; i < nblocks; i++) {
        ccdes3_ecb_encrypt((const struct ccdes_key *)key, in + i * CCDES_BLOCK_SIZE,
                           out + i * CCDES_BLOCK_SIZE);
    }
}

static void des_cbc_encrypt(const void *key, uint8_t *iv, size_t nblocks, const uint8_t *in,
                            uint8_t *out)
{
    ccdes_cbc_encrypt((const struct ccdes_key *)key, iv, nblocks, in, out);
}

static void des3_cbc_encrypt(const void *key, uint8_t *iv, size_t nblocks, const uint8_t *in,
                             uint8_t *out)
{
    ccdes3_cbc_encrypt((const struct ccdes_key *)key, iv, nblocks, in, out);
}

/* None of the four modes runs the cipher backwards. */
static const struct block_cipher des = {
    .block = CCDES_BLOCK_SIZE,
    .init = des_init,
    .encrypt = des_encrypt,
    .cbc_encrypt = des_cbc_encrypt,
};

static const struct block_cipher des3 = {
    .block = CCDES_BLOCK_SIZE,
    .init = des3_init,
    .encrypt = des3_encrypt,
    .cbc_encrypt = des3_cbc_encrypt,
};

BLOCK_FEEDBACK_MODES(ccdes, des, struct ccdes_key, CCDES_KEY_SIZE)
BLOCK_CTR_MODE(ccdes, des, CCDES_BLOCK_SIZE, CCDES_KEY_SIZE)

BLOCK_FEEDBACK_MODES(ccdes3, des3, struct ccdes_key, CCDES3_KEY_SIZE)
BLOCK_CTR_MODE(ccdes3, des3, CCDES_BLOCK_SIZE, CCDES3_KEY_SIZE)

const struct ccmode_ecb *ccdes3_ecb_encrypt_mode(void)
{
    return cctdes_ecb_encrypt_mode();
}

const struct ccmode_ecb *ccdes3_ecb_decrypt_mode(void)
{
    return cctdes_ecb_decrypt_mode();
}

/* The kernel defines these two itself: see <corecrypto/ccdes.h>. */
#if !defined(KERNEL) && !defined(__KERNEL__)
const struct ccmode_cbc *ccdes3_cbc_encrypt_mode(void)
{
    return cctdes_cbc_encrypt_mode();
}

const struct ccmode_cbc *ccdes3_cbc_decrypt_mode(void)
{
    return cctdes_cbc_decrypt_mode();
}
#endif
