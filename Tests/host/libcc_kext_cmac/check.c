/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-CMAC against the published NIST vectors: RFC 4493 section 4 and
 * SP 800-38B appendix D.1 share all four AES-128 examples (messages of 0, 16,
 * 40 and 64 bytes), and appendices D.2 and D.3 supply the AES-192 and AES-256
 * examples. The 17-byte case is one block plus one byte: it has no published
 * vector, so its tag (BC72CC168EC5A1434DCDB20BC1A2C2A4) was computed with
 * OpenSSL 3.5.5's own CMAC and agreed with the standard for the cases above.
 *
 * Each vector is checked one-shot and again with streaming calls split on odd
 * boundaries. The RFC 4493 subkeys K1 and K2 are checked directly, a flipped
 * tag bit must be refused, and key lengths other than 16, 24 and 32 must be
 * rejected rather than asserted on.
 */

#include <corecrypto/cc.h>
#include <corecrypto/cccmac.h>

#include <stdio.h>
#include <string.h>

#define EXPECTED_CHECKS 75
#define MAXBYTES 128

static int failed;
static int passed;

static void hex(const unsigned char *in, size_t len, char *out)
{
    static const char digits[] = "0123456789abcdef";

    for (size_t i = 0; i < len; i++) {
        out[2 * i] = digits[in[i] >> 4];
        out[2 * i + 1] = digits[in[i] & 0xf];
    }
    out[2 * len] = 0;
}

static void expect(const char *what, const char *want, const unsigned char *got, size_t len)
{
    char text[2 * MAXBYTES + 1];

    hex(got, len, text);
    if (strcmp(text, want) == 0) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s\n    want %s\n    got  %s\n", what, want, text);
        failed++;
    }
}

static void expect_true(const char *what, int condition)
{
    if (condition) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s: did not hold\n", what);
        failed++;
    }
}

static unsigned char nibble(char c)
{
    return (c <= '9') ? (unsigned char)(c - '0') : (unsigned char)(c - 'a' + 10);
}

static size_t unhex(const char *text, unsigned char *out)
{
    size_t len = strlen(text) / 2;

    for (size_t i = 0; i < len; i++) {
        out[i] = (unsigned char)(nibble(text[2 * i]) << 4 | nibble(text[2 * i + 1]));
    }
    return len;
}

/*
 * One vector twice: cccmac_one_shot, then cccmac_init/update/final with the
 * message cut at 1, 3, 7, 16, 5, 11 and 2 bytes in turn. Five checks.
 */
static void test_case(const char *name, const char *key_hex, const char *msg_hex,
                      const char *tag_hex)
{
    static const size_t chunks[] = {1, 3, 7, 16, 5, 11, 2};
    unsigned char key[MAXBYTES], msg[MAXBYTES], tag[CCCMAC_TAG_SIZE];
    struct cccmac_ctx ctx;
    size_t key_len = unhex(key_hex, key);
    size_t msg_len = unhex(msg_hex, msg);
    size_t off = 0;
    size_t chunk = 0;
    char what[96];
    int ok;

    snprintf(what, sizeof(what), "%s: one-shot tag", name);
    ok = cccmac_one_shot(key_len, key, msg_len, msg, tag) == 0;
    expect_true(what, ok);
    expect(what, tag_hex, tag, CCCMAC_TAG_SIZE);

    snprintf(what, sizeof(what), "%s: streaming init", name);
    expect_true(what, cccmac_init(ccaes_cbc_encrypt_mode(), &ctx, key_len, key) == 0);
    while (off < msg_len) {
        size_t n = chunks[chunk++ % (sizeof(chunks) / sizeof(chunks[0]))];

        if (n > msg_len - off) {
            n = msg_len - off;
        }
        cccmac_update(&ctx, n, msg + off);
        off += n;
    }
    cccmac_final(&ctx, tag);
    snprintf(what, sizeof(what), "%s: streaming tag", name);
    expect(what, tag_hex, tag, CCCMAC_TAG_SIZE);

    snprintf(what, sizeof(what), "%s: streaming used all bytes", name);
    expect_true(what, off == msg_len);
}

/* RFC 4493 section 4: K1 and K2 for the AES-128 example key. */
static void test_subkeys(void)
{
    unsigned char key[MAXBYTES], k1[CCCMAC_BLOCK_SIZE], k2[CCCMAC_BLOCK_SIZE];
    struct cccmac_ctx ctx;
    int ok;

    ok = cccmac_init(ccaes_cbc_encrypt_mode(), &ctx, unhex("2b7e151628aed2a6abf7158809cf4f3c", key),
                     key) == 0;
    expect_true("subkeys: init", ok);
    memcpy(k1, ctx.k1, sizeof(k1));
    memcpy(k2, ctx.k2, sizeof(k2));
    expect("subkeys: K1", "fbeed618357133667c85e08f7236a8de", k1, sizeof(k1));
    expect("subkeys: K2", "f7ddac306ae266ccf90bc11ee46d513b", k2, sizeof(k2));
}

/* The genuine tag is accepted; one flipped bit is not. */
static void test_tag_rejection(void)
{
    unsigned char key[MAXBYTES], msg[MAXBYTES], got[CCCMAC_TAG_SIZE];
    unsigned char want[CCCMAC_TAG_SIZE];
    size_t key_len = unhex("2b7e151628aed2a6abf7158809cf4f3c", key);
    size_t msg_len = unhex("6bc1bee22e409f96e93d7e117393172a"
                           "ae2d8a571e03ac9c9eb76fac45af8e51"
                           "30c81c46a35ce411e5fbc1191a0a52ef"
                           "f69f2445df4f9b17ad2b417be66c3710",
                           msg);

    unhex("51f0bebf7e3b9d92fc49741779363cfe", want);
    expect_true("reject: one-shot tag", cccmac_one_shot(key_len, key, msg_len, msg, got) == 0);
    expect_true("reject: genuine tag accepted", cc_cmp_safe(CCCMAC_TAG_SIZE, got, want) == 0);

    want[CCCMAC_TAG_SIZE - 1] ^= 0x80;
    expect_true("reject: flipped tag bit refused", cc_cmp_safe(CCCMAC_TAG_SIZE, got, want) != 0);
}

/* AES only takes 16, 24 or 32-byte keys; init reports the others. */
static void test_bad_key_length(void)
{
    unsigned char key[33] = {0};
    unsigned char tag[CCCMAC_TAG_SIZE];
    struct cccmac_ctx ctx;

    expect_true("bad key: 15 bytes rejected",
                cccmac_init(ccaes_cbc_encrypt_mode(), &ctx, 15, key) != 0);
    expect_true("bad key: 20 bytes rejected",
                cccmac_init(ccaes_cbc_encrypt_mode(), &ctx, 20, key) != 0);
    expect_true("bad key: 33 bytes rejected",
                cccmac_init(ccaes_cbc_encrypt_mode(), &ctx, 33, key) != 0);
    expect_true("bad key: one-shot rejects too", cccmac_one_shot(20, key, 0, NULL, tag) != 0);
}

int main(void)
{
    const char *key128 = "2b7e151628aed2a6abf7158809cf4f3c";
    const char *key192 = "8e73b0f7da0e6452c810f32b809079e562f8ead2522c6b7b";
    const char *key256 = "603deb1015ca71be2b73aef0857d7781"
                         "1f352c073b6108d72d9810a30914dff4";
    const char *msg16 = "6bc1bee22e409f96e93d7e117393172a";
    const char *msg40 = "6bc1bee22e409f96e93d7e117393172a"
                        "ae2d8a571e03ac9c9eb76fac45af8e51"
                        "30c81c46a35ce411";
    const char *msg64 = "6bc1bee22e409f96e93d7e117393172a"
                        "ae2d8a571e03ac9c9eb76fac45af8e51"
                        "30c81c46a35ce411e5fbc1191a0a52ef"
                        "f69f2445df4f9b17ad2b417be66c3710";

    /* RFC 4493 section 4 == SP 800-38B appendix D.1 (AES-128). */
    test_case("D.1 empty message", key128, "", "bb1d6929e95937287fa37d129b756746");
    test_case("D.1 one block", key128, msg16, "070a16b46b4d4144f79bdd9dd04a287c");
    test_case("D.1 40 bytes", key128, msg40, "dfa66747de9ae63030ca32611497c827");
    test_case("D.1 64 bytes", key128, msg64, "51f0bebf7e3b9d92fc49741779363cfe");
    /* One block plus one byte (no published vector; see the file comment). */
    test_case("D.1 one block plus one byte", key128, "6bc1bee22e409f96e93d7e117393172aae",
              "bc72cc168ec5a1434dcdb20bc1a2c2a4");
    /* SP 800-38B appendix D.2 (AES-192). */
    test_case("D.2 empty message", key192, "", "d17ddf46adaacde531cac483de7a9367");
    test_case("D.2 one block", key192, msg16, "9e99a7bf31e710900662f65e617c5184");
    test_case("D.2 40 bytes", key192, msg40, "8a1de5be2eb31aad089a82e6ee908b0e");
    test_case("D.2 64 bytes", key192, msg64, "a1d5df0eed790f794d77589659f39a11");
    /* SP 800-38B appendix D.3 (AES-256). */
    test_case("D.3 empty message", key256, "", "028962f61b7bf89efc6b551f4667d983");
    test_case("D.3 one block", key256, msg16, "28a7023f452e8f82bd4bf28d8c37c35c");
    test_case("D.3 40 bytes", key256, msg40, "aaf3d8f1de5640c232f5b169b9c911e6");
    test_case("D.3 64 bytes", key256, msg64, "e1992190549f6ed5696a2c056c315410");

    test_subkeys();
    test_tag_rejection();
    test_bad_key_length();

    if (passed + failed != EXPECTED_CHECKS) {
        fprintf(stderr, "  expected %d checks, ran %d\n", EXPECTED_CHECKS, passed + failed);
        failed++;
    }
    printf("libcc_kext_cmac: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
