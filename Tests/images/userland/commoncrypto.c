/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Every family of CommonCrypto's interface, called through libSystem: digests, HMAC,
 * CMAC, ciphers in each mode, key derivation, key wrapping, randomness, big numbers,
 * DH, RSA, EC, checksums and encodings. The answers are those of the RFC or NIST
 * publication named beside them; one without a name is OpenSSL's. What must be refused
 * is tried too.
 */

#include <CommonCrypto/CommonBigNum.h>
#include <CommonCrypto/CommonCMACSPI.h>
#include <CommonCrypto/CommonCrypto.h>
#include <CommonCrypto/CommonCryptorSPI.h>
#include <CommonCrypto/CommonDH.h>
#include <CommonCrypto/CommonDigestSPI.h>
#include <CommonCrypto/CommonECCryptor.h>
#include <CommonCrypto/CommonHMacSPI.h>
#include <CommonCrypto/CommonKeyDerivationSPI.h>
#include <CommonCrypto/CommonRSACryptor.h>
#include <CommonCrypto/CommonRandomSPI.h>
#include <CommonNumerics/CommonBaseXX.h>
#include <CommonNumerics/CommonCRC.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "check.h"

/* The largest thing written in hexadecimal below is the RSA key. */
struct bytes {
    size_t size;
    uint8_t at[640];
};

static uint8_t digit(char c)
{
    return (uint8_t)(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
}

static struct bytes hex(const char *text)
{
    struct bytes out = {.size = strlen(text) / 2};

    if (out.size > sizeof(out.at)) {
        abort();
    }
    for (size_t i = 0; i < out.size; i++) {
        out.at[i] = (uint8_t)(digit(text[2 * i]) << 4 | digit(text[2 * i + 1]));
    }
    return out;
}

static bool is(const void *data, size_t size, const char *text)
{
    struct bytes want = hex(text);

    return size == want.size && memcmp(data, want.at, size) == 0;
}

/* ---- digests, HMAC, CMAC ------------------------------------------------- */

static const struct {
    CCDigestAlgorithm algorithm;
    const char *abc;  /* its digest of "abc" */
    const char *hmac; /* RFC 2202 and RFC 4231, test case 2 */
} digests[] = {
    {kCCDigestMD2, "da853b0d3f88d99b30283a69e6ded6bb", NULL},
    {kCCDigestMD4, "a448017aaf21d8525fc10ae87aa6729d", NULL},
    {kCCDigestMD5, "900150983cd24fb0d6963f7d28e17f72", "750c783e6ab0b503eaa86e310a5db738"},
    {kCCDigestRMD160, "8eb208f7e05d987a9b044a8e98c6b087f15a0bfc", NULL},
    {kCCDigestSHA1, "a9993e364706816aba3e25717850c26c9cd0d89d",
     "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79"},
    {kCCDigestSHA224, "23097d223405d8228642a477bda255b32aadbce4bda0b3f7e36c9da7",
     "a30e01098bc6dbbf45690f3a7e9e6d0f8bbea2a39e6148008fd05e44"},
    {kCCDigestSHA256, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
     "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"},
    {kCCDigestSHA384,
     "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed"
     "8086072ba1e7cc2358baeca134c825a7",
     "af45d2e376484031617f78d2b58a6b1b9c7ef464f5a01b47e42ec3736322445e"
     "8e2240ca5e69e2c78b3239ecfab21649"},
    {kCCDigestSHA512,
     "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
     "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f",
     "164b7a7bfcf819e2e395fbe73b56e0a387bd64222e831fd610270cd7ea250554"
     "9758bf75c05a994a6d034f65f8f0e6fdcaeab1a34d4a6b4b636e070a38bce737"},
    {kCCDigestSHA3_224, "e642824c3f8cf24ad09234ee7d3c766fc9a3a5168d0c94ad73b46fdf", NULL},
    {kCCDigestSHA3_256, "3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532", NULL},
    {kCCDigestSHA3_384,
     "ec01498288516fc926459f58e2c6ad8df9b473cb0fc08c2596da7cf0e49be4b2"
     "98d88cea927ac7f539f1edf228376d25",
     NULL},
    {kCCDigestSHA3_512,
     "b751850b1a57168a5693cd924b6b096e08f621827444f70d884f5d0240d2712e"
     "10e116e9192af3c91a7ec57647e3934057340b4cf408d5a56592f8274eec53f0",
     NULL},
};

static void test_digests(void)
{
    uint8_t out[CC_SHA512_DIGEST_LENGTH];
    CC_SHA256_CTX sha256;
    CC_SHA1_CTX sha1;
    CC_SHA512_CTX sha512;

    for (size_t i = 0; i < sizeof(digests) / sizeof(digests[0]); i++) {
        CCDigestAlgorithm algorithm = digests[i].algorithm;
        size_t size = CCDigestGetOutputSize(algorithm);
        CCDigestRef ctx = CCDigestCreate(algorithm);

        CHECK(CCDigest(algorithm, (const uint8_t *)"abc", 3, out) == 0);
        CHECK(is(out, size, digests[i].abc));
        CHECK(ctx != NULL);
        CHECK(CCDigestUpdate(ctx, "a", 1) == 0 && CCDigestUpdate(ctx, "bc", 2) == 0);
        CHECK(CCDigestFinal(ctx, out) == 0 && is(out, size, digests[i].abc));
        CCDigestDestroy(ctx);
    }
    CHECK(is(CC_SHA256("abc", 3, out), CC_SHA256_DIGEST_LENGTH, digests[6].abc));
    CC_SHA1_Init(&sha1);
    CC_SHA1_Update(&sha1, "abc", 3);
    CHECK(CC_SHA1_Final(out, &sha1) == 1 && is(out, CC_SHA1_DIGEST_LENGTH, digests[4].abc));
    CC_SHA256_Init(&sha256);
    CC_SHA256_Update(&sha256, "abc", 3);
    CHECK(CC_SHA256_Final(out, &sha256) == 1);
    CHECK(is(out, CC_SHA256_DIGEST_LENGTH, digests[6].abc));
    CC_SHA512_Init(&sha512);
    CC_SHA512_Update(&sha512, "abc", 3);
    CHECK(CC_SHA512_Final(out, &sha512) == 1);
    CHECK(is(out, CC_SHA512_DIGEST_LENGTH, digests[8].abc));
    CHECK(CCDigestCreate(kCCDigestNone) == NULL);
}

static void test_macs(void)
{
    static const char data[] = "what do ya want for nothing?";
    static const struct {
        CCHmacAlgorithm algorithm;
        size_t digest; /* in the table above */
    } old[] = {{kCCHmacAlgMD5, 2},    {kCCHmacAlgSHA1, 4},   {kCCHmacAlgSHA224, 5},
               {kCCHmacAlgSHA256, 6}, {kCCHmacAlgSHA384, 7}, {kCCHmacAlgSHA512, 8}};
    /* RFC 4493, section 4, example 2 */
    struct bytes key = hex("2b7e151628aed2a6abf7158809cf4f3c");
    struct bytes block = hex("6bc1bee22e409f96e93d7e117393172a");
    CCCmacContextPtr cmac;
    uint8_t out[CC_SHA512_DIGEST_LENGTH], again[CC_SHA512_DIGEST_LENGTH];

    for (size_t i = 0; i < sizeof(old) / sizeof(old[0]); i++) {
        const char *want = digests[old[i].digest].hmac;
        CCHmacContext ctx;

        CCHmac(old[i].algorithm, "Jefe", 4, data, sizeof(data) - 1, out);
        CHECK(is(out, strlen(want) / 2, want));
        CCHmacInit(&ctx, old[i].algorithm, "Jefe", 4);
        CCHmacUpdate(&ctx, data, 5);
        CCHmacUpdate(&ctx, data + 5, sizeof(data) - 6);
        CCHmacFinal(&ctx, out);
        CHECK(is(out, strlen(want) / 2, want));
    }
    /* A context made for any digest, SHA-3 included, and a copy of it. */
    for (size_t i = 0; i < sizeof(digests) / sizeof(digests[0]); i++) {
        CCHmacContextRef ctx = CCHmacCreate(digests[i].algorithm, "Jefe", 4), copy;

        CHECK(ctx != NULL);
        CCHmacUpdate(ctx, data, 5);
        copy = CCHmacClone(ctx);
        CHECK(copy != NULL);
        CCHmacUpdate(ctx, data + 5, sizeof(data) - 6);
        CCHmacUpdate(copy, data + 5, sizeof(data) - 6);
        CCHmacFinal(ctx, out);
        CCHmacFinal(copy, again);
        CHECK(memcmp(out, again, CCHmacOutputSizeFromRef(ctx)) == 0);
        CHECK(digests[i].hmac == NULL || is(out, CCHmacOutputSizeFromRef(ctx), digests[i].hmac));
        CCHmacDestroy(ctx);
        CCHmacDestroy(copy);
    }

    CCAESCmac(key.at, block.at, block.size, out);
    CHECK(is(out, CC_CMACAES_OUTPUT_LENGTH, "070a16b46b4d4144f79bdd9dd04a287c"));
    cmac = CCAESCmacCreate(key.at, key.size);
    CHECK(cmac != NULL && CCAESCmacOutputSizeFromContext(cmac) == CC_CMACAES_OUTPUT_LENGTH);
    CCAESCmacUpdate(cmac, block.at, 7);
    CCAESCmacUpdate(cmac, block.at + 7, block.size - 7);
    CCAESCmacFinal(cmac, out);
    CHECK(is(out, CC_CMACAES_OUTPUT_LENGTH, "070a16b46b4d4144f79bdd9dd04a287c"));
    CCAESCmacDestroy(cmac);
}

/* ---- ciphers ------------------------------------------------------------- */

#define AES_KEY "2b7e151628aed2a6abf7158809cf4f3c"
#define AES_IV "000102030405060708090a0b0c0d0e0f"
#define TWO_BLOCKS "6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51"
#define ONE_BLOCK "6bc1bee22e409f96e93d7e117393172a"

static const struct {
    CCAlgorithm algorithm;
    CCMode mode;
    const char *key, *iv, *plain, *cipher;
} ciphers[] = {
    /* NIST SP 800-38A, appendix F */
    {kCCAlgorithmAES, kCCModeECB, AES_KEY, NULL, TWO_BLOCKS,
     "3ad77bb40d7a3660a89ecaf32466ef97f5d3d58503b9699de785895a96fdbaaf"},
    {kCCAlgorithmAES, kCCModeCBC, AES_KEY, AES_IV, TWO_BLOCKS,
     "7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2"},
    {kCCAlgorithmAES, kCCModeCFB, AES_KEY, AES_IV, TWO_BLOCKS,
     "3b3fd92eb72dad20333449f8e83cfb4ac8a64537a0b3a93fcde3cdad9f1ce58b"},
    {kCCAlgorithmAES, kCCModeCFB8, AES_KEY, AES_IV, TWO_BLOCKS,
     "3b79424c9c0dd436bace9e0ed4586a4f32b9ded50ae3ba69d472e88267fb5052"},
    {kCCAlgorithmAES, kCCModeOFB, AES_KEY, AES_IV, TWO_BLOCKS,
     "3b3fd92eb72dad20333449f8e83cfb4a7789508d16918f03f53c52dac54ed825"},
    {kCCAlgorithmAES, kCCModeCTR, AES_KEY, "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff", TWO_BLOCKS,
     "874d6191b620e3261bef6864990db6ce9806f66b7970fdff8617187bb9fffdff"},
    {kCCAlgorithmDES, kCCModeCBC, "0123456789abcdef", "1234567890abcdef", ONE_BLOCK,
     "7f48a8d3d60494dd359970dca49cb3b1"},
    {kCCAlgorithm3DES, kCCModeCBC, "0123456789abcdef23456789abcdef01456789abcdef0123",
     "1234567890abcdef", ONE_BLOCK, "9d50047a85efb2057a51e45711dae039"},
    {kCCAlgorithmCAST, kCCModeCBC, AES_KEY, "1234567890abcdef", ONE_BLOCK,
     "3f91fa92d52ae5c7fd773d51e06d92f9"},
    {kCCAlgorithmBlowfish, kCCModeCBC, AES_KEY, "1234567890abcdef", ONE_BLOCK,
     "d732ce51b161311fb1bcfef6ee593e7a"},
    {kCCAlgorithmRC2, kCCModeCBC, AES_KEY, "1234567890abcdef", ONE_BLOCK,
     "6eee37fa533c5996738a498490890115"},
    {kCCAlgorithmRC4, kCCModeRC4, AES_KEY, NULL, ONE_BLOCK, "eb0946de45304911a216947f73ae71cd"},
};

/* The input in pieces of 1, 2, 3... bytes through one cryptor. */
static bool crypt_is(CCOperation operation, size_t which, const char *from, const char *to)
{
    struct bytes in = hex(from), key = hex(ciphers[which].key);
    struct bytes iv = hex(ciphers[which].iv != NULL ? ciphers[which].iv : "");
    CCCryptorRef cryptor = NULL;
    uint8_t out[80];
    size_t at = 0, moved = 0, piece = 1;
    bool ok;

    if (CCCryptorCreateWithMode(
            operation, ciphers[which].mode, ciphers[which].algorithm, ccNoPadding,
            ciphers[which].iv != NULL ? iv.at : NULL, key.at, key.size, NULL, 0, 0,
            ciphers[which].mode == kCCModeCTR ? kCCModeOptionCTR_BE : 0, &cryptor) != kCCSuccess) {
        return false;
    }
    ok = true;
    for (size_t i = 0; i < in.size && ok; i += piece, piece++) {
        if (piece > in.size - i) {
            piece = in.size - i;
        }
        ok = CCCryptorUpdate(cryptor, in.at + i, piece, out + at, sizeof(out) - at, &moved) ==
             kCCSuccess;
        at += moved;
    }
    ok = ok && CCCryptorFinal(cryptor, out + at, sizeof(out) - at, &moved) == kCCSuccess;
    CCCryptorRelease(cryptor);
    return ok && is(out, at + moved, to);
}

static void test_ciphers(void)
{
    struct bytes key = hex(AES_KEY), iv = hex(AES_IV), text = hex(TWO_BLOCKS);
    struct bytes des = hex("0123456789abcdef");
    uint8_t sealed[96], opened[96];
    CCCryptorRef xts = NULL;
    size_t size, back;

    for (size_t i = 0; i < sizeof(ciphers) / sizeof(ciphers[0]); i++) {
        CHECK(crypt_is(kCCEncrypt, i, ciphers[i].plain, ciphers[i].cipher));
        CHECK(crypt_is(kCCDecrypt, i, ciphers[i].cipher, ciphers[i].plain));
    }

    /* IEEE Std 1619, vector 2: XTS takes a data unit and its number in one call. */
    CHECK(CCCryptorCreateWithMode(kCCBoth, kCCModeXTS, kCCAlgorithmAES, ccNoPadding, NULL,
                                  hex("11111111111111111111111111111111").at, 16,
                                  hex("22222222222222222222222222222222").at, 16, 0, 0,
                                  &xts) == kCCSuccess);
    memset(opened, 0x44, 32);
    CHECK(CCCryptorEncryptDataBlock(xts, hex("33333333330000000000000000000000").at, opened, 32,
                                    sealed) == kCCSuccess);
    CHECK(is(sealed, 32, "c454185e6a16936e39334038acef838bfb186fff7480adc4289382ecd6d394f0"));
    CHECK(CCCryptorDecryptDataBlock(xts, hex("33333333330000000000000000000000").at, sealed, 32,
                                    sealed) == kCCSuccess &&
          memcmp(sealed, opened, 32) == 0);
    CCCryptorRelease(xts);

    /* One call, PKCS #7 padding, every length around a block. */
    for (size_t length = 0; length <= 32; length++) {
        CHECK(CCCrypt(kCCEncrypt, kCCAlgorithmAES, kCCOptionPKCS7Padding, key.at, key.size, iv.at,
                      text.at, length, sealed, sizeof(sealed), &size) == kCCSuccess);
        CHECK(size == length / 16 * 16 + 16);
        CHECK(CCCrypt(kCCDecrypt, kCCAlgorithmAES, kCCOptionPKCS7Padding, key.at, key.size, iv.at,
                      sealed, size, opened, sizeof(opened), &back) == kCCSuccess);
        CHECK(back == length && memcmp(opened, text.at, length) == 0);
    }
    CHECK(CCCrypt(kCCEncrypt, kCCAlgorithmAES, kCCOptionPKCS7Padding, key.at, key.size, iv.at,
                  text.at, 32, sealed, 47, &size) == kCCBufferTooSmall &&
          size == 48);
    CHECK(CCCrypt(kCCEncrypt, kCCAlgorithmAES, 0, key.at, 15, iv.at, text.at, 32, sealed,
                  sizeof(sealed), &size) == kCCKeySizeError);
    CHECK(CCCrypt(kCCEncrypt, kCCAlgorithmAES, 0, key.at, key.size, iv.at, text.at, 31, sealed,
                  sizeof(sealed), &size) == kCCAlignmentError);

    CHECK(CCDesIsWeakKey(des.at, des.size) == kCCSuccess);
    memset(opened, 0, 8);
    CCDesCBCCksum(hex(ONE_BLOCK).at, sealed, 16, des.at, des.size, hex("1234567890abcdef").at);
    CHECK(is(sealed, 8, "359970dca49cb3b1"));
    CCDesSetOddParity(opened, 8);
    CHECK(is(opened, 8, "0101010101010101"));
    CHECK(CCDesIsWeakKey(opened, 8) != kCCSuccess);
}

static void test_authenticated_ciphers(void)
{
    /* McGrew and Viega, "The Galois/Counter Mode of Operation", test case 4 */
    struct bytes key = hex("feffe9928665731c6d6a8f9467308308");
    struct bytes iv = hex("cafebabefacedbaddecaf888");
    struct bytes aad = hex("feedfacedeadbeeffeedfacedeadbeefabaddad2");
    struct bytes plain = hex("d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a72"
                             "1c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39");
    static const char cipher[] = "42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e"
                                 "21d514b25466931c7d8f6a5aac84aa051ba30b396a0aac973d58e091";
    static const char gcm_tag[] = "5bc94fbc3221a5db94fae95ae7121a47";
    struct bytes nonce, sealed;
    CCCryptorRef cryptor = NULL;
    uint8_t out[128], tag[16], back[128];
    size_t size;

    CHECK(CCCryptorGCMOneshotEncrypt(kCCAlgorithmAES, key.at, key.size, iv.at, iv.size, aad.at,
                                     aad.size, plain.at, plain.size, out, tag, 16) == kCCSuccess);
    CHECK(is(out, plain.size, cipher) && is(tag, 16, gcm_tag));
    CHECK(CCCryptorGCMOneshotDecrypt(kCCAlgorithmAES, key.at, key.size, iv.at, iv.size, aad.at,
                                     aad.size, out, plain.size, back, tag, 16) == kCCSuccess);
    CHECK(memcmp(back, plain.at, plain.size) == 0);
    tag[15] ^= 1;
    CHECK(CCCryptorGCMOneshotDecrypt(kCCAlgorithmAES, key.at, key.size, iv.at, iv.size, aad.at,
                                     aad.size, out, plain.size, back, tag, 16) != kCCSuccess);

    CHECK(CCCryptorCreateWithMode(kCCEncrypt, kCCModeGCM, kCCAlgorithmAES, ccNoPadding, NULL,
                                  key.at, key.size, NULL, 0, 0, 0, &cryptor) == kCCSuccess);
    CHECK(CCCryptorGCMSetIV(cryptor, iv.at, iv.size) == kCCSuccess);
    CHECK(CCCryptorGCMAddAAD(cryptor, aad.at, aad.size) == kCCSuccess);
    CHECK(CCCryptorGCMEncrypt(cryptor, plain.at, 21, out) == kCCSuccess);
    CHECK(CCCryptorGCMEncrypt(cryptor, plain.at + 21, plain.size - 21, out + 21) == kCCSuccess);
    CHECK(CCCryptorGCMFinalize(cryptor, tag, 16) == kCCSuccess);
    CHECK(is(out, plain.size, cipher) && is(tag, 16, gcm_tag));
    CCCryptorRelease(cryptor);

    /* NIST SP 800-38C, example 1 */
    key = hex("404142434445464748494a4b4c4d4e4f");
    CHECK(CCCryptorCreateWithMode(kCCEncrypt, kCCModeCCM, kCCAlgorithmAES, ccNoPadding, NULL,
                                  key.at, key.size, NULL, 0, 0, 0, &cryptor) == kCCSuccess);
    CHECK(CCCryptorAddParameter(cryptor, kCCDataSize, NULL, 4) == kCCSuccess);
    CHECK(CCCryptorAddParameter(cryptor, kCCMacSize, NULL, 4) == kCCSuccess);
    CHECK(CCCryptorAddParameter(cryptor, kCCParameterIV, hex("10111213141516").at, 7) ==
          kCCSuccess);
    CHECK(CCCryptorAddParameter(cryptor, kCCParameterAuthData, hex("0001020304050607").at, 8) ==
          kCCSuccess);
    CHECK(CCCryptorUpdate(cryptor, hex("20212223").at, 4, out, sizeof(out), &size) == kCCSuccess);
    CHECK(is(out, size, "7162015b"));
    CHECK(CCCryptorFinal(cryptor, out, sizeof(out), &size) == kCCSuccess);
    size = 4;
    CHECK(CCCryptorGetParameter(cryptor, kCCParameterAuthTag, tag, &size) == kCCSuccess);
    CHECK(is(tag, size, "4dac255d"));
    CCCryptorRelease(cryptor);

    /* RFC 8439, sections 2.4.2 and 2.8.2 */
    key = hex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
    nonce = hex("000000000000004a00000000");
    CHECK(CCCryptorChaCha20(key.at, key.size, nonce.at, nonce.size, 1, "Ladies and Gentl", 16,
                            out) == kCCSuccess);
    CHECK(is(out, 16, "6e2e359a2568f98041ba0728dd0d6981"));
    key = hex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
    nonce = hex("070000004041424344454647");
    aad = hex("50515253c0c1c2c3c4c5c6c7");
    sealed =
        hex("d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d63dbea45e8ca9671282"
            "fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b3692ddbd7f2d778b8c9803aee328091b58fa"
            "b324e4fad675945585808b4831d7bc3ff4def08e4b7a9de576d26586cec64b6116");
    memcpy(tag, hex("1ae10b594f09e26a7e902ecbd0600691").at, 16);
    CHECK(CCCryptorChaCha20Poly1305OneshotDecrypt(key.at, key.size, nonce.at, nonce.size, aad.at,
                                                  aad.size, sealed.at, sealed.size, back, tag,
                                                  16) == kCCSuccess);
    CHECK(memcmp(back, "Ladies and Gentlemen of the class of '99", 40) == 0);
    CHECK(CCCryptorChaCha20Poly1305OneshotEncrypt(key.at, key.size, nonce.at, nonce.size, aad.at,
                                                  aad.size, back, sealed.size, out, tag,
                                                  16) == kCCSuccess &&
          memcmp(out, sealed.at, sealed.size) == 0);
    CHECK(is(tag, 16, "1ae10b594f09e26a7e902ecbd0600691"));
    sealed.at[0] ^= 1;
    CHECK(CCCryptorChaCha20Poly1305OneshotDecrypt(key.at, key.size, nonce.at, nonce.size, aad.at,
                                                  aad.size, sealed.at, sealed.size, back, tag,
                                                  16) != kCCSuccess);
}

/* ---- keys from keys ------------------------------------------------------ */

static void test_key_derivation(void)
{
    CCKDFParametersRef parameters = NULL;
    uint8_t secret[32], out[40], prk[32];

    for (size_t i = 0; i < sizeof(secret); i++) {
        secret[i] = (uint8_t)i;
    }
    /* RFC 6070, test vector 3 */
    CHECK(CCKeyDerivationPBKDF(kCCPBKDF2, "password", 8, (const uint8_t *)"salt", 4,
                               kCCPRFHmacAlgSHA1, 4096, out, 20) == kCCSuccess);
    CHECK(is(out, 20, "4b007901b765489abead49d926f721d065a429c1"));
    CHECK(CCKeyDerivationPBKDF(kCCPBKDF2, "password", 8, (const uint8_t *)"salt", 4,
                               kCCPRFHmacAlgSHA1, 0, out, 20) != kCCSuccess);
    CHECK(CCCalibratePBKDF(kCCPBKDF2, 8, 4, kCCPRFHmacAlgSHA256, 32, 1) > 0);

    CHECK(CCKDFParametersCreatePbkdf2(&parameters, 4096, "salt", 4) == kCCSuccess);
    CHECK(CCDeriveKey(parameters, kCCDigestSHA256, "password", 8, out, 32) == kCCSuccess);
    CHECK(is(out, 32, "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a"));
    CCKDFParametersDestroy(parameters);

    CHECK(CCKDFParametersCreateHkdf(&parameters, "salt", 4, "info", 4) == kCCSuccess);
    CHECK(CCDeriveKey(parameters, kCCDigestSHA256, secret, 32, out, 40) == kCCSuccess);
    CHECK(is(out, 40,
             "64cc2a23b7a1da4310420350405fdf5d632cb9bda3700d753e96cbcfeb81d4496259e7075d6da9d2"));
    CHECK(CCHKDFExtract(parameters, kCCDigestSHA256, secret, 32, prk, 32) == kCCSuccess);
    CHECK(is(prk, 32, "b5f68c62b280afbf6ed017e167cbca5949c805e7afb7edb8718f6e4157474326"));
    memset(out, 0, sizeof(out));
    CHECK(CCHKDFExpand(parameters, kCCDigestSHA256, prk, 32, out, 40) == kCCSuccess);
    CHECK(is(out, 40,
             "64cc2a23b7a1da4310420350405fdf5d632cb9bda3700d753e96cbcfeb81d4496259e7075d6da9d2"));
    CCKDFParametersDestroy(parameters);

    CHECK(CCKDFParametersCreateAnsiX963(&parameters, "info", 4) == kCCSuccess);
    CHECK(CCDeriveKey(parameters, kCCDigestSHA256, secret, 32, out, 40) == kCCSuccess);
    CHECK(is(out, 40,
             "d652db03b5ad319001e98864fd76139bff0e0dc2f17cabeb9e5e6393c9ed7deed5651a221d677054"));
    CCKDFParametersDestroy(parameters);

    CHECK(CCKDFParametersCreateCtrHmac(&parameters, "label", 5, "context", 7) == kCCSuccess);
    CHECK(CCDeriveKey(parameters, kCCDigestSHA256, secret, 32, out, 40) == kCCSuccess);
    CHECK(is(out, 40,
             "c5115a8e2c9cf655fabbfecbe725e440a9838838f5b46130c654f368f780edd650d532c0fdeb6a35"));
    CCKDFParametersDestroy(parameters);
}

static void test_key_wrapping(void)
{
    /* RFC 3394, section 4.1 */
    struct bytes kek = hex("000102030405060708090a0b0c0d0e0f");
    struct bytes key = hex("00112233445566778899aabbccddeeff");
    uint8_t wrapped[24], out[16];
    size_t size = sizeof(wrapped), back = sizeof(out);

    CHECK(CCSymmetricWrappedSize(kCCWRAPAES, 16) == 24);
    CHECK(CCSymmetricUnwrappedSize(kCCWRAPAES, 24) == 16);
    CHECK(CCSymmetricKeyWrap(kCCWRAPAES, CCrfc3394_iv, CCrfc3394_ivLen, kek.at, kek.size, key.at,
                             key.size, wrapped, &size) == kCCSuccess);
    CHECK(is(wrapped, size, "1fa68b0a8112b447aef34bd8fb5a7b829d3e862371d2cfe5"));
    CHECK(CCSymmetricKeyUnwrap(kCCWRAPAES, CCrfc3394_iv, CCrfc3394_ivLen, kek.at, kek.size, wrapped,
                               size, out, &back) == kCCSuccess);
    CHECK(back == 16 && memcmp(out, key.at, 16) == 0);
    wrapped[9] ^= 4;
    back = sizeof(out);
    CHECK(CCSymmetricKeyUnwrap(kCCWRAPAES, CCrfc3394_iv, CCrfc3394_ivLen, kek.at, kek.size, wrapped,
                               size, out, &back) != kCCSuccess);
}

/* ---- randomness ---------------------------------------------------------- */

static void test_randomness(void)
{
    uint8_t a[32], b[32], from_child[32];
    uint64_t number = 0;
    bool below = true;
    int ends[2], status = 0;
    pid_t child;

    memset(a, 0, sizeof(a));
    memset(b, 0, sizeof(b));
    CHECK(CCRandomGenerateBytes(a, sizeof(a)) == kCCSuccess);
    CHECK(CCRandomCopyBytes(kCCRandomDefault, b, sizeof(b)) == kCCSuccess);
    CHECK(memcmp(a, b, sizeof(a)) != 0);
    for (size_t i = 0; i < 1000; i++) {
        below = below && CCRandomUniform(1000, &number) == kCCSuccess && number < 1000;
    }
    CHECK(below);

    /* A child must not give the bytes its parent will. */
    CHECK(pipe(ends) == 0);
    child = fork();
    if (child == 0) {
        bool ok = CCRandomGenerateBytes(b, sizeof(b)) == kCCSuccess &&
                  write(ends[1], b, sizeof(b)) == (ssize_t)sizeof(b);
        _exit(ok ? 0 : 1);
    }
    CHECK(child > 0 && waitpid(child, &status, 0) == child && status == 0);
    CHECK(CCRandomGenerateBytes(a, sizeof(a)) == kCCSuccess);
    CHECK(status == 0 && read(ends[0], from_child, sizeof(from_child)) == 32);
    CHECK(memcmp(a, from_child, sizeof(a)) != 0);
    close(ends[0]);
    close(ends[1]);
}

/* ---- numbers and DH ------------------------------------------------------ */

static void test_numbers(void)
{
    CCStatus status = kCCSuccess;
    CCBigNumRef a = CCBigNumFromHexString(&status, "123456789abcdef0123456789abcdef");
    CCBigNumRef e = CCBigNumFromHexString(&status, "10001");
    CCBigNumRef p = CCBigNumFromDecimalString(&status, "170141183460469231731687303715884105727");
    CCBigNumRef r = CCCreateBigNum(&status), q = CCCreateBigNum(&status);
    CCBigNumRef want = CCBigNumFromHexString(&status, "1b607a6fa7d1eae805c59acfa39b737e");
    uint32_t small = 0;
    uint8_t out[16];
    char *text;

    CHECK(status == kCCSuccess && a != NULL && e != NULL && p != NULL && r != NULL && q != NULL &&
          want != NULL);
    CHECK(CCBigNumModExp(r, a, e, p) == kCCSuccess && CCBigNumCompare(r, want) == 0);
    CHECK(CCBigNumBitCount(p) == 127 && CCBigNumByteCount(p) == 16);
    CHECK(CCBigNumIsPrime(&status, p) && !CCBigNumIsPrime(&status, a));
    CHECK(CCBigNumModI(&small, p, 1000003) == kCCSuccess && small == 1512);
    text = CCBigNumToDecimalString(&status, p);
    CHECK(text != NULL && strcmp(text, "170141183460469231731687303715884105727") == 0);
    free(text);
    CHECK(CCBigNumToData(&status, p, out) == 16 && is(out, 16, "7fffffffffffffffffffffffffffffff"));
    /* a = q p + r again */
    CHECK(CCBigNumMul(want, a, e) == kCCSuccess && CCBigNumDiv(q, r, want, p) == kCCSuccess);
    CHECK(CCBigNumMul(q, q, p) == kCCSuccess && CCBigNumAdd(q, q, r) == kCCSuccess);
    CHECK(CCBigNumCompare(q, want) == 0);
    CHECK(CCBigNumSub(q, q, want) == kCCSuccess && CCBigNumIsZero(&status, q));
    CHECK(CCBigNumLeftShift(r, e, 77) == kCCSuccess && CCBigNumZeroLSBCount(r) == 77);
    CCBigNumFree(q);
    q = CCBigNumCreateRandom(&status, 200, 200, 0);
    CHECK(q != NULL && CCBigNumBitCount(q) <= 200);
    CCBigNumFree(a);
    CCBigNumFree(e);
    CCBigNumFree(p);
    CCBigNumFree(r);
    CCBigNumFree(q);
    CCBigNumFree(want);
}

static void test_dh(void)
{
    CCDHRef a = CCDHCreate(kCCDHRFC3526Group5), b = CCDHCreate(kCCDHRFC3526Group5);
    uint8_t of_a[192], of_b[192], one[192] = {0}, two[192] = {1};
    size_t a_size = sizeof(of_a), b_size = sizeof(of_b), size = sizeof(one), other = sizeof(two);

    CHECK(a != NULL && b != NULL);
    CHECK(CCDHGenerateKey(a, of_a, &a_size) == 0 && CCDHGenerateKey(b, of_b, &b_size) == 0);
    CHECK(CCDHComputeKey(one, &size, of_b, b_size, a) == 0);
    CHECK(CCDHComputeKey(two, &other, of_a, a_size, b) == 0);
    CHECK(size == other && memcmp(one, two, size) == 0);
    /* The public value 1 makes every secret 1. */
    size = sizeof(one);
    CHECK(CCDHComputeKey(one, &size, "\1", 1, a) != 0);
    CCDHRelease(a);
    CCDHRelease(b);
}

/* ---- RSA ----------------------------------------------------------------- */

/* A key of OpenSSL's, and its PKCS #1 v1.5 signature with SHA-256 of "abc". */
static const char rsa_key[] =
    "3082025c02010002818100d0a307cce55d44b7b17782ab69db314fceea3c93fdbcbf34f091857649a57a0afd"
    "a91f30e05e83d0839fd5f51e0713547c7c2589a0468d2dd0b984ff862d26290e1be6899075a95d5d5c7a7f13"
    "e5b6a43f0b656389d76f484bc4eef780176c9c6208060ad7f40297b0d3608e532c13d74ec3c12058ff7b02e1"
    "5e623fa37fa19f02030100010281807c65f8acaec5a1c7754530e04bc9a9e9501251f45b8242efa9d0daa6e0"
    "da8d9e2808c2d43db39d1ca29e96d0040b6bf7201255bf6d95237081d75bf98f6334308aa045992cb402040f"
    "a9d743245e40c2ab7162963743ecf367e971eb0dbed48f0d87e30e0f8a778f4135218c468dd3f2390926d997"
    "bd72d7d37b011adfefbc21024100f1765be5205da14c102375f3a2126b35003ad596bbcf9f45cac9badf9149"
    "b2390ba0c75fbb06f3c23caa46e1da45f6221290dd0688af827bbd0fb9062651dc13024100dd32bc07a994a5"
    "74d8417d36c05a8875f3ddf72ec6427c217fc52eaa6c4331089320c658cfab508ba78bf47aa7bd81f16c21e9"
    "23f6e4973161f9e20683447dc5024025757e261a924bee97e6586b166e931122dafdbda79f3b0f41b96ff334"
    "ffe0d536b7979683563dc49952b5325e815200d12e860b7872f9e4265d650fce2c0edf02405524542ff6dc5a"
    "9b912a14126113f7f6bef9af4d77cedb8ce16b7abcea932a6a8c874f119c4deae0f68aee7dcfd7280f4f79f6"
    "0d7bd91d414adf2e5b2767d3a9024100aeba0efaea07dbf1aab5bc8ffca6bfbfbbfedfd4d562794fdf16833d"
    "a426ebfca16811bb743b25fdabfa6d6ad24e6b1c2d4b332460093ec0f80f8f5876f678a3";
static const char rsa_signature[] =
    "4b894a326c7e5b929c655f796e1d4c8f00684ffc0681cb137f8b7bd9ae98bbed1de6955afd99a5665e1b1640"
    "94ceb01ef0b88be6d357ffb73953652d282cfd511ce286e4ce955664f499848d232674c1606a9746172789d0"
    "b79973d5c1637ca7aaab86a145d38abb1984f9233127a29d8cec5370a8cd1cac72ec12b88ca452aa";

static void test_rsa(void)
{
    struct bytes file = hex(rsa_key), digest = hex(digests[6].abc), key;
    CCRSACryptorRef private = NULL, public = NULL, other = NULL;
    uint8_t out[256], back[256], modulus[256], exponent[8];
    size_t size = sizeof(out), modulus_size = sizeof(modulus), exponent_size = sizeof(exponent);
    size_t p_size = 0, q_size = 0;

    CHECK(CCRSACryptorImport(file.at, file.size, &private) == kCCSuccess);
    CHECK(CCRSAGetKeyType(private) == ccRSAKeyPrivate && CCRSAGetKeySize(private) == 1024);
    public = CCRSACryptorCreatePublicKeyFromPrivateKey(private);
    CHECK(public != NULL && CCRSAGetKeyType(public) == ccRSAKeyPublic);

    CHECK(CCRSACryptorSign(private, ccPKCS1Padding, digest.at, digest.size, kCCDigestSHA256, 0, out,
                           &size) == kCCSuccess);
    CHECK(is(out, size, rsa_signature));
    CHECK(CCRSACryptorVerify(public, ccPKCS1Padding, digest.at, digest.size, kCCDigestSHA256, 0,
                             out, size) == kCCSuccess);
    out[size - 1] ^= 1;
    CHECK(CCRSACryptorVerify(public, ccPKCS1Padding, digest.at, digest.size, kCCDigestSHA256, 0,
                             out, size) != kCCSuccess);

    size = sizeof(out);
    CHECK(CCRSACryptorSign(private, ccRSAPSSPadding, digest.at, digest.size, kCCDigestSHA256, 32,
                           out, &size) == kCCSuccess);
    CHECK(CCRSACryptorVerify(public, ccRSAPSSPadding, digest.at, digest.size, kCCDigestSHA256, 32,
                             out, size) == kCCSuccess);
    digest.at[0] ^= 1;
    CHECK(CCRSACryptorVerify(public, ccRSAPSSPadding, digest.at, digest.size, kCCDigestSHA256, 32,
                             out, size) != kCCSuccess);
    digest.at[0] ^= 1;

    size = sizeof(back);
    CHECK(CCRSACryptorExport(private, file.at, &file.size) == kCCSuccess);
    CHECK(is(file.at, file.size, rsa_key));
    file.at[file.size / 2] ^= 1;
    CHECK(CCRSACryptorImport(file.at, file.size, &other) != kCCSuccess);
    CHECK(CCRSACryptorImport(file.at, 20, &other) != kCCSuccess);
    CCRSACryptorRelease(private);
    CCRSACryptorRelease(public);

    /* A new key, whose public half travels as its components. */
    CHECK(CCRSACryptorGeneratePair(2048, 65537, &public, &private) == kCCSuccess);
    CHECK(CCRSAGetKeySize(public) == 2048);
    CHECK(CCRSAGetKeyComponents(public, modulus, &modulus_size, exponent, &exponent_size, NULL,
                                &p_size, NULL, &q_size) == kCCSuccess);
    CHECK(modulus_size == 256 && is(exponent, exponent_size, "010001"));
    CHECK(CCRSACryptorCreateFromData(ccRSAKeyPublic, modulus, modulus_size, exponent, exponent_size,
                                     NULL, 0, NULL, 0, &other) == kCCSuccess);
    for (CCAsymmetricPadding padding = ccPKCS1Padding; padding <= ccOAEPPadding; padding++) {
        key = hex(AES_KEY);
        size = sizeof(out);
        CHECK(CCRSACryptorEncrypt(other, padding, key.at, key.size, out, &size, "tag", 3,
                                  kCCDigestSHA256) == kCCSuccess);
        CHECK(size == 256);
        size = sizeof(back);
        CHECK(CCRSACryptorDecrypt(private, padding, out, 256, back, &size, "tag", 3,
                                  kCCDigestSHA256) == kCCSuccess);
        CHECK(is(back, size, AES_KEY));
    }
    size = sizeof(back);
    CHECK(CCRSACryptorDecrypt(private, ccOAEPPadding, out, 256, back, &size, "gat", 3,
                              kCCDigestSHA256) != kCCSuccess);
    CCRSACryptorRelease(other);
    CCRSACryptorRelease(private);
    CCRSACryptorRelease(public);
}

/* ---- EC ------------------------------------------------------------------ */

static void test_ec(void)
{
    static const size_t curves[] = {192, 224, 256, 384, 521};
    /* RFC 6979, section A.2.5, SHA-256 of "sample" */
    struct bytes signer = hex("0460fed4ba255a9d31c961eb74c6356d68c049b8923b61fa6ce669622e60f29fb6"
                              "7903fe1008b8bc99a41ae9e95628bc64f2f1b20c2d7e9f5177a3c294d4462299");
    struct bytes signature =
        hex("3046022100efd48b2aacb6a8fd1140dd9cd45e81d69d2c877b56aaf991c34d0ea8"
            "4eaf3716022100f7cb1c942d657c41d436c7a1b6e29f65f3e900dbb9aff4064dc4"
            "ab2f843acda8");
    /* RFC 5903, section 8.1 */
    struct bytes mine = hex("04dad0b65394221cf9b051e1feca5787d098dfe637fc90b9ef945d0c3772581180"
                            "5271a0461cdb8252d61f1c456fa3e59ab1f45b33accf5f58389e0577b8990bb3"
                            "c88f01f510d9ac3f70a292daa2316de544e9aab8afe84049c62a9c57862d1433");
    struct bytes theirs = hex("04d12dfb5289c8d4f81208b70270398c342296970a0bccb74c736fc7554494bf63"
                              "56fbf3ca366cc23e8157854c13c58d6aac23f046ada30f8353e74f33039872ab");
    /* RFC 9380, section J.1.1, the empty message */
    static const char dst[] = "QUUX-V01-CS02-with-P256_XMD:SHA-256_SSWU_RO_";
    CCECCryptorRef private = NULL, public = NULL, point = NULL, back = NULL;
    CCBlindingKeysRef blinding;
    uint8_t digest[32], out[200], other[200];
    size_t size, other_size;
    uint32_t valid = 0;

    CHECK(CCECCryptorImportKey(kCCImportKeyBinary, signer.at, signer.size, ccECKeyPublic,
                               &public) == kCCSuccess);
    CC_SHA256("sample", 6, digest);
    CHECK(CCECCryptorVerifyHash(public, digest, 32, signature.at, signature.size, &valid) ==
              kCCSuccess &&
          valid == 1);
    digest[0] ^= 1;
    valid = 1;
    CCECCryptorVerifyHash(public, digest, 32, signature.at, signature.size, &valid);
    CHECK(valid == 0);
    CCECCryptorRelease(public);
    signer.at[40] ^= 1; /* not on the curve */
    CHECK(CCECCryptorImportKey(kCCImportKeyBinary, signer.at, signer.size, ccECKeyPublic,
                               &public) != kCCSuccess);

    CHECK(CCECCryptorImportKey(kCCImportKeyBinary, mine.at, mine.size, ccECKeyPrivate, &private) ==
          kCCSuccess);
    CHECK(CCECCryptorImportKey(kCCImportKeyBinary, theirs.at, theirs.size, ccECKeyPublic,
                               &public) == kCCSuccess);
    size = sizeof(out);
    CHECK(CCECCryptorComputeSharedSecret(private, public, out, &size) == kCCSuccess);
    CHECK(is(out, size, "d6840f6b42f6edafd13116e0e12565202fef8e9ece7dce03812464d04b9442de"));
    CCECCryptorRelease(private);
    CCECCryptorRelease(public);

    point = CCECCryptorH2C(CCH2C_P256_SHA256, sizeof(dst) - 1, dst, 0, "");
    CHECK(point != NULL);
    size = sizeof(out);
    CHECK(CCECCryptorExportKey(kCCImportKeyBinary, out, &size, ccECKeyPublic, point) == kCCSuccess);
    CHECK(is(out, size,
             "042c15230b26dbc6fc9a37051158c95b79656e17a1a920b11394ca91c44247d3e4"
             "8a7a74985cc5c776cdfe4b1f19884970453912e9d31528c060be9ab5c43e8415"));
    blinding = CCECCryptorGenerateBlindingKeys(CCECCurveP256);
    CHECK(blinding != NULL);
    private = CCECCryptorBlind(blinding, point);
    CHECK(private != NULL);
    back = CCECCryptorUnblind(blinding, private);
    CHECK(back != NULL);
    other_size = sizeof(other);
    CHECK(CCECCryptorExportKey(kCCImportKeyBinary, other, &other_size, ccECKeyPublic, back) ==
          kCCSuccess);
    CHECK(other_size == size && memcmp(out, other, size) == 0);
    CCECCryptorRelease(point);
    CCECCryptorRelease(private);
    CCECCryptorRelease(back);
    CCECCryptorBlindingKeysRelease(blinding);

    for (size_t i = 0; i < sizeof(curves) / sizeof(curves[0]); i++) {
        CHECK(CCECCryptorGeneratePair(curves[i], &public, &private) == kCCSuccess);
        CHECK(CCECGetKeySize(public) == (int)curves[i]);
        size = sizeof(out);
        CHECK(CCECCryptorSignHash(private, digest, 32, out, &size) == kCCSuccess);
        CHECK(CCECCryptorVerifyHash(public, digest, 32, out, size, &valid) == kCCSuccess &&
              valid == 1);
        size = sizeof(out);
        CHECK(CCECCryptorExportKey(kCCImportKeyBinary, out, &size, ccECKeyPrivate, private) ==
              kCCSuccess);
        CHECK(CCECCryptorImportKey(kCCImportKeyBinary, out, size, ccECKeyPrivate, &back) ==
              kCCSuccess);
        size = sizeof(out);
        other_size = sizeof(other);
        CHECK(CCECCryptorComputeSharedSecret(back, public, out, &size) == kCCSuccess);
        CHECK(CCECCryptorComputeSharedSecret(private, public, other, &other_size) == kCCSuccess);
        CHECK(size == other_size && memcmp(out, other, size) == 0);
        CCECCryptorRelease(back);
        CCECCryptorRelease(private);
        CCECCryptorRelease(public);
    }

    /* Apple's own source answers so. */
    size = sizeof(out);
    CHECK(CCECCryptorWrapKey(NULL, out, 16, other, &size, kCCDigestSHA256) == kCCUnimplemented);
    CHECK(CCECCryptorUnwrapKey(NULL, out, 16, other, &size) == kCCUnimplemented);
}

/* ---- CommonNumerics ------------------------------------------------------ */

static void test_checksums_and_encodings(void)
{
    static const CNcrc every[] = {
        kCN_CRC_8,
        kCN_CRC_8_ICODE,
        kCN_CRC_8_ITU,
        kCN_CRC_8_ROHC,
        kCN_CRC_8_WCDMA,
        kCN_CRC_16,
        kCN_CRC_16_CCITT_TRUE,
        kCN_CRC_16_CCITT_FALSE,
        kCN_CRC_16_USB,
        kCN_CRC_16_XMODEM,
        kCN_CRC_16_DECT_R,
        kCN_CRC_16_DECT_X,
        kCN_CRC_16_ICODE,
        kCN_CRC_16_VERIFONE,
        kCN_CRC_16_A,
        kCN_CRC_16_B,
        kCN_CRC_32,
        kCN_CRC_32_CASTAGNOLI,
        kCN_CRC_32_BZIP2,
        kCN_CRC_32_MPEG_2,
        kCN_CRC_32_POSIX,
        kCN_CRC_32_XFER,
        kCN_CRC_64_ECMA_182,
    };
    static const struct {
        CNEncodings encoding;
        const char *text; /* RFC 4648, section 10, "foobar" */
    } encodings[] = {{kCNEncodingBase64, "Zm9vYmFy"},
                     {kCNEncodingBase32, "MZXW6YTBOI======"},
                     {kCNEncodingBase32HEX, "CPNMUOJ1E8======"},
                     {kCNEncodingBase16, "666F6F626172"}};
    uint64_t result = 0;
    CNCRCRef crc = NULL;
    char out[64];

    for (size_t i = 0; i < sizeof(every) / sizeof(every[0]); i++) {
        CHECK(CNCRCWeakTest(every[i]) == kCNSuccess);
    }
    CHECK(CNCRC(kCN_CRC_32, "123456789", 9, &result) == kCNSuccess && result == 0xcbf43926);
    CHECK(CNCRC(kCN_CRC_32_Adler, "Wikipedia", 9, &result) == kCNSuccess && result == 0x11e60398);
    CHECK(CNCRCInit(kCN_CRC_32_CASTAGNOLI, &crc) == kCNSuccess);
    CHECK(CNCRCUpdate(crc, "1234", 4) == kCNSuccess && CNCRCUpdate(crc, "56789", 5) == kCNSuccess);
    CHECK(CNCRCFinal(crc, &result) == kCNSuccess && result == 0xe3069283);
    CNCRCRelease(crc);

    for (size_t i = 0; i < sizeof(encodings) / sizeof(encodings[0]); i++) {
        size_t size = sizeof(out);

        CHECK(CNEncode(encodings[i].encoding, kCNEncode, "foobar", 6, out, &size) == kCNSuccess);
        CHECK(size == strlen(encodings[i].text) && memcmp(out, encodings[i].text, size) == 0);
        size = sizeof(out);
        CHECK(CNEncode(encodings[i].encoding, kCNDecode, encodings[i].text,
                       strlen(encodings[i].text), out, &size) == kCNSuccess);
        CHECK(size == 6 && memcmp(out, "foobar", 6) == 0);
    }
}

/* ---- threads ------------------------------------------------------------- */

/* First thing in the program: the library makes its tables on the first call, once. */
static void *first_use(void *failed)
{
    uint8_t out[CC_SHA256_DIGEST_LENGTH], bytes[33];

    for (int i = 0; i < 200; i++) {
        if (CCDigest(kCCDigestSHA256, (const uint8_t *)"abc", 3, out) != 0 ||
            !is(out, sizeof(out), digests[6].abc) ||
            CCRandomGenerateBytes(bytes, sizeof(bytes)) != kCCSuccess) {
            *(bool *)failed = true;
        }
    }
    return NULL;
}

static void test_threads(void)
{
    pthread_t threads[8];
    bool failed[8] = {false};

    for (size_t i = 0; i < 8; i++) {
        CHECK(pthread_create(&threads[i], NULL, first_use, &failed[i]) == 0);
    }
    for (size_t i = 0; i < 8; i++) {
        CHECK(pthread_join(threads[i], NULL) == 0 && !failed[i]);
    }
}

int main(void)
{
    test_threads();
    test_digests();
    test_macs();
    test_ciphers();
    test_authenticated_ciphers();
    test_key_derivation();
    test_key_wrapping();
    test_randomness();
    test_numbers();
    test_dh();
    test_rsa();
    test_ec();
    test_checksums_and_encodings();

    /* libSystem gives the names; the two parts that are missing are not there to be
     * found (Docs/spec/libcommonCrypto-exports.md). */
    CHECK(dlsym(RTLD_DEFAULT, "CCCrypt") != NULL);
    CHECK(dlsym(RTLD_DEFAULT, "CCCKGOwnerCreate") == NULL);
    CHECK(dlsym(RTLD_DEFAULT, "CCECCryptorTwinDiversifyKey") == NULL);
    return finish("commoncrypto");
}
