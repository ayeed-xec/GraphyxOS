/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Files, signatures and numbers with bytes changed, put in and taken out, given
 * to every reader of the public-key interface. Nothing may step past the end of
 * a file, which has a block of its own for ASan, and what is taken has to be
 * whole: a private key signs for its public one, a file written again is the same.
 * Then cryptors of any kind get calls in any order, with the lengths the
 * interface says are enough in blocks of exactly that size.
 *
 *   fuzz [rounds [seed]]
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <CommonCrypto/CommonBigNum.h>
#include <CommonCrypto/CommonCrypto.h>
#include <CommonCrypto/CommonCryptorSPI.h>
#include <CommonCrypto/CommonDigestSPI.h>
#include <CommonCrypto/CommonECCryptor.h>
#include <CommonCrypto/CommonRSACryptor.h>

#define ROOM 2048

static uint64_t state;
static unsigned long now;
static unsigned long taken;
static unsigned long called; /* on a cryptor */

#define MUST(_c_)                                                                                  \
    do {                                                                                           \
        if (!(_c_)) {                                                                              \
            fprintf(stderr, "fuzz.c:%d: round %lu: %s\n", __LINE__, now, #_c_);                    \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

/* splitmix64 */
static uint64_t draw(void)
{
    uint64_t z = (state += 0x9e3779b97f4a7c15);

    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9;
    z = (z ^ (z >> 27)) * 0x94d049bb133111eb;
    return z ^ (z >> 31);
}

static size_t below(size_t bound)
{
    return bound == 0 ? 0 : (size_t)(draw() % bound);
}

struct file {
    uint8_t bytes[ROOM];
    size_t size;
};

/* A few changes to a copy of `from`, in a block of exactly its size. */
static uint8_t *changed(const struct file *from, size_t *size)
{
    static const uint8_t likely[] = {0x00, 0x01, 0x02, 0x03, 0x30, 0x7f, 0x80,
                                     0x81, 0x82, 0x84, 0x88, 0xff, 0xa0, 0x06};
    uint8_t work[ROOM + 8];
    size_t n = from->size;
    uint8_t *block;

    memcpy(work, from->bytes, n);
    for (size_t left = 1 + below(3); left != 0 && n != 0; left--) {
        /* Half of them at the front, where the headers are. */
        const size_t at = below(draw() % 2 == 0 && n > 12 ? 12 : n);
        const uint8_t byte = draw() % 2 == 0 ? likely[below(sizeof(likely))] : (uint8_t)draw();

        switch (below(5)) {
        case 0:
            work[at] ^= (uint8_t)(1u << below(8));
            break;
        case 1:
            work[at] = byte;
            break;
        case 2:
            memmove(work + at, work + at + 1, n - at - 1);
            n--;
            break;
        case 3:
            if (n < ROOM) {
                memmove(work + at + 1, work + at, n - at);
                work[at] = byte;
                n++;
            }
            break;
        default:
            n = at;
            break;
        }
    }
    block = malloc(n == 0 ? 1 : n);
    MUST(block != NULL);
    memcpy(block, work, n);
    *size = n;
    return block;
}

static void rsa_file(const struct file *from)
{
    size_t size, n1, n2;
    uint8_t *file = changed(from, &size);
    uint8_t digest[32] = {1}, signature[512], one[ROOM], two[ROOM];
    CCRSACryptorRef key = NULL, again = NULL;

    if (CCRSACryptorImport(file, size, &key) == kCCSuccess) {
        taken++;
        n1 = sizeof(one);
        MUST(CCRSACryptorExport(key, one, &n1) == kCCSuccess);
        MUST(CCRSACryptorImport(one, n1, &again) == kCCSuccess);
        n2 = sizeof(two);
        MUST(CCRSACryptorExport(again, two, &n2) == kCCSuccess);
        MUST(n1 == n2 && memcmp(one, two, n1) == 0);
        CCRSACryptorRelease(again);
        n1 = sizeof(signature);
        if (CCRSAGetKeyType(key) == ccRSAKeyPrivate) {
            CCRSACryptorRef pub = CCRSACryptorCreatePublicKeyFromPrivateKey(key);

            MUST(pub != NULL);
            MUST(CCRSACryptorSign(key, ccPKCS1Padding, digest, 32, kCCDigestSHA256, 0, signature,
                                  &n1) == kCCSuccess);
            MUST(CCRSACryptorVerify(pub, ccPKCS1Padding, digest, 32, kCCDigestSHA256, 0, signature,
                                    n1) == kCCSuccess);
            CCRSACryptorRelease(pub);
        }
        else {
            memset(signature, 0x5a, sizeof(signature));
            (void)CCRSACryptorVerify(key, ccPKCS1Padding, digest, 32, kCCDigestSHA256, 0, signature,
                                     (size_t)(CCRSAGetKeySize(key) + 7) / 8);
        }
        CCRSACryptorRelease(key);
    }
    free(file);
}

static void ec_file(const struct file *from, CCECKeyExternalFormat format, CCECKeyType type)
{
    size_t size, n = ROOM;
    uint8_t *file = changed(from, &size);
    uint8_t back[ROOM];
    CCECCryptorRef key = NULL;

    if (CCECCryptorImportKey(format, file, size, type, &key) == kCCSuccess) {
        taken++;
        MUST(CCECCryptorExportKey(format, back, &n, type, key) == kCCSuccess);
        MUST(n == size && memcmp(back, file, n) == 0);
        CCECCryptorRelease(key);
    }
    free(file);
}

static void ec_signature(const struct file *from, CCECCryptorRef pub, const uint8_t *digest)
{
    size_t size;
    uint8_t *file = changed(from, &size);
    uint32_t valid = 7;

    (void)CCECCryptorVerifyHash(pub, digest, 32, file, size, &valid);
    MUST(valid == (size == from->size && memcmp(file, from->bytes, size) == 0));
    free(file);
}

/* A number read is the number written, in the other base as well. */
static void number(const struct file *from, bool hex)
{
    size_t size;
    uint8_t *file = changed(from, &size);
    char *text = malloc(size + 1);
    CCStatus status = kCCSuccess;
    CCBigNumRef a, b, c;

    MUST(text != NULL);
    memcpy(text, file, size);
    text[size] = '\0';
    a = hex ? CCBigNumFromHexString(&status, text) : CCBigNumFromDecimalString(&status, text);
    if (a != NULL) {
        char *in_hex = CCBigNumToHexString(&status, a);
        char *in_decimal = CCBigNumToDecimalString(&status, a);

        taken++;
        MUST(in_hex != NULL && in_decimal != NULL);
        b = CCBigNumFromHexString(&status, in_hex);
        c = CCBigNumFromDecimalString(&status, in_decimal);
        MUST(b != NULL && c != NULL && CCBigNumCompare(a, b) == 0 && CCBigNumCompare(a, c) == 0);
        CCBigNumFree(a);
        CCBigNumFree(b);
        CCBigNumFree(c);
        free(in_hex);
        free(in_decimal);
    }
    else {
        MUST(status == kCCDecodeError);
    }
    free(text);
    free(file);
}

/* ---- cryptors ------------------------------------------------------------ */

/* A block of exactly this size with bytes in it. */
static uint8_t *block_of(size_t size)
{
    uint8_t *block = malloc(size == 0 ? 1 : size);

    MUST(block != NULL);
    for (size_t i = 0; i < size; i++) {
        block[i] = (uint8_t)draw();
    }
    return block;
}

static void fuzz_cryptor(void)
{
    static const CCMode modes[] = {kCCModeECB, kCCModeCBC,  kCCModeCFB, kCCModeCTR, kCCModeOFB,
                                   kCCModeRC4, kCCModeCFB8, kCCModeXTS, kCCModeGCM, kCCModeCCM};
    static const size_t keys[] = {16, 24, 32, 8, 5, 40, 56, 0};
    static const CCPadding paddings[] = {ccNoPadding, ccPKCS7Padding, ccCBCCTS3};
    const CCMode mode = modes[below(10)];
    const size_t key_size = keys[below(8)];
    uint8_t *key = block_of(key_size), *tweak = block_of(key_size), *iv = block_of(16);
    CCCryptorRef cryptor = NULL;
    /* 4 is no operation, and 2 is none either. */
    const CCCryptorStatus made = CCCryptorCreateWithMode(
        (CCOperation)below(5), mode, below(3) == 0 ? (CCAlgorithm)below(8) : kCCAlgorithmAES,
        paddings[below(3)], draw() % 2 == 0 ? iv : NULL, key, key_size, tweak, key_size, 0, 0,
        &cryptor);

    for (size_t calls = made == kCCSuccess ? 1 + below(8) : 0; calls != 0; calls--) {
        const size_t size = below(3) == 0 ? below(200) : below(6) * 16;
        const size_t room = below(4) == 0 ? below(size + 1) : size + below(33);
        uint8_t *in = block_of(size), *out = block_of(room), *same = block_of(size);
        size_t moved = 0;

        called++;
        switch (below(12)) {
        case 0:
        case 1:
        case 2:
            CCCryptorUpdate(cryptor, in, size, out, room, &moved);
            break;
        case 3:
            CCCryptorFinal(cryptor, out, room, &moved);
            break;
        case 4: {
            /* As much as it asks for has to be enough. */
            const size_t needed = CCCryptorGetOutputLength(cryptor, size, draw() % 2 == 0);
            uint8_t *enough;

            MUST(needed <= size + 48);
            enough = block_of(needed);
            CCCryptorUpdate(cryptor, in, size, enough, needed, &moved);
            free(enough);
            break;
        }
        case 5:
            CCCryptorReset(cryptor, draw() % 2 == 0 ? iv : NULL);
            break;
        case 6:
            CCCryptorAddParameter(cryptor, (CCParameter)below(6), in, size);
            break;
        case 7: {
            uint8_t *tag = block_of(16);

            CCCryptorGetParameter(cryptor, kCCParameterAuthTag, tag, &moved);
            free(tag);
            break;
        }
        case 8:
            CCCryptorEncryptDataBlock(cryptor, draw() % 2 == 0 ? iv : NULL, in, size, same);
            break;
        case 9:
            CCCryptorDecryptDataBlock(cryptor, draw() % 2 == 0 ? iv : NULL, in, size, same);
            break;
        case 10:
            if (mode == kCCModeGCM) {
                CCCryptorGCMSetIV(cryptor, in, size);
                CCCryptorGCMAddAAD(cryptor, in, size);
                CCCryptorGCMEncrypt(cryptor, in, size, same);
                CCCryptorGCMFinalize(cryptor, out, room);
                CCCryptorGCMReset(cryptor);
            }
            break;
        default:
            if (mode != kCCModeXTS && mode != kCCModeGCM && mode != kCCModeCCM) {
                uint8_t held[64];

                CCCryptorGetIV(cryptor, held);
            }
            break;
        }
        free(in);
        free(out);
        free(same);
    }
    CCCryptorRelease(cryptor);
    free(key);
    free(tweak);
    free(iv);
}

int main(int argc, char **argv)
{
    const unsigned long rounds = argc > 1 ? strtoul(argv[1], NULL, 0) : 20000;
    static const size_t curves[] = {192, 224, 256, 384, 521};
    const uint8_t digest[32] = {7};
    struct file rsa_pub = {.size = ROOM}, rsa_priv = {.size = ROOM}, spki;
    struct file ec_pub[5], ec_priv[5], ec_compact[5], ec_sig[5];
    struct file digits = {.size = 90}, hex_digits = {.size = 80};
    CCRSACryptorRef pub, priv;
    CCECCryptorRef ec[5], ec_private;

    state = argc > 2 ? strtoull(argv[2], NULL, 0) : 1;
    MUST(CCRSACryptorGeneratePair(1024, 65537, &pub, &priv) == kCCSuccess);
    MUST(CCRSACryptorExport(pub, rsa_pub.bytes, &rsa_pub.size) == kCCSuccess);
    MUST(CCRSACryptorExport(priv, rsa_priv.bytes, &rsa_priv.size) == kCCSuccess);
    CCRSACryptorRelease(pub);
    CCRSACryptorRelease(priv);
    {
        /* SubjectPublicKeyInfo: SEQUENCE { rsaEncryption, BIT STRING { the key } } */
        static const uint8_t front[] = {0x30, 0x81, 0x00, 0x30, 0x0d, 0x06, 0x09, 0x2a,
                                        0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01,
                                        0x05, 0x00, 0x03, 0x81, 0x00, 0x00};

        memcpy(spki.bytes, front, sizeof(front));
        memcpy(spki.bytes + sizeof(front), rsa_pub.bytes, rsa_pub.size);
        spki.size = sizeof(front) + rsa_pub.size;
        spki.bytes[2] = (uint8_t)(spki.size - 3);
        spki.bytes[20] = (uint8_t)(rsa_pub.size + 1);
        MUST(CCRSACryptorImport(spki.bytes, spki.size, &pub) == kCCSuccess);
        CCRSACryptorRelease(pub);
    }
    for (size_t i = 0; i < 5; i++) {
        ec_pub[i].size = ec_priv[i].size = ec_compact[i].size = ec_sig[i].size = ROOM;
        MUST(CCECCryptorGeneratePair(curves[i], &ec[i], &ec_private) == kCCSuccess);
        MUST(CCECCryptorExportKey(kCCImportKeyBinary, ec_pub[i].bytes, &ec_pub[i].size,
                                  ccECKeyPublic, ec[i]) == kCCSuccess);
        MUST(CCECCryptorExportKey(kCCImportKeyBinary, ec_priv[i].bytes, &ec_priv[i].size,
                                  ccECKeyPrivate, ec_private) == kCCSuccess);
        MUST(CCECCryptorExportKey(kCCImportKeyCompact, ec_compact[i].bytes, &ec_compact[i].size,
                                  ccECKeyPublic, ec[i]) == kCCSuccess);
        MUST(CCECCryptorSignHash(ec_private, digest, 32, ec_sig[i].bytes, &ec_sig[i].size) ==
             kCCSuccess);
        CCECCryptorRelease(ec_private);
    }
    for (size_t i = 0; i < digits.size; i++) {
        digits.bytes[i] = (uint8_t)('0' + below(10));
        hex_digits.bytes[i] = (uint8_t) "0123456789abcdefABCDEF"[below(22)];
    }

    for (now = 0; now < rounds; now++) {
        const size_t i = below(5);

        rsa_file(&rsa_pub);
        rsa_file(&spki);
        rsa_file(&rsa_priv);
        ec_file(&ec_pub[i], kCCImportKeyBinary, ccECKeyPublic);
        ec_file(&ec_priv[i], kCCImportKeyBinary, ccECKeyPrivate);
        ec_file(&ec_compact[i], kCCImportKeyCompact, ccECKeyPublic);
        ec_signature(&ec_sig[i], ec[i], digest);
        number(&digits, false);
        number(&hex_digits, true);
        for (size_t each = 0; each < 20; each++) {
            fuzz_cryptor();
        }
    }
    for (size_t i = 0; i < 5; i++) {
        CCECCryptorRelease(ec[i]);
    }
    printf("fuzz: %lu rounds, %lu of the changed inputs taken, %lu calls on cryptors\n", rounds,
           taken, called);
    return 0;
}
