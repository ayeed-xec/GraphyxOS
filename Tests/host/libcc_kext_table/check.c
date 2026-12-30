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
    cccbc_set_iv(enc, iv, iv0);
    enc->cbc(&ctx, iv, 2, plain, out);

    memcpy(div, iv0, sizeof(div));
    ccdes_cbc_encrypt(&ctx, div, 2, plain, direct);
    CHECK(memcmp(out, direct, sizeof(out)) == 0);
    CHECK(memcmp(iv, div, sizeof(iv)) == 0);

    CHECK(dec->init(dec, &ctx, sizeof(key), key) == 0);
    cccbc_set_iv(dec, iv, iv0);
    dec->cbc(&ctx, iv, 2, out, back);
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
    cccbc_set_iv(cbc_enc, iv, iv0);
    cbc_enc->cbc(&ctx, iv, 2, plain, out);
    CHECK(cbc_dec->init(cbc_dec, &ctx, sizeof(key), key) == 0);
    cccbc_set_iv(cbc_dec, iv, iv0);
    cbc_dec->cbc(&ctx, iv, 2, out, back);
    CHECK(memcmp(back, plain, sizeof(back)) == 0);

    CHECK(ecb_enc->init(ecb_enc, &ctx, CCDES_KEY_SIZE, plain) != 0);
}

/* A nonce buffer of the caller's 12 bytes, with bytes after it that no call may
 * touch: esp_rijndael.c passes `unsigned char nonce[12]`. */
struct guarded_nonce {
    unsigned char iv[CCGCM_IV_SIZE];
    unsigned char guard[8];
};

static const unsigned char gcm_key[16] = {0};
static const unsigned char gcm_iv[CCGCM_IV_SIZE] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
                                                    0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b};

static int guard_kept(const struct guarded_nonce *nonce)
{
    size_t i;

    for (i = 0; i < sizeof(nonce->guard); i++) {
        if (nonce->guard[i] != 0x5a) {
            return 0;
        }
    }
    return 1;
}

/* inc_iv is refused, writes nothing, and leaves no message to encrypt into. */
static void refused(const struct ccmode_gcm *mode, struct ccgcm_ctx *ctx)
{
    struct guarded_nonce nonce, before;
    unsigned char byte = 0;

    memset(&nonce, 0x5a, sizeof(nonce));
    before = nonce;
    CHECK(ccgcm_inc_iv(mode, ctx, nonce.iv) != 0);
    CHECK(memcmp(&nonce, &before, sizeof(nonce)) == 0);
    CHECK(mode->gcm(ctx, 1, &byte, &byte) != 0);
}

static void check_gcm(void)
{
    const struct ccmode_gcm *enc = ccaes_gcm_encrypt_mode();
    const struct ccmode_gcm *dec = ccaes_gcm_decrypt_mode();
    const unsigned char next[CCGCM_IV_SIZE] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
                                               0x06, 0x07, 0x08, 0x09, 0x0a, 0x0c};
    const unsigned char text[20] = {1, 2, 3};
    unsigned char out[20], want[20];
    unsigned char tag[CCGCM_TAG_SIZE], want_tag[CCGCM_TAG_SIZE];
    struct guarded_nonce nonce;
    struct ccgcm_ctx ctx;

    CHECK(enc != NULL);
    CHECK(dec != NULL);
    CHECK(enc != dec);

    /* The message is the one set_iv would start under the IV handed out. */
    memset(&nonce, 0x5a, sizeof(nonce));
    CHECK(ccgcm_init_with_iv(enc, &ctx, sizeof(gcm_key), gcm_key, gcm_iv) == 0);
    CHECK(ccgcm_inc_iv(enc, &ctx, nonce.iv) == 0);
    CHECK(memcmp(nonce.iv, next, sizeof(next)) == 0);
    CHECK(guard_kept(&nonce));
    CHECK(enc->gcm(&ctx, sizeof(text), text, out) == 0);
    CHECK(enc->finalize(enc, &ctx, sizeof(tag), tag) == 0);
    CHECK(ccgcm_one_shot(enc, sizeof(gcm_key), gcm_key, sizeof(next), next, 0, NULL, sizeof(text),
                         text, want, sizeof(want_tag), want_tag) == 0);
    CHECK(memcmp(out, want, sizeof(out)) == 0);
    CHECK(memcmp(tag, want_tag, sizeof(tag)) == 0);
}

/* The last eight bytes are one big-endian number; the first four are fixed. */
static void check_gcm_iv_carry(void)
{
    static const struct {
        unsigned char iv[CCGCM_IV_SIZE];
        unsigned char next[CCGCM_IV_SIZE];
    } cases[] = {
        {{1, 2, 3, 4, 0, 0, 0, 0, 0, 0, 0, 0xff}, {1, 2, 3, 4, 0, 0, 0, 0, 0, 0, 1, 0}},
        {{1, 2, 3, 4, 0, 0, 0, 0, 0xff, 0xff, 0xff, 0xff}, {1, 2, 3, 4, 0, 0, 0, 1, 0, 0, 0, 0}},
        {{1, 2, 3, 4, 0x7f, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff},
         {1, 2, 3, 4, 0x80, 0, 0, 0, 0, 0, 0, 0}},
        {{1, 2, 3, 4, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff},
         {1, 2, 3, 4, 0, 0, 0, 0, 0, 0, 0, 0}},
        {{0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff},
         {0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0}},
    };
    const struct ccmode_gcm *enc = ccaes_gcm_encrypt_mode();
    struct guarded_nonce nonce;
    struct ccgcm_ctx ctx;
    size_t i;

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        memset(&nonce, 0x5a, sizeof(nonce));
        CHECK(ccgcm_init_with_iv(enc, &ctx, sizeof(gcm_key), gcm_key, cases[i].iv) == 0);
        CHECK(enc->reset(enc, &ctx) == 0);
        CHECK(ccgcm_inc_iv(enc, &ctx, nonce.iv) == 0);
        CHECK(memcmp(nonce.iv, cases[i].next, sizeof(nonce.iv)) == 0);
        CHECK(guard_kept(&nonce));
    }
}

/* When inc_iv must not hand out an IV, and when a message has none. */
static void check_gcm_iv_refusals(void)
{
    const struct ccmode_gcm *enc = ccaes_gcm_encrypt_mode();
    const unsigned char other_key[16] = {1};
    const unsigned char first[CCGCM_IV_SIZE] = {9, 9, 9, 9, 0, 0, 0, 0, 0, 0, 0, 5};
    unsigned char byte = 0, tag[CCGCM_TAG_SIZE];
    struct guarded_nonce nonce;
    struct ccgcm_ctx ctx;

    memset(&nonce, 0x5a, sizeof(nonce));

    /* No init_with_iv: a plain init, and an IV of the caller's own. */
    CHECK(enc->init(enc, &ctx, sizeof(gcm_key), gcm_key) == 0);
    refused(enc, &ctx);
    CHECK(enc->set_iv(enc, &ctx, sizeof(gcm_iv), gcm_iv) == 0);
    refused(enc, &ctx);

    /* reset and finalize end the message, not the sequence. */
    CHECK(ccgcm_init_with_iv(enc, &ctx, sizeof(gcm_key), gcm_key, first) == 0);
    CHECK(enc->reset(enc, &ctx) == 0);
    CHECK(enc->aad(enc, &ctx, 1, &byte) != 0);
    CHECK(enc->gcm(&ctx, 1, &byte, &byte) != 0);
    CHECK(enc->finalize(enc, &ctx, sizeof(tag), tag) != 0);
    CHECK(ccgcm_inc_iv(enc, &ctx, nonce.iv) == 0);
    CHECK(nonce.iv[11] == 6);
    CHECK(enc->finalize(enc, &ctx, sizeof(tag), tag) == 0);
    CHECK(enc->gcm(&ctx, 1, &byte, &byte) != 0);
    CHECK(ccgcm_inc_iv(enc, &ctx, nonce.iv) == 0);
    CHECK(nonce.iv[11] == 7);

    /* A set_iv that is refused changes nothing; one that is taken ends the
     * sequence, since the two could meet on one IV. */
    CHECK(enc->set_iv(enc, &ctx, 0, gcm_iv) != 0);
    CHECK(ccgcm_inc_iv(enc, &ctx, nonce.iv) == 0);
    CHECK(nonce.iv[11] == 8);
    CHECK(enc->set_iv(enc, &ctx, sizeof(gcm_iv), gcm_iv) == 0);
    refused(enc, &ctx);

    /* A new key starts its own sequence, or none. */
    CHECK(ccgcm_init_with_iv(enc, &ctx, sizeof(gcm_key), gcm_key, gcm_iv) == 0);
    CHECK(ccgcm_init_with_iv(enc, &ctx, sizeof(other_key), other_key, first) == 0);
    CHECK(ccgcm_inc_iv(enc, &ctx, nonce.iv) == 0);
    CHECK(memcmp(nonce.iv, first, 11) == 0 && nonce.iv[11] == 6);
    CHECK(enc->init(enc, &ctx, sizeof(other_key), other_key) == 0);
    refused(enc, &ctx);
    CHECK(ccgcm_init_with_iv(enc, &ctx, sizeof(gcm_key), gcm_key, first) == 0);
    CHECK(ccgcm_init_with_iv(enc, &ctx, 15, gcm_key, first) != 0);
    refused(enc, &ctx);
    CHECK(ccgcm_init_with_iv(enc, &ctx, sizeof(gcm_key), gcm_key, NULL) != 0);
    refused(enc, &ctx);
    CHECK(guard_kept(&nonce));

    /* 2^64 - 1 IVs after the first one, the next would be the first again. The
     * test moves the last IV on, as nobody can wait for it. */
    CHECK(ccgcm_init_with_iv(enc, &ctx, sizeof(gcm_key), gcm_key, first) == 0);
    ctx.iv[11] = 3;
    CHECK(ccgcm_inc_iv(enc, &ctx, nonce.iv) == 0);
    CHECK(nonce.iv[11] == 4);
    refused(enc, &ctx);
    refused(enc, &ctx);
    CHECK(enc->reset(enc, &ctx) == 0);
    refused(enc, &ctx);
}

int main(void)
{
    check_des_modes();
    check_des_ecb();
    check_des_cbc();
    check_tdes();
    check_gcm();
    check_gcm_iv_carry();
    check_gcm_iv_refusals();

    printf("libcc_kext_table: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
