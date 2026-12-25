/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RSA PKCS#1 v1.5 verification tests for Kernel/libcc_kext.
 *
 * The vectors come from a locally generated 2048-bit key:
 *   openssl genrsa -out key.pem 2048
 *   printf 'GRAPHYX M7 RSA PKCS#1 v1.5 verification test vector, message one\n' > msg.bin
 *   openssl dgst -sha256 -sign key.pem -out sig256.bin msg.bin
 *   openssl dgst -sha1   -sign key.pem -out sig1.bin   msg.bin
 *   openssl rsa -in key.pem -modulus -noout
 *   openssl dgst -sha256 msg.bin ; openssl dgst -sha1 msg.bin
 * The modulus is the DER INTEGER magnitude (no leading zero), the signatures
 * are the raw 256-byte values, and the digests are the hex OpenSSL prints.
 */

#include <corecrypto/ccrsa.h>
#include <corecrypto/ccsha.h>

#include <stdio.h>
#include <string.h>

static int passed;
static int failed;

static void ok(const char *what, int condition)
{
    if (condition) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s\n", what);
        failed++;
    }
}

static int nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static size_t parse_hex(const char *hex, uint8_t *out, size_t cap)
{
    size_t n = 0;

    while (hex[0] != '\0' && hex[1] != '\0' && n < cap) {
        int hi = nibble(hex[0]);
        int lo = nibble(hex[1]);

        if (hi < 0 || lo < 0) {
            break;
        }
        out[n++] = (uint8_t)((hi << 4) | lo);
        hex += 2;
    }
    return n;
}

/* DER-decoded RSA-2048 public modulus from `openssl rsa -modulus -noout`. */
static const char modulus_hex[] =
    "d3e698b952ea53da7699338357b34cc8495b88e92288416c99c3a9fbc9699068"
    "7c68efe0d5c9e2b5a1bbac792d307569968f29d34fc6aefd89810e72f82ed343"
    "053c11ba15425bea8d9f80d1a19b02898bc2ce3b0e34f4d5527acff546febaaa"
    "8c07261e16b2ad51d1d8213ff90db2ac265cd1f7cb894a55c2d60972fbbd819a"
    "0e2bdb4b429a9f334d4ad0819655c4652dcac74a67f65354c3f6b6eb630dd799"
    "8c7179e34a1ce77a216ad95417641f62a288556c4c67c795e22cf9951b6ae13f"
    "ccf386d0ad7012edaac768a70a2c9ee4615b535f622178a9b41fba0ef297937d"
    "b271eb893d49b0e4245adb4dcf1c203aff7421f7ac62fd84e696d65681f800bf";

/* sha256 of msg.bin, signed with the key above. */
static const char sig_sha256_hex[] =
    "51d178843a7b53dfc8f2710936616a608a59e9ac1d34645a95877120565c35c0"
    "c6f42cebade00b55e2de322e4535a30f0e44b8120da9caa25b079ad53efedc43"
    "6ea1d70b7070d6d82fa1a1bf3213c55698f18ff613ed5733f8d4e7a24187bf86"
    "63c8fcf2c2c7802d925e17d11483cca057d00f604669c140d130146f51d3a301"
    "365528f878aad4c897e2743eaf2ef06fda1ddcc60a41355a5dc158b66e116990"
    "31ef9de682a9599f98d97cff0366bf2692764bd20b5220dee1ff4035a2229ce0"
    "85a1ef8c430d34ff97df4583d2fa8e16f87708a4e85018fb91248b7ca58b8f3b"
    "3593cb28d5d00ef1b14e15eda732ef72ad178c27dc88de22017edc427679d994";

/* sha1 of msg.bin, signed with the same key. */
static const char sig_sha1_hex[] =
    "7cb778a990678c7d7e1e6a324cee7574eab5156be3141e7881080248e242ab62"
    "4a7e858ff8bf32a0c0976f2001860e8aee166e732000db9dce4aba71b4844ca9"
    "b16472214a095ad1ec64fce07e06e050af4d1621768f4215d2dba50db6ab533c"
    "3176e4c49bfac638f8b420b986d07c1b327b603e958fff4e8fa5f573248fa2c8"
    "1f708a5953e7303d5c9aa50ed1146bc635b1154a8229ddb0ce0b529b3fc352aa"
    "2e418fab82ab4c1bf3f0016a1ee3fd824840260c37d46e7eb3802008025c66b1"
    "31273b5d36a1a0fb42b1ec6baa5ee208a4e3ca31d1bb24be57812a18cf7f7dba"
    "c4f7060c0e5137f3793b0a542fd49c8b1f4443dc86a3b88ea7ba2972bb065100";

static const char sha256_hex[] = "ee463395615d0a657262c163b7e054082d9cc2d6893f578d9afe17a4a7a88b77";
static const char sha1_hex[] = "f3aff8bbd0bcf3066b377a73ef7484b65bbd0cbf";

static void test_verify(void)
{
    struct ccrsa_pub_ctx ctx;
    static const uint8_t exponent[] = {0x01, 0x00, 0x01};
    uint8_t mod[CCRSA_MAX_MODULUS_BYTES];
    uint8_t sig[CCRSA_MAX_MODULUS_BYTES];
    uint8_t bad[CCRSA_MAX_MODULUS_BYTES];
    uint8_t digest256[32];
    uint8_t digest1[20];
    uint8_t digest_bad[32];
    size_t mod_len;
    size_t sig_len;

    mod_len = parse_hex(modulus_hex, mod, sizeof(mod));
    sig_len = parse_hex(sig_sha256_hex, sig, sizeof(sig));

    ok("modulus is 2048 bits", mod_len == 256);
    ok("signature is 256 bytes", sig_len == 256);
    ok("sha256 digest parses", parse_hex(sha256_hex, digest256, sizeof(digest256)) == 32);
    ok("sha1 digest parses", parse_hex(sha1_hex, digest1, sizeof(digest1)) == 20);

    ok("ctx init", ccrsa_pub_ctx_init(&ctx, 2048, mod, exponent, sizeof(exponent)) == 0);
    ok("ctx modulus length", ctx.modulus_len == 256);
    ok("ctx exponent length", ctx.exponent_len == 3);

    ok("verify sha256", ccrsa_verify_pkcs1v15(&ctx, ccsha256_di(), digest256, sig_len, sig) == 0);
    {
        uint8_t sig1[CCRSA_MAX_MODULUS_BYTES];
        size_t len1 = parse_hex(sig_sha1_hex, sig1, sizeof(sig1));

        ok("sha1 signature is 256 bytes", len1 == 256);
        ok("verify sha1", ccrsa_verify_pkcs1v15(&ctx, ccsha1_di(), digest1, len1, sig1) == 0);
        ok("sha1 signature under sha256 di rejected",
           ccrsa_verify_pkcs1v15(&ctx, ccsha256_di(), digest1, len1, sig1) != 0);
    }

    /* One flipped signature byte is no longer the ciphertext of EM. */
    memcpy(bad, sig, sig_len);
    bad[100] ^= 0x01;
    ok("flipped signature byte rejected",
       ccrsa_verify_pkcs1v15(&ctx, ccsha256_di(), digest256, sig_len, bad) != 0);

    /* s >= n: the modulus itself is out of range. */
    ok("signature equal to n rejected",
       ccrsa_verify_pkcs1v15(&ctx, ccsha256_di(), digest256, mod_len, mod) != 0);
    memset(bad, 0xff, sig_len);
    ok("all-ones signature rejected",
       ccrsa_verify_pkcs1v15(&ctx, ccsha256_di(), digest256, sig_len, bad) != 0);

    /* Wrong and truncated lengths. */
    ok("short signature rejected",
       ccrsa_verify_pkcs1v15(&ctx, ccsha256_di(), digest256, sig_len - 1, sig) != 0);
    ok("truncated signature rejected",
       ccrsa_verify_pkcs1v15(&ctx, ccsha256_di(), digest256, 200, sig) != 0);
    ok("empty signature rejected",
       ccrsa_verify_pkcs1v15(&ctx, ccsha256_di(), digest256, 0, sig) != 0);
    ok("long signature rejected",
       ccrsa_verify_pkcs1v15(&ctx, ccsha256_di(), digest256, sig_len + 1, sig) != 0);

    /* A digest that differs, an unknown digest and a small s (m = 1) all fail. */
    memcpy(digest_bad, digest256, sizeof(digest_bad));
    digest_bad[0] ^= 0x01;
    ok("wrong digest rejected",
       ccrsa_verify_pkcs1v15(&ctx, ccsha256_di(), digest_bad, sig_len, sig) != 0);
    ok("null digest info rejected",
       ccrsa_verify_pkcs1v15(&ctx, NULL, digest256, sig_len, sig) != 0);
    memset(bad, 0, sizeof(bad));
    bad[sig_len - 1] = 1;
    ok("m = 1 rejected (bad padding)",
       ccrsa_verify_pkcs1v15(&ctx, ccsha256_di(), digest256, sig_len, bad) != 0);

    /* init rejects keys that cannot fit or make no sense. */
    ok("init rejects 0 bits", ccrsa_pub_ctx_init(&ctx, 0, mod, exponent, 3) != 0);
    ok("init rejects 4097 bits", ccrsa_pub_ctx_init(&ctx, 4097, mod, exponent, 3) != 0);
    ok("init rejects empty exponent", ccrsa_pub_ctx_init(&ctx, 2048, mod, exponent, 0) != 0);
}

static void test_bn(void)
{
    /* 3^5 mod 7 = 5 over one big-endian limb. */
    {
        uint32_t dst[1];
        static const uint32_t base[1] = {3};
        static const uint32_t exp[1] = {5};
        static const uint32_t mod[1] = {7};

        ok("mod_exp 3^5 mod 7", ccbn_mod_exp(dst, base, exp, mod, 1) == 0 && dst[0] == 5);
    }
    /* 2^10 mod 1001 = 23. */
    {
        uint32_t dst[1];
        static const uint32_t base[1] = {2};
        static const uint32_t exp[1] = {10};
        static const uint32_t mod[1] = {1001};

        ok("mod_exp 2^10 mod 1001", ccbn_mod_exp(dst, base, exp, mod, 1) == 0 && dst[0] == 23);
    }
    /* x^0 mod n = 1. */
    {
        uint32_t dst[1];
        static const uint32_t base[1] = {12345};
        static const uint32_t exp[1] = {0};
        static const uint32_t mod[1] = {7};

        ok("mod_exp x^0 mod 7", ccbn_mod_exp(dst, base, exp, mod, 1) == 0 && dst[0] == 1);
    }
    /* dst may alias base. */
    {
        uint32_t x[1] = {3};
        static const uint32_t exp[1] = {5};
        static const uint32_t mod[1] = {7};

        ok("mod_exp aliasing", ccbn_mod_exp(x, x, exp, mod, 1) == 0 && x[0] == 5);
    }
    /* An even modulus has no Montgomery inverse and is refused. */
    {
        uint32_t dst[1];
        static const uint32_t base[1] = {3};
        static const uint32_t exp[1] = {5};
        static const uint32_t mod[1] = {8};

        ok("mod_exp rejects even modulus", ccbn_mod_exp(dst, base, exp, mod, 1) != 0);
    }
    ok("mod_exp rejects zero words", ccbn_mod_exp(NULL, NULL, NULL, NULL, 0) != 0);
}

int main(void)
{
    test_verify();
    test_bn();

    printf("libcc_kext_rsa: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
