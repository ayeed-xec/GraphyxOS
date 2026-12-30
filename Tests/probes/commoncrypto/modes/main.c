// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What CommonCrypto does where neither a standard nor one of its published tests
// says: counters of ciphers with 8-byte blocks, keys the standards call bad, and
// messages that end inside a block. Public API only.
// Spec: Docs/spec/commoncrypto.md, "Answers only a Mac has".

#include <CommonCrypto/CommonCryptor.h>

#include "../../probe.h"

static const struct {
    const char *name;
    CCAlgorithm algorithm;
    size_t key;
    size_t block;
} ciphers[] = {
    {"aes", kCCAlgorithmAES, 16, 16},  {"des", kCCAlgorithmDES, 8, 8},
    {"3des", kCCAlgorithm3DES, 24, 8}, {"cast", kCCAlgorithmCAST, 16, 8},
    {"rc2", kCCAlgorithmRC2, 16, 8},   {"blowfish", kCCAlgorithmBlowfish, 16, 8},
};

static void hex(const unsigned char *bytes, size_t len)
{
    for (size_t i = 0; i < len; i++)
        printf("%02x", bytes[i]);
}

// One message through CCCryptorCreateWithMode, in pieces of `piece` bytes.
static void message(const char *check, const char *name, CCMode mode, CCAlgorithm algorithm,
                    CCModeOptions options, const void *iv, const void *key, size_t key_len,
                    size_t len, size_t piece)
{
    unsigned char in[64], out[128] = {0};
    size_t total = 0, moved = 0;
    CCCryptorRef cryptor = NULL;
    CCCryptorStatus status = CCCryptorCreateWithMode(kCCEncrypt, mode, algorithm, ccNoPadding, iv,
                                                     key, key_len, NULL, 0, 0, options, &cryptor);

    for (size_t i = 0; i < sizeof(in); i++)
        in[i] = (unsigned char)i;
    printf("%s-%s create=%d", check, name, status);
    if (status == kCCSuccess) {
        for (size_t at = 0; at < len && status == kCCSuccess; at += piece) {
            size_t take = piece < len - at ? piece : len - at;
            status =
                CCCryptorUpdate(cryptor, in + at, take, out + total, sizeof(out) - total, &moved);
            total += status == kCCSuccess ? moved : 0;
        }
        printf(" update=%d", status);
        moved = 0;
        status = CCCryptorFinal(cryptor, out + total, sizeof(out) - total, &moved);
        printf(" final=%d moved=%zu out=", status, total);
        hex(out, total);
        CCCryptorRelease(cryptor);
    }
    printf("\n");
}

int main(void)
{
    static unsigned char key[512], ones[16];

    for (size_t i = 0; i < sizeof(key); i++)
        key[i] = (unsigned char)(i * 7 + 1);
    memset(ones, 0xff, sizeof(ones));

    for (size_t i = 0; i < sizeof(ciphers) / sizeof(ciphers[0]); i++) {
        const size_t block = ciphers[i].block;

        // How wide the counter is: the text (00 01 02 ..) xor E(ff..ff), and then
        // xor E of whatever follows it.
        message("ctr-wrap", ciphers[i].name, kCCModeCTR, ciphers[i].algorithm, kCCModeOptionCTR_BE,
                ones, key, ciphers[i].key, 3 * block, 3 * block);
        // The option the header calls "no longer needed": is anything different?
        message("ctr-no-option", ciphers[i].name, kCCModeCTR, ciphers[i].algorithm, 0, ones, key,
                ciphers[i].key, 3 * block, 3 * block);
        // Streams cut inside a block, and a short last block.
        message("cfb-pieces", ciphers[i].name, kCCModeCFB, ciphers[i].algorithm, 0, ones, key,
                ciphers[i].key, 2 * block + 3, 5);
        message("cfb8-pieces", ciphers[i].name, kCCModeCFB8, ciphers[i].algorithm, 0, ones, key,
                ciphers[i].key, 2 * block + 3, 5);
        message("ofb-pieces", ciphers[i].name, kCCModeOFB, ciphers[i].algorithm, 0, ones, key,
                ciphers[i].key, 2 * block + 3, 5);
        message("cbc-partial", ciphers[i].name, kCCModeCBC, ciphers[i].algorithm, 0, ones, key,
                ciphers[i].key, block + 3, block + 3);
    }

    // Keys: equal halves, longer than the schedule reads, and odd lengths.
    {
        unsigned char same[24];

        for (size_t i = 0; i < sizeof(same); i++)
            same[i] = key[i % 8];
        message("equal-keys", "3des", kCCModeECB, kCCAlgorithm3DES, 0, NULL, same, 24, 8, 8);
        message("weak-key", "des", kCCModeECB, kCCAlgorithmDES, 0, NULL,
                "\x01\x01\x01\x01\x01\x01\x01\x01", 8, 8, 8);
        message("key-256", "rc4", kCCModeRC4, kCCAlgorithmRC4, 0, NULL, key, 256, 16, 16);
        message("key-512", "rc4", kCCModeRC4, kCCAlgorithmRC4, 0, NULL, key, 512, 16, 16);
        message("key-5", "rc2", kCCModeECB, kCCAlgorithmRC2, 0, NULL, key, 5, 8, 8);
        message("key-128", "rc2", kCCModeECB, kCCAlgorithmRC2, 0, NULL, key, 128, 8, 8);
        message("key-17", "aes", kCCModeECB, kCCAlgorithmAES, 0, NULL, key, 17, 16, 16);
    }
    return 0;
}
