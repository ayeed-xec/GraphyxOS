/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The published interface where Apple's own programs do not look: keys and
 * signatures with a bit changed, keys of the wrong kind, too little room, no
 * randomness, no memory, and what is left in the memory given back.
 *
 * The linker sends malloc(), free() and ccrng() of the library through here.
 */

#include <malloc.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <CommonCrypto/CommonBigNum.h>
#include <CommonCrypto/CommonCMACSPI.h>
#include <CommonCrypto/CommonCrypto.h>
#include <CommonCrypto/CommonCryptorSPI.h>
#include <CommonCrypto/CommonDH.h>
#include <CommonCrypto/CommonDigestSPI.h>
#include <CommonCrypto/CommonECCryptor.h>
#include <CommonCrypto/CommonHMacSPI.h>
#include <CommonCrypto/CommonRSACryptor.h>
#include <CommonCrypto/CommonRSACryptorSPI.h>
#include <CommonCrypto/CommonRandomSPI.h>

#include <corecrypto/ccansikdf.h>
#include <corecrypto/ccchacha20poly1305.h>
#include <corecrypto/cccmac.h>
#include <corecrypto/ccdes.h>
#include <corecrypto/ccdh.h>
#include <corecrypto/ccrand.h>
#include <corecrypto/ccrng.h>
#include <corecrypto/ccsha2.h>

static unsigned long passed;
static unsigned long failed;

#define CHECK(_c_)                                                                                 \
    do {                                                                                           \
        if (_c_) {                                                                                 \
            passed++;                                                                              \
        }                                                                                          \
        else {                                                                                     \
            failed++;                                                                              \
            fprintf(stderr, "interface.c:%d: %s\n", __LINE__, #_c_);                               \
        }                                                                                          \
    } while (0)

/* The same in a loop whose length depends on the key: only a failure counts. */
#define EACH(_c_)                                                                                  \
    do {                                                                                           \
        const bool good_ = (_c_);                                                                  \
                                                                                                   \
        if (!good_) {                                                                              \
            failed++;                                                                              \
            fprintf(stderr, "interface.c:%d: %s\n", __LINE__, #_c_);                               \
        }                                                                                          \
    } while (0)

/* ---- memory and randomness ---------------------------------------------- */

void *__real_malloc(size_t size);
void __real_free(void *block);
struct ccrng_state *__real_ccrng(int *status);
void *__wrap_malloc(size_t size);
void __wrap_free(void *block);
struct ccrng_state *__wrap_ccrng(int *status);

static long blocks;     /* given out and not given back */
static long until_fail; /* 1 makes the next malloc() fail, 0 none */
static bool ran_out;    /* one did fail */
static bool no_randomness;
static const uint8_t *secret; /* must not be in memory that is given back */
static size_t secret_size;
static unsigned long secrets_seen;

/* MSan has its own mark for what nobody wrote. */
#define MARKED_BY_MSAN 0
#if defined(__has_feature)
#if __has_feature(memory_sanitizer)
#undef MARKED_BY_MSAN
#define MARKED_BY_MSAN 1
#include <sanitizer/msan_interface.h>
#endif
#endif

void *__wrap_malloc(size_t size)
{
    void *block;

    if (until_fail != 0 && --until_fail == 0) {
        ran_out = true;
        return NULL;
    }
    block = __real_malloc(size);
    if (block != NULL) {
        if (!MARKED_BY_MSAN) {
            memset(block, 0xa5, size);
        }
        blocks++;
    }
    return block;
}

/* The secret as bytes and as limbs, which come in the other order. */
static bool holds_secret(const uint8_t *block, size_t size)
{
    uint8_t reversed[256];

    if (secret == NULL || secret_size > sizeof(reversed)) {
        return false;
    }
    for (size_t i = 0; i < secret_size; i++) {
        reversed[i] = secret[secret_size - 1 - i];
    }
    return memmem(block, size, secret, secret_size) != NULL ||
           memmem(block, size, reversed, secret_size) != NULL;
}

void __wrap_free(void *block)
{
    if (block != NULL) {
#if MARKED_BY_MSAN
        /* The search reads all of it, padding that nobody wrote included. */
        __msan_unpoison(block, malloc_usable_size(block));
#endif
        secrets_seen += holds_secret(block, malloc_usable_size(block));
        blocks--;
    }
    __real_free(block);
}

static int nothing(struct ccrng_state *rng, size_t size, void *out)
{
    (void)rng;
    memset(out, 0, size);
    return -1;
}

struct ccrng_state *__wrap_ccrng(int *status)
{
    static struct ccrng_state broken = {.generate = nothing};

    if (no_randomness) {
        if (status != NULL) {
            *status = -1;
        }
        return &broken;
    }
    return __real_ccrng(status);
}

/* Runs `attempt` with the first malloc() failing, then the second, until it has
   all it asks for. It must say so each time, and keep nothing. */
#define STARVE(_attempt_, _undo_)                                                                  \
    do {                                                                                           \
        const long before = blocks;                                                                \
        for (long n = 1; n < 1000; n++) {                                                          \
            bool good;                                                                             \
            ran_out = false;                                                                       \
            until_fail = n;                                                                        \
            good = (_attempt_);                                                                    \
            until_fail = 0;                                                                        \
            if (good) {                                                                            \
                _undo_;                                                                            \
            }                                                                                      \
            CHECK(good != ran_out);                                                                \
            CHECK(blocks == before);                                                               \
            if (!ran_out) {                                                                        \
                break;                                                                             \
            }                                                                                      \
        }                                                                                          \
    } while (0)

/* ---- elliptic curves ----------------------------------------------------- */

#define EC_ROOM 256

struct ec_pair {
    CCECCryptorRef pub;
    CCECCryptorRef priv;
};

static struct ec_pair ec_pair(size_t bits)
{
    struct ec_pair pair = {NULL, NULL};

    CHECK(CCECCryptorGeneratePair(bits, &pair.pub, &pair.priv) == kCCSuccess);
    return pair;
}

static void ec_release(struct ec_pair pair)
{
    CCECCryptorRelease(pair.pub);
    CCECCryptorRelease(pair.priv);
}

static void test_ec_signature(struct ec_pair pair, struct ec_pair other)
{
    uint8_t digest[64];
    uint8_t signature[EC_ROOM];
    size_t size = sizeof(signature);
    size_t room;
    uint32_t valid = 7;

    CHECK(CCRandomGenerateBytes(digest, sizeof(digest)) == kCCSuccess);
    CHECK(CCECCryptorSignHash(pair.priv, digest, sizeof(digest), signature, &size) == kCCSuccess);
    CHECK(CCECCryptorVerifyHash(pair.pub, digest, sizeof(digest), signature, size, &valid) ==
              kCCSuccess &&
          valid == 1);
    CHECK(CCECCryptorVerifyHash(pair.priv, digest, sizeof(digest), signature, size, &valid) ==
              kCCSuccess &&
          valid == 1);

    valid = 7;
    (void)CCECCryptorVerifyHash(other.pub, digest, sizeof(digest), signature, size, &valid);
    CHECK(valid == 0);
    digest[0] ^= 1;
    valid = 7;
    CHECK(CCECCryptorVerifyHash(pair.pub, digest, sizeof(digest), signature, size, &valid) ==
              kCCSuccess &&
          valid == 0);
    digest[0] ^= 1;
    for (size_t i = 0; i < size; i++) {
        signature[i] ^= (uint8_t)(1u << (i % 8));
        valid = 7;
        (void)CCECCryptorVerifyHash(pair.pub, digest, sizeof(digest), signature, size, &valid);
        signature[i] ^= (uint8_t)(1u << (i % 8));
        EACH(valid == 0);
        valid = 7;
        EACH(CCECCryptorVerifyHash(pair.pub, digest, sizeof(digest), signature, i, &valid) ==
                 kCCNotVerified &&
             valid == 0);
    }

    room = 8;
    CHECK(CCECCryptorSignHash(pair.priv, digest, sizeof(digest), signature, &room) != kCCSuccess);
    room = sizeof(signature);
    CHECK(CCECCryptorSignHash(pair.pub, digest, sizeof(digest), signature, &room) == kCCParamError);
    no_randomness = true;
    CHECK(CCECCryptorSignHash(pair.priv, digest, sizeof(digest), signature, &room) != kCCSuccess);
    no_randomness = false;
}

static void test_ec_keys(size_t bits, struct ec_pair pair)
{
    const size_t bytes = (bits + 7) / 8;
    uint8_t file[EC_ROOM];
    uint8_t back[EC_ROOM];
    uint8_t x[66], y[66], d[66];
    size_t nx = sizeof(x), ny = sizeof(y), nd = sizeof(d);
    size_t size = sizeof(file);
    size_t room;
    size_t key_bits = 0;
    CCECCryptorRef key = NULL;

    /* Public, both forms. */
    CHECK(CCECCryptorExportKey(kCCImportKeyBinary, file, &size, ccECKeyPublic, pair.priv) ==
          kCCSuccess);
    CHECK(size == 2 * bytes + 1 && file[0] == 4);
    CHECK(CCECCryptorImportKey(kCCImportKeyBinary, file, size, ccECKeyPublic, &key) == kCCSuccess);
    CHECK(CCECGetKeyType(key) == ccECKeyPublic && CCECGetKeySize(key) == (int)bits);
    room = sizeof(back);
    CHECK(CCECCryptorExportPublicKey(key, back, &room) == kCCSuccess && room == size &&
          memcmp(file, back, size) == 0);
    CCECCryptorRelease(key);
    for (size_t i = 0; i < size; i += 5) {
        file[i] ^= 0x10;
        CHECK(CCECCryptorImportKey(kCCImportKeyBinary, file, size, ccECKeyPublic, &key) !=
                  kCCSuccess &&
              key == NULL);
        file[i] ^= 0x10;
    }
    memset(back, 0, sizeof(back));
    back[0] = 4;
    CHECK(CCECCryptorImportKey(kCCImportKeyBinary, back, size, ccECKeyPublic, &key) != kCCSuccess);
    CHECK(CCECCryptorImportKey(kCCImportKeyBinary, back, 1, ccECKeyPublic, &key) != kCCSuccess);
    CHECK(CCECCryptorImportKey(kCCImportKeyBinary, NULL, size, ccECKeyPublic, &key) ==
          kCCParamError);
    CHECK(CCECCryptorImportKey(kCCImportKeyDER, file, size, ccECKeyPublic, &key) ==
          kCCUnimplemented);
    room = size - 1;
    CHECK(CCECCryptorExportPublicKey(pair.pub, back, &room) == kCCMemoryFailure && room == size);
    CHECK(CCECCryptorExportPublicKey(NULL, back, &room) == kCCParamError);

    CHECK(CCECCryptorCreateFromData(bits, file + 1, bytes, file + 1 + bytes, bytes, &key) ==
          kCCSuccess);
    CCECCryptorRelease(key);
    CHECK(CCECCryptorCreateFromData(bits, file + 1, bytes, file + 1, bytes, &key) != kCCSuccess &&
          key == NULL);
    CHECK(CCECCryptorCreateFromData(bits + 1, file + 1, bytes, file + 1, bytes, &key) !=
              kCCSuccess &&
          key == NULL);

    /* Private, whose bytes must not stay behind anywhere. */
    CHECK(CCECCryptorGetKeyComponents(pair.priv, &key_bits, x, &nx, y, &ny, d, &nd) == kCCSuccess);
    CHECK(key_bits == bits && nx <= bytes && ny <= bytes && nd <= bytes);
    secret = d;
    secret_size = nd;
    size = sizeof(file);
    CHECK(CCECCryptorExportKey(kCCImportKeyBinary, file, &size, ccECKeyPrivate, pair.priv) ==
              kCCSuccess &&
          size == 3 * bytes + 1);
    CHECK(CCECCryptorImportKey(kCCImportKeyBinary, file, size, ccECKeyPrivate, &key) == kCCSuccess);
    room = sizeof(back);
    CHECK(CCECCryptorExportKey(kCCImportKeyBinary, back, &room, ccECKeyPrivate, key) ==
              kCCSuccess &&
          room == size && memcmp(file, back, size) == 0);
    CCECCryptorRelease(key);
    file[size - 1] ^= 1;
    CHECK(CCECCryptorImportKey(kCCImportKeyBinary, file, size, ccECKeyPrivate, &key) != kCCSuccess);
    file[size - 1] ^= 1;
    memset(file + 1 + 2 * bytes, 0xff, bytes);
    CHECK(CCECCryptorImportKey(kCCImportKeyBinary, file, size, ccECKeyPrivate, &key) != kCCSuccess);
    memset(file + 1 + 2 * bytes, 0, bytes);
    CHECK(CCECCryptorImportKey(kCCImportKeyBinary, file, size, ccECKeyPrivate, &key) != kCCSuccess);
    room = sizeof(back);
    CHECK(CCECCryptorExportKey(kCCImportKeyBinary, back, &room, ccECKeyPrivate, pair.pub) ==
          kCCParamError);
    CHECK(CCECCryptorExportKey(kCCImportKeyCompact, back, &room, ccECKeyPrivate, pair.priv) ==
          kCCUnimplemented);
    key = CCECCryptorGetPublicKeyFromPrivateKey(pair.priv);
    CHECK(key != NULL);
    CCECCryptorRelease(key);
    CHECK(secrets_seen == 0);
    secret = NULL;
}

/* A P-256 key whose numbers are short: they come without zeros in front, as on macOS. */
static void test_ec_short_numbers(void)
{
    static const uint8_t file[] = {
        4,    0x00, 0x20, 0x62, 0x4f, 0x7d,        0xb2,       0x94, 0x82, 0x0c, 0x31, 0xa2,
        0x1b, 0x10, 0xa2, 0x6e, 0x8e, 0x19,        0x05,       0x3d, 0x81, 0x47, 0x47, 0xa6,
        0xf7, 0xa0, 0xe8, 0x91, 0x6b, 0xe2,        0x29,       0x99, 0xb5, 0x00, 0xea, 0x27,
        0xf2, 0xf8, 0xfa, 0x21, 0x11, 0xd9,        0xdb,       0x73, 0x8f, 0xcd, 0x9c, 0xe7,
        0xe9, 0x27, 0xba, 0x51, 0x2f, 0x20,        0xfe,       0x9f, 0x0c, 0x5a, 0xa4, 0x09,
        0x9c, 0x1b, 0xd8, 0x50, 0x02, [95] = 0xc0, [96] = 0xc6};
    uint8_t x[32], y[32], d[32];
    size_t bits, nx = 31, ny = 31, nd = 2;
    CCECCryptorRef key = NULL;

    CHECK(CCECCryptorImportKey(kCCImportKeyBinary, file, sizeof(file), ccECKeyPrivate, &key) ==
          kCCSuccess);
    CHECK(CCECCryptorGetKeyComponents(key, &bits, x, &nx, y, &ny, d, &nd) == kCCSuccess &&
          bits == 256);
    CHECK(nx == 31 && memcmp(x, file + 2, nx) == 0);
    CHECK(ny == 31 && memcmp(y, file + 34, ny) == 0);
    CHECK(nd == 2 && memcmp(d, file + 95, nd) == 0);
    nx = 30;
    CHECK(CCECCryptorGetKeyComponents(key, &bits, x, &nx, y, &ny, d, &nd) != kCCSuccess &&
          nx == 31);
    CCECCryptorRelease(key);
}

static void test_ec_agreement(size_t bits, struct ec_pair a, struct ec_pair b, struct ec_pair wrong)
{
    uint8_t one[66], two[66];
    size_t n1 = sizeof(one), n2 = sizeof(two);
    CCBlindingKeysRef keys;
    CCECCryptorRef blinded, open;
    uint8_t before[EC_ROOM], after[EC_ROOM];

    CHECK(CCECCryptorComputeSharedSecret(a.priv, b.pub, one, &n1) == kCCSuccess);
    CHECK(CCECCryptorComputeSharedSecret(b.priv, a.pub, two, &n2) == kCCSuccess);
    CHECK(n1 == (bits + 7) / 8 && n1 == n2 && memcmp(one, two, n1) == 0);
    CHECK(CCECCryptorComputeSharedSecret(a.priv, wrong.pub, two, &n2) != kCCSuccess);
    CHECK(CCECCryptorComputeSharedSecret(a.pub, b.pub, two, &n2) == kCCParamError);
    n2 = 4;
    CHECK(CCECCryptorComputeSharedSecret(a.priv, b.pub, two, &n2) != kCCSuccess);

    keys = CCECCryptorGenerateBlindingKeys(bits);
    CHECK(keys != NULL);
    blinded = CCECCryptorBlind(keys, a.pub);
    CHECK(blinded != NULL);
    open = CCECCryptorUnblind(keys, blinded);
    CHECK(open != NULL);
    n1 = sizeof(before);
    CHECK(CCECCryptorExportPublicKey(a.pub, before, &n1) == kCCSuccess);
    n2 = sizeof(after);
    CHECK(CCECCryptorExportPublicKey(blinded, after, &n2) == kCCSuccess);
    CHECK(n1 == n2 && memcmp(before, after, n1) != 0);
    CHECK(CCECCryptorExportPublicKey(open, after, &n2) == kCCSuccess);
    CHECK(n1 == n2 && memcmp(before, after, n1) == 0);
    CHECK(CCECCryptorBlind(keys, wrong.pub) == NULL);
    CHECK(CCECCryptorUnblind(keys, wrong.pub) == NULL);
    CCECCryptorRelease(blinded);
    CCECCryptorRelease(open);
    CCECCryptorBlindingKeysRelease(keys);
}

static void test_ec(void)
{
    static const size_t curves[] = {192, 224, 256, 384, 521};
    struct ec_pair pairs[5];
    CCECCryptorRef a, b;
    uint8_t compact[66];
    size_t size;

    for (size_t i = 0; i < 5; i++) {
        pairs[i] = ec_pair(curves[i]);
    }
    for (size_t i = 0; i < 5; i++) {
        struct ec_pair again = ec_pair(curves[i]);

        test_ec_signature(pairs[i], again);
        test_ec_signature(pairs[i], pairs[(i + 1) % 5]);
        test_ec_keys(curves[i], pairs[i]);
        test_ec_agreement(curves[i], pairs[i], again, pairs[(i + 1) % 5]);
        ec_release(again);
    }

    /* The compact form has x alone, and the smaller of the two y. */
    size = sizeof(compact);
    CHECK(CCECCryptorExportKey(kCCImportKeyCompact, compact, &size, ccECKeyPublic, pairs[2].pub) ==
              kCCSuccess &&
          size == 32);
    CHECK(CCECCryptorImportKey(kCCImportKeyCompact, compact, size, ccECKeyPublic, &a) ==
          kCCSuccess);
    CCECCryptorRelease(a);
    size = 31;
    CHECK(CCECCryptorExportKey(kCCImportKeyCompact, compact, &size, ccECKeyPublic, pairs[2].pub) ==
              kCCMemoryFailure &&
          size == 32);

    a = CCECCryptorH2C(CCH2C_P256_SHA256, 4, "test", 5, "hello");
    b = CCECCryptorH2C(CCH2C_P256_SHA256, 4, "test", 5, "hellp");
    CHECK(a != NULL && b != NULL && CCECGetKeySize(a) == 256);
    CCECCryptorRelease(a);
    CCECCryptorRelease(b);
    CHECK(CCECCryptorH2C(77, 4, "test", 5, "hello") == NULL);
    a = CCECCryptorH2C(CCH2C_P384_SHA512, 4, "test", 0, "");
    b = CCECCryptorH2C(CCH2C_P521_SHA512, 4, "test", 0, "");
    CHECK(a != NULL && b != NULL && CCECGetKeySize(b) == 521);
    CCECCryptorRelease(a);
    CCECCryptorRelease(b);

    CHECK(CCECCryptorGeneratePair(255, &a, &b) == kCCParamError);
    CHECK(CCECCryptorGenerateBlindingKeys(255) == NULL);
    CCECCryptorRelease(NULL);
    CCECCryptorBlindingKeysRelease(NULL);
    CHECK(CCECGetKeySize(NULL) == kCCParamError);

    no_randomness = true;
    CHECK(CCECCryptorGeneratePair(256, &a, &b) != kCCSuccess && a == NULL && b == NULL);
    CHECK(CCECCryptorGenerateBlindingKeys(256) == NULL);
    no_randomness = false;

    {
        uint8_t file[EC_ROOM];
        CCBlindingKeysRef keys = NULL;

        STARVE(CCECCryptorGeneratePair(256, &a, &b) == kCCSuccess, {
            CCECCryptorRelease(a);
            CCECCryptorRelease(b);
        });
        size = sizeof(file);
        CHECK(CCECCryptorExportKey(kCCImportKeyBinary, file, &size, ccECKeyPrivate,
                                   pairs[2].priv) == kCCSuccess);
        STARVE(CCECCryptorImportKey(kCCImportKeyBinary, file, size, ccECKeyPrivate, &a) ==
                   kCCSuccess,
               CCECCryptorRelease(a));
        STARVE((keys = CCECCryptorGenerateBlindingKeys(256)) != NULL,
               CCECCryptorBlindingKeysRelease(keys));
        STARVE((a = CCECCryptorH2C(CCH2C_P256_SHA256, 4, "test", 5, "hello")) != NULL,
               CCECCryptorRelease(a));
    }
    for (size_t i = 0; i < 5; i++) {
        ec_release(pairs[i]);
    }
}

/* ---- RSA ----------------------------------------------------------------- */

#define RSA_BITS 1024
#define RSA_BYTES (RSA_BITS / 8)

static const CCDigestAlgorithm rsa_digests[] = {kCCDigestSHA1, kCCDigestSHA224, kCCDigestSHA256,
                                                kCCDigestSHA384, kCCDigestSHA512};

static void test_rsa_signature(CCRSACryptorRef pub, CCRSACryptorRef priv)
{
    static const CCAsymmetricPadding paddings[] = {ccPKCS1Padding, ccRSAPSSPadding};
    uint8_t digest[64];
    uint8_t signature[RSA_BYTES];
    size_t size;

    CHECK(CCRandomGenerateBytes(digest, sizeof(digest)) == kCCSuccess);
    for (size_t p = 0; p < 2; p++) {
        for (size_t d = 0; d < 5; d++) {
            const CCDigestAlgorithm alg = rsa_digests[d];
            const size_t n = CCDigestGetOutputSize(alg);
            const size_t salt = 16;
#define VERIFY(_key_, _pad_, _alg_, _salt_)                                                        \
    CCRSACryptorVerify(_key_, _pad_, digest, n, _alg_, _salt_, signature, size)

            size = sizeof(signature);
            CHECK(CCRSACryptorSign(priv, paddings[p], digest, n, alg, salt, signature, &size) ==
                      kCCSuccess &&
                  size == sizeof(signature));
            CHECK(VERIFY(pub, paddings[p], alg, salt) == kCCSuccess);
            CHECK(VERIFY(pub, paddings[1 - p], alg, salt) == kCCDecodeError);
            for (size_t other = 0; other < 5; other++) {
                CHECK((VERIFY(pub, paddings[p], rsa_digests[other], salt) == kCCSuccess) ==
                      (other == d));
            }
            CHECK((VERIFY(pub, paddings[p], alg, salt + 1) == kCCSuccess) == (p == 0));
            for (size_t i = 0; i < size; i += 9) {
                signature[i] ^= 0x20;
                CHECK(VERIFY(pub, paddings[p], alg, salt) == kCCDecodeError);
                signature[i] ^= 0x20;
            }
            size--;
            CHECK(VERIFY(pub, paddings[p], alg, salt) == kCCDecodeError);
            CHECK(CCRSACryptorSign(priv, paddings[p], digest, n, alg, salt, signature, &size) !=
                  kCCSuccess);
            size = sizeof(signature);
            CHECK(CCRSACryptorSign(pub, paddings[p], digest, n, alg, salt, signature, &size) ==
                  kCCParamError);
            CHECK(CCRSACryptorSign(priv, paddings[p], digest, n - 1, alg, salt, signature, &size) !=
                  kCCSuccess);
            CHECK(CCRSACryptorSign(priv, paddings[p], digest, n, kCCDigestMD5, salt, signature,
                                   &size) == kCCParamError);
        }
    }
    CHECK(CCRSACryptorSign(priv, ccPaddingNone, digest, 32, kCCDigestSHA256, 0, signature, &size) ==
          kCCParamError);
    no_randomness = true;
    CHECK(CCRSACryptorSign(priv, ccRSAPSSPadding, digest, 32, kCCDigestSHA256, 16, signature,
                           &size) != kCCSuccess);
    no_randomness = false;
}

static void test_rsa_encryption(CCRSACryptorRef pub, CCRSACryptorRef priv)
{
    static const struct {
        CCAsymmetricPadding padding;
        size_t most; /* bytes that fit: RFC 8017 7.1.1 and 7.2.1 */
    } forms[] = {{ccPKCS1Padding, RSA_BYTES - 11}, {ccOAEPPadding, RSA_BYTES - 2 * 32 - 2}};
    uint8_t message[RSA_BYTES], cipher[RSA_BYTES], back[RSA_BYTES];
    const CCDigestAlgorithm alg = kCCDigestSHA256;

    CHECK(CCRandomGenerateBytes(message, sizeof(message)) == kCCSuccess);
    for (size_t f = 0; f < 2; f++) {
        const CCAsymmetricPadding padding = forms[f].padding;
        const size_t most = forms[f].most;
        const size_t sizes[] = {0, 1, 16, most - 1, most};
        size_t nc = sizeof(cipher), nb;

        for (size_t i = 0; i < 5; i++) {
            nc = sizeof(cipher);
            CHECK(CCRSACryptorEncrypt(pub, padding, message, sizes[i], cipher, &nc, "tag", 3,
                                      alg) == kCCSuccess &&
                  nc == sizeof(cipher));
            nb = sizeof(back);
            CHECK(CCRSACryptorDecrypt(priv, padding, cipher, nc, back, &nb, "tag", 3, alg) ==
                      kCCSuccess &&
                  nb == sizes[i] && memcmp(back, message, nb) == 0);
        }
        nb = most - 1;
        CHECK(CCRSACryptorDecrypt(priv, padding, cipher, nc, back, &nb, "tag", 3, alg) !=
              kCCSuccess);
        nb = sizeof(back);
        CHECK(CCRSACryptorDecrypt(priv, padding, cipher, nc - 1, back, &nb, "tag", 3, alg) !=
              kCCSuccess);
        CHECK(CCRSACryptorDecrypt(pub, padding, cipher, nc, back, &nb, "tag", 3, alg) ==
              kCCParamError);
        if (padding == ccOAEPPadding) {
            CHECK(CCRSACryptorDecrypt(priv, padding, cipher, nc, back, &nb, "tah", 3, alg) ==
                  kCCDecodeError);
            for (size_t i = 0; i < nc; i += 7) {
                cipher[i] ^= 4;
                nb = sizeof(back);
                CHECK(CCRSACryptorDecrypt(priv, padding, cipher, nc, back, &nb, "tag", 3, alg) ==
                      kCCDecodeError);
                cipher[i] ^= 4;
            }
        }
        nc = sizeof(cipher);
        CHECK(CCRSACryptorEncrypt(pub, padding, message, most + 1, cipher, &nc, "tag", 3, alg) !=
              kCCSuccess);
        nc = sizeof(cipher) - 1;
        CHECK(CCRSACryptorEncrypt(pub, padding, message, 1, cipher, &nc, "tag", 3, alg) !=
              kCCSuccess);
        nc = sizeof(cipher);
        no_randomness = true;
        CHECK(CCRSACryptorEncrypt(pub, padding, message, 1, cipher, &nc, "tag", 3, alg) !=
              kCCSuccess);
        no_randomness = false;
    }
    CHECK(CCRSACryptorEncrypt(pub, ccPaddingNone, message, 1, cipher, &(size_t){sizeof(cipher)},
                              NULL, 0, alg) == kCCParamError);

    /* Without padding, one way and back. */
    {
        size_t nc = sizeof(cipher), nb = sizeof(back);

        message[0] = 0;
        message[1] = 0x5a; /* below the modulus and found again */
        secret = message + 1;
        secret_size = sizeof(message) - 1;
        CHECK(CCRSACryptorCrypt(pub, message, sizeof(message), cipher, &nc) == kCCSuccess);
        CHECK(CCRSACryptorCrypt(priv, cipher, nc, back, &nb) == kCCSuccess);
        CHECK(nb == sizeof(back) && memcmp(message, back, nb) == 0);
        CHECK(secrets_seen == 0);
        secret = NULL;
        memset(message, 0xff, sizeof(message));
        CHECK(CCRSACryptorCrypt(pub, message, sizeof(message), cipher, &nc) != kCCSuccess);
        nb = sizeof(back) - 1;
        CHECK(CCRSACryptorCrypt(pub, cipher, sizeof(cipher), back, &nb) != kCCSuccess);
    }
}

static bool same_modulus(CCRSACryptorRef a, CCRSACryptorRef b)
{
    uint8_t ma[RSA_BYTES + 8], mb[RSA_BYTES + 8], ea[RSA_BYTES + 8], eb[RSA_BYTES + 8];
    size_t na = sizeof(ma), nb = sizeof(mb), nea = sizeof(ea), neb = sizeof(eb);

    return CCRSAGetKeyComponents(a, ma, &na, ea, &nea, NULL, NULL, NULL, NULL) == kCCSuccess &&
           CCRSAGetKeyComponents(b, mb, &nb, eb, &neb, NULL, NULL, NULL, NULL) == kCCSuccess &&
           na == nb && nea == neb && memcmp(ma, mb, na) == 0 && memcmp(ea, eb, nea) == 0;
}

static void test_rsa_files(CCRSACryptorRef pub, CCRSACryptorRef priv)
{
    uint8_t file[1024], back[1024];
    size_t size = sizeof(file), room;
    CCRSACryptorRef key = NULL, half = NULL;

    CHECK(CCRSACryptorExport(pub, file, &size) == kCCSuccess);
    CHECK(CCRSACryptorImport(file, size, &key) == kCCSuccess && same_modulus(key, pub));
    CHECK(CCRSAGetKeyType(key) == ccRSAKeyPublic && CCRSAGetKeySize(key) == RSA_BITS);
    CCRSACryptorRelease(key);
    room = size - 1;
    CHECK(CCRSACryptorExport(pub, back, &room) == kCCBufferTooSmall && room == size);
    for (size_t i = 0; i < size; i++) {
        /* A file cut short has its own block, for ASan to see a step past it. */
        uint8_t *cut = __real_malloc(i == 0 ? 1 : i);

        memcpy(cut, file, i);
        EACH(CCRSACryptorImport(cut, i, &key) == kCCDecodeError);
        __real_free(cut);
        file[i] ^= (uint8_t)(1u << (i % 8));
        /* Another odd modulus is another key; it only has to be whole. */
        if (CCRSACryptorImport(file, size, &key) == kCCSuccess) {
            room = sizeof(back);
            EACH(CCRSACryptorExport(key, back, &room) == kCCSuccess);
            CCRSACryptorRelease(key);
        }
        file[i] ^= (uint8_t)(1u << (i % 8));
    }

    size = sizeof(file);
    CHECK(CCRSACryptorExport(priv, file, &size) == kCCSuccess);
    room = size - 1;
    CHECK(CCRSACryptorExport(priv, back, &room) == kCCBufferTooSmall && room == size);
    for (size_t i = 0; i < size; i++) {
        uint8_t *cut = __real_malloc(i == 0 ? 1 : i);

        memcpy(cut, file, i);
        EACH(CCRSACryptorImport(cut, i, &key) == kCCDecodeError);
        __real_free(cut);
        /* What is still taken has to be the same key. */
        file[i] ^= (uint8_t)(1u << (i % 8));
        if (CCRSACryptorImport(file, size, &key) == kCCSuccess) {
            half = CCRSACryptorCreatePublicKeyFromPrivateKey(key);
            EACH(CCRSAGetKeyType(key) == ccRSAKeyPrivate && same_modulus(half, pub));
            CCRSACryptorRelease(half);
            CCRSACryptorRelease(key);
        }
        file[i] ^= (uint8_t)(1u << (i % 8));
    }
    CHECK(CCRSACryptorImport(file, size, &key) == kCCSuccess);
    room = sizeof(back);
    CHECK(CCRSACryptorExport(key, back, &room) == kCCSuccess && room == size &&
          memcmp(file, back, size) == 0);
    CCRSACryptorRelease(key);
    STARVE(CCRSACryptorImport(file, size, &key) == kCCSuccess, CCRSACryptorRelease(key));
    CHECK(CCRSACryptorImport(NULL, size, &key) == kCCParamError);
}

/*
 * A prime of 1024 bits whose first 127 bytes are a prime too. About one prime in 700
 * is like that, and on such a key Apple's CommonRSA.c still expects its "bad prime",
 * the prime and the prime without its last byte, to be refused.
 */
static const uint8_t prime_in_prime[] = {
    0xc0, 0xe5, 0x2c, 0xef, 0x77, 0xbb, 0xaf, 0xdb, 0x83, 0xcd, 0x92, 0x7b, 0x33, 0x56, 0x65, 0x9d,
    0x01, 0xa1, 0x10, 0xf7, 0xa4, 0x08, 0x34, 0x3f, 0xa9, 0xd3, 0x5f, 0xc9, 0xc7, 0x44, 0x79, 0x11,
    0x33, 0x6a, 0x5b, 0x62, 0x65, 0x35, 0x89, 0xe7, 0x86, 0x98, 0x8d, 0x69, 0x3e, 0x3b, 0xfa, 0x26,
    0x68, 0x7a, 0xfa, 0xbc, 0xb6, 0x15, 0x0c, 0xd3, 0x5f, 0xd7, 0x34, 0x30, 0x6f, 0x66, 0x22, 0xc2,
    0xe7, 0xc9, 0x3a, 0x5c, 0x5b, 0xeb, 0xde, 0x33, 0x00, 0x26, 0xff, 0x70, 0x1a, 0x7c, 0xfb, 0x85,
    0x34, 0x90, 0x93, 0xb6, 0xb3, 0x1e, 0x0d, 0x7c, 0x4e, 0x79, 0x2e, 0x20, 0x57, 0x73, 0x26, 0x3f,
    0x91, 0xbe, 0xe8, 0xb2, 0xf4, 0x2a, 0x30, 0xd8, 0x5f, 0x92, 0x2e, 0xb7, 0x9c, 0x9f, 0xe7, 0x38,
    0x8f, 0x17, 0xcf, 0x1e, 0xec, 0x1f, 0x69, 0x6b, 0x21, 0x44, 0xce, 0xfe, 0x85, 0x71, 0xc3, 0xd9,
};

/* The product of two primes of 256 bits. */
static const uint8_t two_factors[] = {
    0xdc, 0x41, 0x27, 0x3f, 0x91, 0x8e, 0xff, 0x64, 0x1f, 0xb8, 0x7c, 0xbe, 0x47, 0x02, 0x74, 0x91,
    0xdf, 0x4c, 0x9b, 0x38, 0xfe, 0xee, 0x4f, 0xe5, 0xa4, 0x13, 0x52, 0x83, 0x9e, 0x0b, 0x57, 0x95,
    0xbf, 0x6d, 0xd0, 0xef, 0x83, 0xe2, 0x4c, 0xb2, 0xce, 0x6d, 0x75, 0x18, 0x05, 0x72, 0xe6, 0x63,
    0xb4, 0xcf, 0x6e, 0x44, 0x2e, 0x79, 0xee, 0xee, 0x75, 0x59, 0x5d, 0x4a, 0x1d, 0xd2, 0xa6, 0x01};

static bool is_prime(const uint8_t *number, size_t size)
{
    CCStatus status = kCCSuccess;
    CCBigNumRef n = CCBigNumFromData(&status, number, size);
    const bool prime = n != NULL && CCBigNumIsPrime(&status, n);

    CCBigNumFree(n);
    return prime && status == kCCSuccess;
}

/* Whether a private key gives a result; releases it. One that gives none has to leave
   the output alone. */
static bool rsa_works(CCRSACryptorRef key)
{
    uint8_t in[RSA_BYTES] = {0, 2, 3}, out[RSA_BYTES] = {0};
    static const uint8_t zeros[RSA_BYTES];
    const size_t bytes = ((size_t)CCRSAGetKeySize(key) + 7) / 8;
    size_t size = sizeof(out);
    const bool works = CCRSACryptorCrypt(key, in, bytes, out, &size) == kCCSuccess;

    CHECK(bytes <= RSA_BYTES);
    CHECK(works || memcmp(out, zeros, sizeof(out)) == 0);
    CCRSACryptorRelease(key);
    return works;
}

static void test_rsa_components(CCRSACryptorRef pub, CCRSACryptorRef priv)
{
    static const uint8_t e[] = {1, 0, 1}, even[] = {1, 0, 0}, one[] = {1};
    uint8_t m[RSA_BYTES], d[RSA_BYTES], p[RSA_BYTES], q[RSA_BYTES], small[4];
    size_t nm = sizeof(m), nd = sizeof(d), np = sizeof(p), nq = sizeof(q), ns = sizeof(small);
    size_t dp, dq, qinv;
    uint8_t small_q[RSA_BYTES];
    CCRSACryptorRef key = NULL;

    CHECK(CCRSAGetKeyComponents(priv, m, &nm, d, &nd, p, &np, q, &nq) == kCCSuccess);
    CHECK(nm == RSA_BYTES && np == RSA_BYTES / 2 && nq == RSA_BYTES / 2);
    CHECK(CCRSAGetKeyComponents(priv, small, &ns, d, &nd, p, &np, q, &nq) == kCCParamError);
    nd = sizeof(d);
    np = nq = sizeof(p);
    CHECK(CCRSAGetKeyComponents(priv, m, &nm, d, &nd, p, &np, q, &nq) == kCCSuccess);
    secret = p;
    secret_size = np;
#define FROM_PRIMES(_e_, _p_, _np_, _q_, _nq_)                                                     \
    CCRSACryptorCreateFromData(ccRSAKeyPrivate, NULL, 0, _e_, sizeof(_e_), _p_, _np_, _q_, _nq_,   \
                               &key)
    CHECK(FROM_PRIMES(e, p, np, q, nq) == kCCSuccess && CCRSAGetKeySize(key) == RSA_BITS);
    CHECK(CCRSAGetCRTComponentsSizes(key, &dp, &dq, &qinv) == kCCSuccess && dp <= np && dq <= nq);
    CHECK(CCRSAGetCRTComponentsSizes(pub, &dp, &dq, &qinv) == kCCParamError);
    CCRSACryptorRelease(key);
    CHECK(FROM_PRIMES(e, q, nq, p, np) == kCCSuccess);
    CCRSACryptorRelease(key);
    CHECK(FROM_PRIMES(even, p, np, q, nq) != kCCSuccess);
    CHECK(FROM_PRIMES(one, p, np, q, nq) != kCCSuccess);
    CHECK(FROM_PRIMES(e, p, np, p, np) != kCCSuccess);
    /* As on macOS, numbers that are not prime are taken. Such a key gives nothing, so
       it cannot tell a factor either. */
    CHECK(FROM_PRIMES(e, two_factors, sizeof(two_factors), q, nq) == kCCSuccess && !rsa_works(key));
    CHECK(FROM_PRIMES(e, p, np, two_factors, sizeof(two_factors)) == kCCSuccess && !rsa_works(key));
    /* Of a shorter one, a byte is what makes the difference. */
    p[np - 2] |= 1;
    CHECK(FROM_PRIMES(e, p, np - 1, q, nq) != kCCSuccess);
    CHECK(FROM_PRIMES(e, q, nq, p, np - 1) != kCCSuccess);
    CHECK(FROM_PRIMES(e, prime_in_prime, sizeof(prime_in_prime), prime_in_prime,
                      sizeof(prime_in_prime) - 1) != kCCSuccess);
    np = sizeof(p);
    ns = sizeof(small_q);
    CHECK(CCRSAGetKeyComponents(priv, m, &nm, d, &nd, p, &np, small_q, &ns) == kCCSuccess);
    /* A changed bit may make another prime. */
    for (size_t i = 0; i < np; i += 3) {
        p[i] ^= 2;
        if (FROM_PRIMES(e, p, np, q, nq) == kCCSuccess) {
            EACH(rsa_works(key) == is_prime(p, np));
        }
        p[i] ^= 2;
    }

#define RECOVER(_d_, _nd_) CCRSACryptorRecoverPrivateKey(m, nm, e, sizeof(e), _d_, _nd_, &key)
    CHECK(RECOVER(d, nd) == kCCSuccess && CCRSAGetKeySize(key) == RSA_BITS);
    CCRSACryptorRelease(key);
    d[nd / 2] ^= 1;
    CHECK(RECOVER(d, nd) != kCCSuccess);
    d[nd / 2] ^= 1;
    no_randomness = true;
    CHECK(RECOVER(d, nd) != kCCSuccess);
    no_randomness = false;
    CHECK(secrets_seen == 0);
    secret = NULL;

#define FROM_MODULUS(_e_)                                                                          \
    CCRSACryptorCreateFromData(ccRSAKeyPublic, m, nm, _e_, sizeof(_e_), NULL, 0, NULL, 0, &key)
    CHECK(FROM_MODULUS(e) == kCCSuccess && same_modulus(key, pub));
    CCRSACryptorRelease(key);
    CHECK(FROM_MODULUS(even) != kCCSuccess && FROM_MODULUS(one) != kCCSuccess);
    m[nm - 1] ^= 1;
    CHECK(FROM_MODULUS(e) != kCCSuccess);
    CHECK(CCRSACryptorCreateFromData(ccRSABadKey, m, nm, e, 3, p, np, q, nq, &key) ==
          kCCParamError);
}

static void test_rsa(void)
{
    CCRSACryptorRef pub = NULL, priv = NULL, a, b;

    CHECK(CCRSACryptorGeneratePair(RSA_BITS, 65537, &pub, &priv) == kCCSuccess);
    test_rsa_signature(pub, priv);
    test_rsa_encryption(pub, priv);
    test_rsa_files(pub, priv);
    test_rsa_components(pub, priv);
    STARVE(CCRSACryptorGeneratePair(RSA_BITS, 65537, &a, &b) == kCCSuccess, {
        CCRSACryptorRelease(a);
        CCRSACryptorRelease(b);
    });
    CHECK(CCRSACryptorGeneratePair(4096 + 64, 65537, &a, &b) == kCCParamError);
    CHECK(CCRSACryptorGeneratePair(RSA_BITS, 65536, &a, &b) != kCCSuccess);
    CHECK(CCRSACryptorGeneratePair(511, 65537, &a, &b) != kCCSuccess);
    /* Security makes one of this length with the same function (R75). */
    CHECK(CCRSACryptorGeneratePair(512, 65537, &a, &b) == kCCSuccess);
    CCRSACryptorRelease(a);
    CCRSACryptorRelease(b);
    no_randomness = true;
    CHECK(CCRSACryptorGeneratePair(RSA_BITS, 65537, &a, &b) != kCCSuccess && a == NULL);
    no_randomness = false;
    CCRSACryptorRelease(NULL);
    CHECK(CCRSAGetKeyType(NULL) == ccRSABadKey && CCRSAGetKeySize(NULL) == kCCParamError);
    CCRSACryptorRelease(pub);
    CCRSACryptorRelease(priv);
}

/* ---- Diffie-Hellman ------------------------------------------------------ */

#define DH_BYTES 192

static void test_dh(void)
{
    uint8_t ya[DH_BYTES], yb[DH_BYTES], za[DH_BYTES], zb[DH_BYTES], x[DH_BYTES];
    size_t na = sizeof(ya), nb = sizeof(yb), nz = sizeof(za), nw = sizeof(zb);
    CCDHRef a = CCDHCreate(kCCDHRFC3526Group5), b = CCDHCreate(kCCDHRFC3526Group5);
    CCDHRef c = NULL;
    ccdh_full_ctx_t inside = (ccdh_full_ctx_t)a;
    const cc_size n = ccdh_ctx_n(inside);

    CHECK(a != NULL && b != NULL && CCDHCreate(2) == NULL);
    CHECK(CCDHGenerateKey(b, yb, &nb) == 0 && nb == DH_BYTES);
    /* No private key yet. */
    CHECK(CCDHComputeKey(za, &nz, yb, nb, a) != 0);
    CHECK(CCDHGenerateKey(a, ya, &na) == 0 && na == DH_BYTES);
    nz = sizeof(za);
    CHECK(CCDHComputeKey(za, &nz, yb, nb, a) == 0 && CCDHComputeKey(zb, &nw, ya, na, b) == 0);
    CHECK(nz == nw && memcmp(za, zb, nz) == 0);
    nz = 10;
    CHECK(CCDHComputeKey(za, &nz, yb, nb, a) == -1 && nz == DH_BYTES);
    na = 10;
    CHECK(CCDHGenerateKey(a, ya, &na) == -1 && na == DH_BYTES);
    CHECK(CCDHGenerateKey(a, ya, &na) == 0);
    memset(yb, 0, sizeof(yb));
    CHECK(CCDHComputeKey(za, &nz, yb, nb, a) != 0); /* 0 */
    yb[nb - 1] = 1;
    CHECK(CCDHComputeKey(za, &nz, yb, nb, a) != 0); /* 1 */
    ccn_write_uint(n, cczp_prime(ccdh_gp_zp(ccdh_ctx_gp(inside))), sizeof(yb), yb);
    CHECK(CCDHComputeKey(za, &nz, yb, nb, a) != 0); /* p */
    yb[nb - 1] ^= 1;
    CHECK(CCDHComputeKey(za, &nz, yb, nb, a) != 0); /* p - 1 */
    memset(yb, 0xff, sizeof(yb));
    CHECK(CCDHComputeKey(za, &nz, yb, nb, a) != 0);
    CHECK(CCDHComputeKey(NULL, &nz, yb, nb, a) == kCCParamError);
    no_randomness = true;
    CHECK(CCDHGenerateKey(b, yb, &nb) != 0);
    no_randomness = false;

    ccn_write_uint(n, ccdh_ctx_x(inside), 32, x);
    secret = x;
    secret_size = 32;
    CCDHRelease(a);
    CHECK(secrets_seen == 0);
    secret = NULL;
    CCDHRelease(b);
    CCDHRelease(NULL);
    STARVE((c = CCDHCreate(kCCDHRFC3526Group5)) != NULL, CCDHRelease(c));
}

/* ---- big numbers --------------------------------------------------------- */

static CCBigNumRef number(const char *hex)
{
    CCStatus status = kCCSuccess;

    return CCBigNumFromHexString(&status, hex);
}

/* All that uses memory, one after the other; true when none of it failed. */
static bool arithmetic(CCBigNumRef a, CCBigNumRef b, CCBigNumRef m)
{
    CCStatus status = kCCSuccess;
    CCBigNumRef r = CCCreateBigNum(&status);
    CCBigNumRef q = r == NULL ? NULL : CCBigNumCopy(&status, a);
    CCBigNumRef s = q == NULL ? NULL : CCBigNumFromData(&status, "0123456789abcdef", 16);
    CCBigNumRef random = s == NULL ? NULL : CCBigNumCreateRandom(&status, 200, 200, 3);
    char *text = random == NULL ? NULL : CCBigNumToDecimalString(&status, a);
    char *hex = text == NULL ? NULL : CCBigNumToHexString(&status, a);
    CCBigNumRef back = hex == NULL ? NULL : CCBigNumFromDecimalString(&status, text);
    uint32_t rest = 0;
    bool good = back != NULL && CCBigNumCompare(back, a) == 0 &&
                CCBigNumMul(r, a, b) == kCCSuccess && CCBigNumDiv(q, s, r, b) == kCCSuccess &&
                CCBigNumCompare(q, a) == 0 && CCBigNumIsZero(&status, s) &&
                CCBigNumAdd(r, a, b) == kCCSuccess && CCBigNumSub(r, r, b) == kCCSuccess &&
                CCBigNumCompare(r, a) == 0 && CCBigNumAddI(r, r, 77) == kCCSuccess &&
                CCBigNumSubI(r, r, 77) == kCCSuccess &&
                CCBigNumLeftShift(r, r, 131) == kCCSuccess &&
                CCBigNumRightShift(r, r, 131) == kCCSuccess && CCBigNumCompare(r, a) == 0 &&
                CCBigNumMulI(r, r, 3) == kCCSuccess && CCBigNumModI(&rest, r, 3) == kCCSuccess &&
                rest == 0 && CCBigNumMod(q, a, m) == kCCSuccess &&
                CCBigNumMulMod(r, q, q, m) == kCCSuccess && CCBigNumSetI(s, 2) == kCCSuccess &&
                CCBigNumModExp(q, a, s, m) == kCCSuccess && CCBigNumCompare(q, r) == 0;

    free(text);
    free(hex);
    CCBigNumRef all[] = {r, q, s, random, back};
    for (size_t i = 0; i < 5; i++) {
        if (all[i] != NULL) {
            CCBigNumFree(all[i]);
        }
    }
    return good;
}

static void test_numbers(void)
{
    CCStatus status = kCCSuccess;
    CCBigNumRef a = number("123456789abcdef0fedcba98765432100112233445566778899aabbccddeeff0");
    CCBigNumRef b = number("fedcba9876543210ffffffffffffffff");
    CCBigNumRef m = number("ffffffffffffffffffffffffffffff61");
    CCBigNumRef zero = CCCreateBigNum(&status);
    CCBigNumRef r = CCCreateBigNum(&status);
    uint32_t small = 5;
    char *text;

    CHECK(a != NULL && b != NULL && m != NULL && zero != NULL && r != NULL);
    STARVE(arithmetic(a, b, m), (void)0);
    /* By zero is 0 and no error, as on macOS; a power has to have an odd modulus. */
    CHECK(CCBigNumSetI(r, 5) == kCCSuccess && CCBigNumDiv(r, NULL, a, zero) == kCCSuccess &&
          CCBigNumIsZero(&status, r));
    CHECK(CCBigNumSetI(r, 5) == kCCSuccess && CCBigNumDiv(NULL, r, a, zero) == kCCSuccess &&
          CCBigNumIsZero(&status, r));
    CHECK(CCBigNumSetI(r, 5) == kCCSuccess && CCBigNumMod(r, a, zero) == kCCSuccess &&
          CCBigNumIsZero(&status, r));
    CHECK(CCBigNumSetI(r, 5) == kCCSuccess && CCBigNumMulMod(r, a, b, zero) == kCCSuccess &&
          CCBigNumIsZero(&status, r));
    CHECK(CCBigNumModI(&small, a, 0) == kCCSuccess && small == 0);
    CHECK(CCBigNumModExp(r, a, b, zero) == kCCParamError);
    CHECK(CCBigNumModExp(r, b, b, a) == kCCParamError);
    CHECK(CCBigNumSetI(r, 1) == kCCSuccess && CCBigNumModExp(r, a, b, r) == kCCParamError);
    (void)CCBigNumGetI(&status, a);
    CHECK(status == kCCOverflow);

    {
        const long before = blocks;

        status = kCCSuccess;
        CHECK(number("12g4") == NULL);
        CHECK(CCBigNumFromHexString(&status, "zz") == NULL && status == kCCDecodeError);
        CHECK(CCBigNumFromDecimalString(&status, "12a") == NULL && status == kCCDecodeError);
        CHECK(CCBigNumCreateRandom(&status, 10, 10, 11) == NULL && status == kCCParamError);
        no_randomness = true;
        CHECK(CCBigNumCreateRandom(&status, 100, 100, 1) == NULL && status == kCCRNGFailure);
        no_randomness = false;
        CHECK(blocks == before);
    }
    text = CCBigNumToHexString(&status, b);
    CHECK(text != NULL && strcmp(text, "FEDCBA9876543210FFFFFFFFFFFFFFFF") == 0);
    free(text);
    CHECK(CCBigNumIsPrime(&status, m) && !CCBigNumIsPrime(&status, b));
    CHECK(CCBigNumSetI(r, 65537) == kCCSuccess && CCBigNumIsPrime(&status, r));

    CCBigNumRef all[] = {a, b, m, zero, r};
    for (size_t i = 0; i < 5; i++) {
        CCBigNumFree(all[i]);
    }
}

/* ---- digests ------------------------------------------------------------- */

static void test_digests(void)
{
    static const uint8_t key[200] = {1, 2, 3};
    uint8_t one[64], two[64], three[64], message[301];

    memset(message, 0x3c, sizeof(message));
    for (CCDigestAlgorithm alg = 1; alg <= kCCDigestSHA3_512; alg++) {
        CCDigestRef digest = CCDigestCreate(alg);
        CCDigestRef again;
        CCHmacContextRef mac, copy;
        size_t n;

        if (digest == NULL) {
            continue;
        }
        n = CCDigestGetOutputSize(alg);
        again = CCDigestCreateByOID(CCDigestOID(digest), CCDigestOIDLen(digest));
        CHECK(CCDigestOIDLen(digest) >= 7 && CCDigestOID(digest)[0] == 6);
        CHECK(again != NULL && CCDigestGetOutputSizeFromRef(again) == n);
        CHECK(CCDigestUpdate(again, message, sizeof(message)) == 0);
        CHECK(CCDigestFinal(again, one) == 0 && CCDigest(alg, message, sizeof(message), two) == 0);
        CHECK(memcmp(one, two, n) == 0);
        CCDigestDestroy(digest);
        CCDigestDestroy(again);

        mac = CCHmacCreate(alg, key, sizeof(key));
        CHECK(mac != NULL && CCHmacOutputSizeFromRef(mac) == n);
        CCHmacUpdate(mac, message, 150);
        copy = CCHmacClone(mac);
        CHECK(copy != NULL);
        CCHmacUpdate(mac, message, 151);
        CCHmacUpdate(copy, message, 151);
        CCHmacFinal(mac, one);
        CCHmacFinal(copy, two);
        CCHmacOneShot(alg, key, sizeof(key), message, sizeof(message), three);
        CHECK(memcmp(one, two, n) == 0 && memcmp(one, three, n) == 0);
        CCHmacDestroy(mac);
        CCHmacDestroy(copy);
        STARVE((mac = CCHmacCreate(alg, key, sizeof(key))) != NULL, CCHmacDestroy(mac));
    }
    CHECK(CCHmacCreate(kCCDigestNone, key, 1) == NULL);
    CHECK(CCDigestCreateByOID((const uint8_t *)"\x06\x01\x00", 3) == NULL);

    {
        uint8_t cmac_key[16];
        CCCmacContextPtr cmac;

        memcpy(cmac_key, "sixteen bytes...", sizeof(cmac_key));
        cmac = CCAESCmacCreate(cmac_key, sizeof(cmac_key));
        CHECK(cmac != NULL);
        secret = cmac_key;
        secret_size = sizeof(cmac_key);
        CCAESCmacDestroy(cmac);
        CHECK(secrets_seen == 0);
        secret = NULL;
        CHECK(CCAESCmacCreate(cmac_key, 15) == NULL);
        STARVE((cmac = CCAESCmacCreate(cmac_key, 16)) != NULL, CCAESCmacDestroy(cmac));
    }
}

/* ---- what the library alone calls of corecrypto -------------------------- */

static void test_checksum(void)
{
    static const uint8_t key[25] = "eight+16+byteslong.keys!";
    static const uint8_t zero_iv[8];
    uint8_t message[24], iv[8], last[8], want[8];
    struct ccdes_key schedule;
    uint32_t sum;

    memset(message, 0x77, 21);
    memset(message + 21, 0, 3);
    ccdes_init(&schedule, 8, key);
    CHECK(ccdes_cbc_mac(&schedule, message, 24, want) == 0);
    sum = CCDesCBCCksum(message, last, 24, (void *)key, 8, (void *)zero_iv);
    CHECK(memcmp(last, want, 8) == 0);
    CHECK(sum ==
          ((uint32_t)want[4] << 24 | (uint32_t)want[5] << 16 | (uint32_t)want[6] << 8 | want[7]));
    /* A short last block counts as one filled with zeros. */
    message[21] = 0xee;
    CHECK(CCDesCBCCksum(message, last, 21, (void *)key, 8, (void *)zero_iv) == sum &&
          memcmp(last, want, 8) == 0);
    /* The first block may as well be in the vector. */
    memcpy(iv, message, 8);
    message[21] = 0;
    memset(message, 0, 8);
    CHECK(CCDesCBCCksum(message, NULL, 24, (void *)key, 8, iv) == sum);
    CHECK(CCDesCBCCksum(message, last, 24, (void *)key, 24, iv) != sum);
    CHECK(CCDesCBCCksum(message, last, 24, (void *)key, 7, iv) == 0 &&
          memcmp(last, zero_iv, 8) == 0);
}

static void test_stream(void)
{
    static const uint8_t key[32] = {9}, nonce[12] = {7};
    uint8_t whole[256], parts[256];

    memset(whole, 0x42, sizeof(whole));
    memcpy(parts, whole, sizeof(whole));
    CHECK(ccchacha20(key, nonce, 5, sizeof(whole), whole, whole) == 0);
    CHECK(ccchacha20(key, nonce, 5, 128, parts, parts) == 0);
    CHECK(ccchacha20(key, nonce, 7, 128, parts + 128, parts + 128) == 0);
    CHECK(memcmp(whole, parts, sizeof(whole)) == 0);
    /* The counter has 32 bits and never starts over. */
    CHECK(ccchacha20(key, nonce, 0xffffffff, 64, parts, parts) == 0);
    CHECK(ccchacha20(key, nonce, 0xffffffff, 65, parts, parts) == CCERR_PARAMETER);
    CHECK(ccchacha20(NULL, nonce, 0, 1, parts, parts) == CCERR_PARAMETER);
    CHECK(CCCryptorChaCha20(NULL, 32, nonce, 12, 0, parts, 1, parts) == kCCParamError);
}

static void test_mac_and_kdf(void)
{
    static const uint8_t key[16] = {3};
    const struct ccmode_cbc *cbc = ccaes_cbc_encrypt_mode();
    uint8_t whole[16], tag[17], out[32];

    CHECK(cccmac_one_shot_generate(cbc, sizeof(key), key, 5, "hello", 16, whole) == 0);
    for (size_t size = 0; size <= sizeof(tag); size++) {
        cccmac_ctx_t ctx = malloc(cccmac_ctx_size(cbc));

        CHECK(ctx != NULL && cccmac_init(cbc, ctx, sizeof(key), key) == 0);
        cccmac_update(ctx, 5, "hello");
        if (size == 0 || size > 16) {
            CHECK(cccmac_final_generate(ctx, size, tag) != 0);
        }
        else {
            CHECK(cccmac_final_generate(ctx, size, tag) == 0 && memcmp(tag, whole, size) == 0);
        }
        free(ctx);
    }
    CHECK(ccansikdf_x963(ccsha256_di(), sizeof(key), key, 0, NULL, sizeof(out), out) == 0);
    CHECK(ccansikdf_x963(ccsha256_di(), sizeof(key), key, 0, NULL, sizeof(out), NULL) != 0);
    CHECK(ccansikdf_x963(NULL, sizeof(key), key, 0, NULL, sizeof(out), out) != 0);
}

/* ---- cryptors ------------------------------------------------------------ */

struct kind {
    CCMode mode;
    CCAlgorithm cipher;
    size_t key_size;
    CCPadding padding;
};

static const uint8_t cryptor_key[32] = {9, 8, 7, 6, 5, 4, 3, 2, 1};
static const uint8_t cryptor_iv[16] = {0x11, 0x22, 0x33};

static CCCryptorRef cryptor_of(const struct kind *kind, CCOperation op)
{
    CCCryptorRef cryptor = NULL;

    EACH(CCCryptorCreateWithMode(op, kind->mode, kind->cipher, kind->padding, cryptor_iv,
                                 cryptor_key, kind->key_size, cryptor_iv, 16, 0, 0,
                                 &cryptor) == kCCSuccess);
    return cryptor;
}

/* `size` bytes through a cryptor in pieces of a pattern; 0 is all at once. */
static CCCryptorStatus in_pieces(const struct kind *kind, CCOperation op, const uint8_t *in,
                                 size_t size, size_t pattern, uint8_t *out, size_t *out_size)
{
    CCCryptorRef cryptor = cryptor_of(kind, op);
    CCCryptorStatus rc = kCCSuccess;
    size_t used = 0, made = 0, moved = 0;

    for (size_t turn = 1; rc == kCCSuccess && used < size; turn++) {
        size_t piece = pattern == 0 ? size : 1 + (pattern * turn * 7 + turn * turn) % (pattern + 3);

        if (piece > size - used) {
            piece = size - used;
        }
        rc = CCCryptorUpdate(cryptor, in + used, piece, out + made,
                             CCCryptorGetOutputLength(cryptor, piece, false), &moved);
        used += piece;
        made += moved;
    }
    if (rc == kCCSuccess) {
        rc = CCCryptorFinal(cryptor, out + made, 32, &moved);
        made += moved;
    }
    CCCryptorRelease(cryptor);
    *out_size = made;
    return rc;
}

/* However the data comes, the bytes are those of one piece, and go back. */
static void test_pieces(void)
{
    static const struct kind kinds[] = {
        {kCCModeCBC, kCCAlgorithmAES, 32, ccNoPadding},
        {kCCModeCBC, kCCAlgorithmAES, 16, ccPKCS7Padding},
        {kCCModeCBC, kCCAlgorithmAES, 16, ccCBCCTS3},
        {kCCModeECB, kCCAlgorithmAES, 16, ccPKCS7Padding},
        {kCCModeCBC, kCCAlgorithmDES, 8, ccPKCS7Padding},
        {kCCModeCBC, kCCAlgorithmDES, 8, ccCBCCTS3},
        {kCCModeCTR, kCCAlgorithmAES, 16, ccNoPadding},
        {kCCModeCFB, kCCAlgorithmAES, 16, ccNoPadding},
        {kCCModeCFB8, kCCAlgorithmAES, 16, ccNoPadding},
        {kCCModeOFB, kCCAlgorithmAES, 16, ccNoPadding},
        {kCCModeRC4, kCCAlgorithmRC4, 16, ccNoPadding},
    };
    uint8_t plain[120], whole[160], parts[160], back[160];

    for (size_t i = 0; i < sizeof(plain); i++) {
        plain[i] = (uint8_t)(i * 37 + 5);
    }
    for (size_t k = 0; k < sizeof(kinds) / sizeof(kinds[0]); k++) {
        const struct kind *kind = &kinds[k];
        const size_t block = kind->cipher == kCCAlgorithmDES ? 8 : 16;
        const unsigned long before = failed;

        for (size_t size = block; size <= sizeof(plain); size++) {
            const bool blocks_only = kind->padding == ccNoPadding && kind->mode == kCCModeCBC;
            size_t whole_size, parts_size, back_size;

            if (blocks_only && size % block != 0) {
                EACH(in_pieces(kind, kCCEncrypt, plain, size, 5, parts, &parts_size) ==
                     kCCAlignmentError);
                continue;
            }
            EACH(in_pieces(kind, kCCEncrypt, plain, size, 0, whole, &whole_size) == kCCSuccess);
            EACH(whole_size ==
                 (kind->padding == ccPKCS7Padding ? (size / block + 1) * block : size));
            for (size_t pattern = 1; pattern < 45; pattern += 4) {
                EACH(in_pieces(kind, kCCEncrypt, plain, size, pattern, parts, &parts_size) ==
                     kCCSuccess);
                EACH(parts_size == whole_size && memcmp(parts, whole, whole_size) == 0);
                EACH(in_pieces(kind, kCCDecrypt, whole, whole_size, pattern, back, &back_size) ==
                     kCCSuccess);
                EACH(back_size == size && memcmp(back, plain, size) == 0);
            }
        }
        CHECK(failed == before);
    }
}

/* What a caller may ask for and no other program here does. */
static void test_cryptor_limits(void)
{
    static const struct kind xts = {kCCModeXTS, kCCAlgorithmAES, 16, ccPKCS7Padding};
    static const struct kind gcm = {kCCModeGCM, kCCAlgorithmAES, 16, ccNoPadding};
    static const struct kind ccm = {kCCModeCCM, kCCAlgorithmAES, 16, ccNoPadding};
    static const struct kind cts = {kCCModeCBC, kCCAlgorithmAES, 16, ccCBCCTS3};
    static const struct kind cbc = {kCCModeCBC, kCCAlgorithmAES, 16, ccNoPadding};
    const uint8_t plain[48] = "forty-eight bytes, which is three whole blocks";
    uint8_t out[64], back[64], tag[16], long_nonce[17] = {0};
    CCCryptorRef cryptor, other;
    size_t moved = 0;

    /* Both directions of one cryptor. */
    cryptor = cryptor_of(&xts, kCCBoth);
    CHECK(CCCryptorEncryptDataBlock(cryptor, cryptor_iv, plain, 47, out) == kCCSuccess);
    CHECK(CCCryptorDecryptDataBlock(cryptor, cryptor_iv, out, 47, back) == kCCSuccess);
    CHECK(memcmp(back, plain, 47) == 0);
    CHECK(CCCryptorUpdate(cryptor, plain, 16, out, 64, &moved) == kCCParamError);
    CHECK(CCCryptorFinal(cryptor, out, 64, &moved) == kCCSuccess && moved == 0);
    CCCryptorRelease(cryptor);
    cryptor = cryptor_of(&gcm, kCCBoth);
    CHECK(CCCryptorGCMSetIV(cryptor, cryptor_iv, 12) == kCCSuccess);
    CCCryptorRelease(cryptor);

    /* No operation, no algorithm, no such pair of mode and padding. */
    other = (CCCryptorRef)(uintptr_t)1;
    CHECK(CCCryptorCreate(2, kCCAlgorithmAES, 0, cryptor_key, 16, NULL, &other) == kCCParamError);
    CHECK(other == NULL);
    CHECK(CCCryptorCreate(kCCEncrypt, 99, 0, cryptor_key, 16, NULL, &other) == kCCParamError);
    CHECK(CCCryptorCreateWithMode(kCCEncrypt, kCCModeGCM, kCCAlgorithmDES, ccNoPadding, NULL,
                                  cryptor_key, 8, NULL, 0, 0, 0, &other) == kCCUnimplemented);
    CHECK(CCCryptorCreateWithMode(kCCEncrypt, kCCModeECB, kCCAlgorithmAES, ccCBCCTS3, NULL,
                                  cryptor_key, 16, NULL, 0, 0, 0, &other) == kCCUnimplemented);

    /* Less than a block has nothing to steal from. */
    cryptor = cryptor_of(&cts, kCCEncrypt);
    CHECK(CCCryptorUpdate(cryptor, plain, 15, out, 64, &moved) == kCCSuccess && moved == 0);
    CHECK(CCCryptorFinal(cryptor, out, 64, &moved) == kCCAlignmentError && moved == 0);
    CCCryptorRelease(cryptor);

    /* GCM's calls are for GCM. */
    cryptor = cryptor_of(&cbc, kCCEncrypt);
    CHECK(CCCryptorGCMSetIV(cryptor, cryptor_iv, 12) == kCCParamError);
    CHECK(CCCryptorGCMAddAAD(cryptor, plain, 16) == kCCParamError);
    CHECK(CCCryptorGCMEncrypt(cryptor, plain, 16, out) == kCCParamError);
    CHECK(CCCryptorGCMFinalize(cryptor, tag, 16) == kCCParamError);
    CHECK(CCCryptorGCMReset(cryptor) == kCCParamError);
    CCCryptorRelease(cryptor);

    /* The IV comes first, the associated data before the text. */
    cryptor = cryptor_of(&gcm, kCCEncrypt);
    CHECK(CCCryptorGCMAddAAD(cryptor, plain, 16) == kCCUnspecifiedError);
    CHECK(CCCryptorGCMEncrypt(cryptor, plain, 16, out) == kCCUnspecifiedError);
    moved = 16;
    CHECK(CCCryptorGCMFinal(cryptor, tag, &moved) == kCCUnspecifiedError);
    CHECK(CCCryptorGCMSetIV(cryptor, cryptor_iv, 12) == kCCSuccess);
    CHECK(CCCryptorGCMEncrypt(cryptor, plain, 16, out) == kCCSuccess);
    CHECK(CCCryptorGCMAddAAD(cryptor, plain, 16) == kCCUnspecifiedError);
    CCCryptorRelease(cryptor);

    /* The old call for the tag refuses a length no tag has and writes nothing. The
       message goes on: the right length still gives its tag. Decrypting, it says
       nothing about a tag that differs, the caller compares. */
    for (CCOperation op = kCCEncrypt; op <= kCCDecrypt; op++) {
        static const size_t refused[] = {17, 18, 19, 20, 32};
        uint8_t want[16], got[32], same[32];

        CHECK(CCCryptorGCMOneshotEncrypt(kCCAlgorithmAES, cryptor_key, 16, cryptor_iv, 12, NULL, 0,
                                         plain, 48, out, want, 16) == kCCSuccess);
        cryptor = cryptor_of(&gcm, op);
        CHECK(CCCryptorGCMSetIV(cryptor, cryptor_iv, 12) == kCCSuccess);
        CHECK(CCCryptorGCMEncrypt(cryptor, op == kCCEncrypt ? plain : out, 48, back) == kCCSuccess);
        memset(got, 0xa5, sizeof(got));
        memset(same, 0xa5, sizeof(same));
        for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
            moved = refused[i];
            CHECK(CCCryptorGCMFinal(cryptor, got, &moved) == kCCUnspecifiedError);
            CHECK(memcmp(got, same, sizeof(got)) == 0);
        }
        moved = 16;
        CHECK(CCCryptorGCMFinal(cryptor, got, &moved) == kCCSuccess);
        CHECK(memcmp(got, want, 16) == 0 && memcmp(got + 16, same, 16) == 0);
        CCCryptorRelease(cryptor);
    }

    /* CCM's nonce and tag have 16 bytes each. */
    cryptor = cryptor_of(&ccm, kCCEncrypt);
    CHECK(CCCryptorGetParameter(cryptor, kCCParameterAuthTag, tag, &moved) == kCCParamError);
    CHECK(CCCryptorAddParameter(cryptor, kCCParameterIV, long_nonce, 17) == kCCParamError);
    CHECK(CCCryptorAddParameter(cryptor, kCCMacSize, NULL, 17) == kCCParamError);
    CHECK(CCCryptorUpdate(cryptor, plain, 16, out, 64, &moved) == kCCCallSequenceError);
    CHECK(CCCryptorAddParameter(cryptor, kCCMacSize, NULL, 16) == kCCSuccess);
    CHECK(CCCryptorAddParameter(cryptor, kCCParameterIV, cryptor_iv, 12) == kCCSuccess);
    CHECK(CCCryptorAddParameter(cryptor, kCCDataSize, NULL, 48) == kCCSuccess);
    CHECK(CCCryptorAddParameter(cryptor, kCCParameterAuthData, plain, 16) == kCCSuccess);
    CHECK(CCCryptorUpdate(cryptor, plain, 32, out, 64, &moved) == kCCSuccess);
    CHECK(CCCryptorFinal(cryptor, out, 64, &moved) == kCCCallSequenceError);
    CCCryptorRelease(cryptor);

    /* A cryptor in the caller's own memory takes what another made. */
    {
        uint64_t memory[1024];
        CCCryptorRef inside;

        CHECK(CCCryptorCreateFromDataWithMode(kCCDecrypt, kCCModeGCM, kCCAlgorithmAES, ccNoPadding,
                                              NULL, cryptor_key, 16, NULL, 0, 0, 0, memory,
                                              sizeof(memory), &inside, NULL) == kCCSuccess);
        cryptor = cryptor_of(&gcm, kCCEncrypt);
        CHECK(CCCryptorGCMSetIV(cryptor, cryptor_iv, 12) == kCCSuccess);
        CHECK(CCCryptorGCMSetIV(inside, cryptor_iv, 12) == kCCSuccess);
        CHECK(CCCryptorGCMEncrypt(cryptor, plain, 48, out) == kCCSuccess);
        CHECK(CCCryptorGCMFinalize(cryptor, tag, 16) == kCCSuccess);
        CHECK(CCCryptorGCMDecrypt(inside, out, 48, back) == kCCSuccess);
        CHECK(memcmp(back, plain, 48) == 0);
        CHECK(CCCryptorGCMFinalize(inside, tag, 16) == kCCSuccess);
        CCCryptorRelease(cryptor);
        CCCryptorRelease(inside);
    }
}

int main(void)
{
    /* LLVM's coverage runtime has asked for memory before. */
    const long before = blocks;

#if !defined(CC_USERSPACE)
    /* The kernel's build has no getentropy() to start from. */
    (void)ccrng_seed(48, "the coverage harness has the same entropy each run", 0, NULL, 0, NULL);
#endif
    test_checksum();
    test_stream();
    test_pieces();
    test_cryptor_limits();
    test_mac_and_kdf();
    test_digests();
    test_numbers();
    test_dh();
    test_ec();
    test_ec_short_numbers();
    test_rsa();
    CHECK(blocks == before);
    printf("interface: %lu passed, %lu failed\n", passed, failed);
    return failed != 0;
}
