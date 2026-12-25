/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Luby-Rackoff over AES (Kernel/libcc_kext). The expected ciphertexts come
 * from an independent construction of the same definition: F(r, R) is the
 * first half of AES-ECB on the round number, the half, and zero fill, ten
 * rounds by default, plus a four-round 256-bit-key case. Encryption,
 * decryption, in-place operation, the block-width query, and every argument
 * that `cclr_aes_init` and the block calls must refuse.
 */

#include <corecrypto/cc.h>
#include <corecrypto/cclr.h>

#include <stdio.h>
#include <string.h>

#define EXPECTED_CHECKS 22

static int failed;
static int passed;

static void expect_true(const char *what, int condition)
{
    if (condition) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s\n", what);
        failed++;
    }
}

static void expect_hex(const char *what, const char *want, const unsigned char *got, size_t len)
{
    char text[2 * 64 + 1];

    for (size_t i = 0; i < len && i < 64; i++) {
        static const char digits[] = "0123456789abcdef";

        text[2 * i] = digits[got[i] >> 4];
        text[2 * i + 1] = digits[got[i] & 0xf];
    }
    text[2 * (len < 64 ? len : 64)] = 0;
    if (strcmp(text, want) == 0) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s\n    want %s\n    got  %s\n", what, want, text);
        failed++;
    }
}

static cclr_info_t info1;
static cclr_info_t info2;
static cclr_ctx_t ctx1;
static cclr_ctx_t ctx2;

/* key = 00..0f, plaintext = 00..1f, ten rounds. */
static const char *vector1_ct = "2c6e49409a771fe6e338bb9450157c3dc65504e37ec3547a8492243c49b243de";
/* key = 00..1f, plaintext = 00..2f, four rounds. */
static const char *vector2_ct = "b3496f21264408ccbca0d2d1020afda587eeeeb3e1152f337e3214952c8e2e5d59"
                                "421d60826ef434a1e6ff76f1dde963";

static unsigned char key1[16];
static unsigned char key2[32];
static unsigned char pt1[32];
static unsigned char pt2[48];
static unsigned char ct[64];
static unsigned char back[64];

static void test_vectors(void)
{
    for (unsigned i = 0; i < sizeof key1; i++) {
        key1[i] = (unsigned char)i;
    }
    for (unsigned i = 0; i < sizeof key2; i++) {
        key2[i] = (unsigned char)i;
    }
    for (unsigned i = 0; i < sizeof pt1; i++) {
        pt1[i] = (unsigned char)i;
    }
    for (unsigned i = 0; i < sizeof pt2; i++) {
        pt2[i] = (unsigned char)i;
    }

    expect_true("init 128-bit key, 256-bit block, 10 rounds",
                cclr_aes_init(&ctx1, &info1, sizeof key1, key1, 256, 10) == 0);
    expect_true("init 256-bit key, 384-bit block, 4 rounds",
                cclr_aes_init(&ctx2, &info2, sizeof key2, key2, 384, 4) == 0);
    expect_true("block width of ctx1 is 32 bytes", cclr_block_nbytes(&ctx1) == 32);
    expect_true("block width of ctx2 is 48 bytes", cclr_block_nbytes(&ctx2) == 48);
    expect_true("encrypt one 256-bit block", cclr_encrypt_block(&ctx1, 32, ct, pt1) == 0);
    expect_hex("ciphertext, ten rounds", vector1_ct, ct, 32);
    expect_true("decrypt back", cclr_decrypt_block(&ctx1, 32, back, ct) == 0);
    expect_hex("decryption matches the plaintext",
               "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", back, 32);
    expect_true("encrypt one 384-bit block", cclr_encrypt_block(&ctx2, 48, ct, pt2) == 0);
    expect_hex("ciphertext, four rounds", vector2_ct, ct, 48);
    expect_true("decrypt the 384-bit block back", cclr_decrypt_block(&ctx2, 48, back, ct) == 0);
    expect_hex("decryption matches the 384-bit plaintext",
               "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f2021222324252627282"
               "92a2b2c2d2e2f",
               back, 48);
}

static void test_in_place(void)
{
    unsigned char buf[48];

    memcpy(buf, pt2, 48);
    expect_true("in-place encrypt", cclr_encrypt_block(&ctx2, 48, buf, buf) == 0);
    expect_hex("in-place ciphertext matches", vector2_ct, buf, 48);
    expect_true("in-place decrypt", cclr_decrypt_block(&ctx2, 48, buf, buf) == 0);
    expect_hex("in-place plaintext back",
               "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f2021222324252627282"
               "92a2b2c2d2e2f",
               buf, 48);
}

static void test_rejections(void)
{
    cclr_ctx_t bad;
    cclr_info_t bad_info;
    unsigned char block[64];

    expect_true("a 140-bit block is refused (half a byte)",
                cclr_aes_init(&bad, &bad_info, sizeof key1, key1, 140, 10) == -1);
    expect_true("a 64-bit block is refused",
                cclr_aes_init(&bad, &bad_info, sizeof key1, key1, 64, 10) == -1);
    expect_true("zero rounds is refused",
                cclr_aes_init(&bad, &bad_info, sizeof key1, key1, 256, 0) == -1);
    expect_true("an 8-byte AES key is refused",
                cclr_aes_init(&bad, &bad_info, 8, key1, 256, 10) == -1);
    expect_true("a wrong block size is refused at the block call",
                cclr_encrypt_block(&ctx1, 48, block, pt2) == -1);
    expect_true("a null context is refused at the block call",
                cclr_encrypt_block(NULL, 32, block, pt1) == -1);
}

int main(void)
{
    test_vectors();
    test_in_place();
    test_rejections();

    if (passed + failed != EXPECTED_CHECKS) {
        fprintf(stderr, "  expected %d checks, ran %d\n", EXPECTED_CHECKS, passed + failed);
        failed = 1;
    }
    printf("libcc_kext_cclr: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
