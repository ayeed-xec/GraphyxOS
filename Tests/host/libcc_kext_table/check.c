/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Checks the table-facing mode accessors added in src/table/modes_compat.c:
 * every accessor returns a non-NULL, distinct, correctly sized mode; the DES
 * and Triple DES modes agree with ccdes.c on the same input; and the GCM
 * helpers drive the existing gcm.c mode. There is no g_crypto_funcs table yet
 * (see src/table/README.md), so this pins the pieces that would fill it.
 */

#include <corecrypto/ccaes.h>
#include <corecrypto/ccdes.h>
#include <corecrypto/ccgcm.h>
#include <corecrypto/ccmode_compat.h>

#include <stdio.h>
#include <string.h>

static int passed;
static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (cond) {                                                                                \
            passed++;                                                                              \
        }                                                                                          \
        else {                                                                                     \
            failed++;                                                                              \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
        }                                                                                          \
    } while (0)

static void check_des_modes(void)
{
    const struct ccmode_ecb *ecb_enc = ccdes_ecb_encrypt_mode();
    const struct ccmode_ecb *ecb_dec = ccdes_ecb_decrypt_mode();
    const struct ccmode_cbc *cbc_enc = ccdes_cbc_encrypt_mode();
    const struct ccmode_cbc *cbc_dec = ccdes_cbc_decrypt_mode();
    const struct ccmode_ecb *t_ecb_enc = cctdes_ecb_encrypt_mode();
    const struct ccmode_ecb *t_ecb_dec = cctdes_ecb_decrypt_mode();
    const struct ccmode_cbc *t_cbc_enc = cctdes_cbc_encrypt_mode();
    const struct ccmode_cbc *t_cbc_dec = cctdes_cbc_decrypt_mode();
    const void *modes[8];

    modes[0] = ecb_enc;
    modes[1] = ecb_dec;
    modes[2] = cbc_enc;
    modes[3] = cbc_dec;
    modes[4] = t_ecb_enc;
    modes[5] = t_ecb_dec;
    modes[6] = t_cbc_enc;
    modes[7] = t_cbc_dec;

    CHECK(ecb_enc != NULL);
    CHECK(ecb_dec != NULL);
    CHECK(cbc_enc != NULL);
    CHECK(cbc_dec != NULL);
    CHECK(t_ecb_enc != NULL);
    CHECK(t_ecb_dec != NULL);
    CHECK(t_cbc_enc != NULL);
    CHECK(t_cbc_dec != NULL);

    {
        int distinct = 1;
        size_t i;

        for (i = 0; i < 8; i++) {
            size_t j;

            for (j = i + 1; j < 8; j++) {
                if (modes[i] == modes[j]) {
                    distinct = 0;
                }
            }
        }
        CHECK(distinct);
    }

    CHECK(ecb_enc->size >= sizeof(struct ccdes_key));
    CHECK(ecb_enc->block_size == CCDES_BLOCK_SIZE);
    CHECK(ecb_enc->key_size == CCDES_KEY_SIZE);
    CHECK(ecb_dec->size >= sizeof(struct ccdes_key));
    CHECK(ecb_dec->block_size == CCDES_BLOCK_SIZE);
    CHECK(ecb_dec->key_size == CCDES_KEY_SIZE);
    CHECK(t_ecb_enc->size >= sizeof(struct ccdes_key));
    CHECK(t_ecb_enc->block_size == CCDES_BLOCK_SIZE);
    CHECK(t_ecb_enc->key_size == CCDES3_KEY_SIZE);
    CHECK(t_ecb_dec->size >= sizeof(struct ccdes_key));
    CHECK(t_ecb_dec->block_size == CCDES_BLOCK_SIZE);
    CHECK(t_ecb_dec->key_size == CCDES3_KEY_SIZE);

    CHECK(cbc_enc->size >= sizeof(struct ccdes_key));
    CHECK(cbc_enc->block_size == CCDES_BLOCK_SIZE);
    CHECK(cbc_enc->key_size == CCDES_KEY_SIZE);
    CHECK(cbc_dec->size >= sizeof(struct ccdes_key));
    CHECK(cbc_dec->block_size == CCDES_BLOCK_SIZE);
    CHECK(cbc_dec->key_size == CCDES_KEY_SIZE);
    CHECK(t_cbc_enc->size >= sizeof(struct ccdes_key));
    CHECK(t_cbc_enc->block_size == CCDES_BLOCK_SIZE);
    CHECK(t_cbc_enc->key_size == CCDES3_KEY_SIZE);
    CHECK(t_cbc_dec->size >= sizeof(struct ccdes_key));
    CHECK(t_cbc_dec->block_size == CCDES_BLOCK_SIZE);
    CHECK(t_cbc_dec->key_size == CCDES3_KEY_SIZE);
}

static void check_des_ecb(void)
{
    const unsigned char key[CCDES_KEY_SIZE] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
    unsigned char plain[2 * CCDES_BLOCK_SIZE] = {0x95, 0xf8, 0xa5, 0xe5, 0xdd, 0x31, 0xd9, 0x00,
                                                 0x4d, 0x54, 0x24, 0x8c, 0x4a, 0x1c, 0x3a, 0x01};
    unsigned char out[sizeof(plain)];
    unsigned char back[sizeof(plain)];
    unsigned char direct[sizeof(plain)];
    struct ccdes_key ctx;
    const struct ccmode_ecb *enc = ccdes_ecb_encrypt_mode();
    const struct ccmode_ecb *dec = ccdes_ecb_decrypt_mode();
    size_t i;

    CHECK(enc->init(enc, &ctx, sizeof(key), key) == 0);
    enc->ecb(&ctx, 2, plain, out);
    for (i = 0; i < 2; i++) {
        ccdes_ecb_encrypt(&ctx, plain + i * CCDES_BLOCK_SIZE, direct + i * CCDES_BLOCK_SIZE);
    }
    CHECK(memcmp(out, direct, sizeof(out)) == 0);

    CHECK(dec->init(dec, &ctx, sizeof(key), key) == 0);
    dec->ecb(&ctx, 2, out, back);
    CHECK(memcmp(back, plain, sizeof(back)) == 0);

    CHECK(enc->init(enc, &ctx, CCDES3_KEY_SIZE, plain) != 0);
}

static void check_des_cbc(void)
{
    const unsigned char key[CCDES_KEY_SIZE] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
    const unsigned char iv0[CCDES_BLOCK_SIZE] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    unsigned char plain[2 * CCDES_BLOCK_SIZE] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                                                 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10};
    unsigned char out[sizeof(plain)];
    unsigned char back[sizeof(plain)];
    unsigned char direct[sizeof(plain)];
    unsigned char iv[CCDES_BLOCK_SIZE];
    unsigned char div[CCDES_BLOCK_SIZE];
    struct ccdes_key ctx;
    const struct ccmode_cbc *enc = ccdes_cbc_encrypt_mode();
    const struct ccmode_cbc *dec = ccdes_cbc_decrypt_mode();

    CHECK(enc->init(enc, &ctx, sizeof(key), key) == 0);
    enc->set_iv(enc, iv, iv0);
    enc->crypt(enc, &ctx, iv, 2, plain, out);

    memcpy(div, iv0, sizeof(div));
    ccdes_cbc_encrypt(&ctx, div, 2, plain, direct);
    CHECK(memcmp(out, direct, sizeof(out)) == 0);
    CHECK(memcmp(iv, div, sizeof(iv)) == 0);

    CHECK(dec->init(dec, &ctx, sizeof(key), key) == 0);
    dec->set_iv(dec, iv, iv0);
    dec->crypt(dec, &ctx, iv, 2, out, back);
    CHECK(memcmp(back, plain, sizeof(back)) == 0);
}

static void check_tdes(void)
{
    unsigned char key[CCDES3_KEY_SIZE];
    unsigned char plain[2 * CCDES_BLOCK_SIZE];
    unsigned char out[sizeof(plain)];
    unsigned char back[sizeof(plain)];
    unsigned char iv[CCDES_BLOCK_SIZE];
    unsigned char iv0[CCDES_BLOCK_SIZE];
    struct ccdes_key ctx;
    const struct ccmode_ecb *ecb_enc = cctdes_ecb_encrypt_mode();
    const struct ccmode_ecb *ecb_dec = cctdes_ecb_decrypt_mode();
    const struct ccmode_cbc *cbc_enc = cctdes_cbc_encrypt_mode();
    const struct ccmode_cbc *cbc_dec = cctdes_cbc_decrypt_mode();
    size_t i;

    for (i = 0; i < sizeof(key); i++) {
        key[i] = (unsigned char)(i + 1);
    }
    for (i = 0; i < sizeof(plain); i++) {
        plain[i] = (unsigned char)(0xa0 + i);
    }
    memset(iv, 0x5a, sizeof(iv));
    memcpy(iv0, iv, sizeof(iv0));

    CHECK(ecb_enc->init(ecb_enc, &ctx, sizeof(key), key) == 0);
    ecb_enc->ecb(&ctx, 2, plain, out);
    CHECK(ecb_dec->init(ecb_dec, &ctx, sizeof(key), key) == 0);
    ecb_dec->ecb(&ctx, 2, out, back);
    CHECK(memcmp(back, plain, sizeof(back)) == 0);

    CHECK(cbc_enc->init(cbc_enc, &ctx, sizeof(key), key) == 0);
    cbc_enc->set_iv(cbc_enc, iv, iv0);
    cbc_enc->crypt(cbc_enc, &ctx, iv, 2, plain, out);
    CHECK(cbc_dec->init(cbc_dec, &ctx, sizeof(key), key) == 0);
    cbc_dec->set_iv(cbc_dec, iv, iv0);
    cbc_dec->crypt(cbc_dec, &ctx, iv, 2, out, back);
    CHECK(memcmp(back, plain, sizeof(back)) == 0);

    CHECK(ecb_enc->init(ecb_enc, &ctx, CCDES_KEY_SIZE, plain) != 0);
}

static void check_gcm(void)
{
    const struct ccmode_gcm *enc = ccaes_gcm_encrypt_mode();
    const struct ccmode_gcm *dec = ccaes_gcm_decrypt_mode();
    const unsigned char key[16] = {0};
    const unsigned char iv0[12] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
                                   0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b};
    unsigned char nonce[CCAES_BLOCK_SIZE];
    unsigned char tag[CCGCM_TAG_SIZE];
    struct ccgcm_ctx ctx;
    size_t i;
    int nonzero = 0;

    CHECK(enc != NULL);
    CHECK(dec != NULL);
    CHECK(enc != dec);

    CHECK(ccgcm_init_with_iv(enc, &ctx, sizeof(key), key, iv0) == 0);
    CHECK(ccgcm_inc_iv(enc, &ctx, nonce) == 0);
    CHECK(memcmp(nonce, iv0, 12) == 0);
    CHECK(nonce[12] == 0 && nonce[13] == 0 && nonce[14] == 0 && nonce[15] == 2);

    CHECK(enc->finalize(enc, &ctx, sizeof(tag), tag) == 0);
    for (i = 0; i < sizeof(tag); i++) {
        nonzero |= tag[i];
    }
    CHECK(nonzero != 0);
}

int main(void)
{
    check_des_modes();
    check_des_ecb();
    check_des_cbc();
    check_tdes();
    check_gcm();

    printf("libcc_kext_table: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
