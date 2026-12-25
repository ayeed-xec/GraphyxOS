/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RC4 against RFC 6229's keystream blocks. The first 16 bytes of each key's
 * stream are the published ones, and the last case checks that the cipher is
 * its own inverse.
 */

#include <corecrypto/ccrc4.h>

#include <stdio.h>
#include <string.h>

static int failed;
static int passed;

static void stream(const char *name, const void *key, size_t key_len, const char *want)
{
    const struct ccrc4_info *info = ccrc4();
    struct ccrc4_ctx ctx;
    unsigned char out[16];
    char text[33];
    static const char digits[] = "0123456789abcdef";

    if (info->init(info, &ctx, key_len, key) != 0) {
        failed++;
        printf("FAIL rc4 %s: init refused\n", name);
        return;
    }
    memset(out, 0, sizeof(out));
    info->crypt(info, &ctx, sizeof(out), out, out);
    for (size_t i = 0; i < sizeof(out); i++) {
        text[2 * i] = digits[out[i] >> 4];
        text[2 * i + 1] = digits[out[i] & 0xf];
    }
    text[32] = 0;
    if (strcmp(text, want) == 0) {
        passed++;
        printf("ok   rc4 %s\n", name);
    }
    else {
        failed++;
        printf("FAIL rc4 %s\n  want %s\n  got  %s\n", name, want, text);
    }
}

int main(void)
{
    stream("key=0x0102030405", "\x01\x02\x03\x04\x05", 5, "b2396305f03dc027ccc3524a0a1118a8");
    stream("key=0102030405060708", "\x01\x02\x03\x04\x05\x06\x07\x08", 8,
           "97ab8a1bf0afb96132f2f67258da15a8");
    stream("key=all zero", "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00", 16,
           "de188941a3375d3a8a061e67576e926d");

    {
        const struct ccrc4_info *info = ccrc4();
        struct ccrc4_ctx ctx;
        unsigned char cipher[9];

        info->init(info, &ctx, 3, "Key");
        info->crypt(info, &ctx, sizeof(cipher), "Plaintext", cipher);
        if (memcmp(cipher, "\xbb\xf3\x16\xe8\xd9\x40\xaf\x0a\xd3", sizeof(cipher)) == 0) {
            passed++;
            printf("ok   rc4 Key/Plaintext\n");
        }
        else {
            failed++;
            printf("FAIL rc4 Key/Plaintext\n");
        }
    }

    {
        const struct ccrc4_info *info = ccrc4();
        struct ccrc4_ctx a;
        struct ccrc4_ctx b;
        unsigned char plain[32];
        unsigned char cipher[32];
        unsigned char back[32];

        for (size_t i = 0; i < sizeof(plain); i++) {
            plain[i] = (unsigned char)(i * 7 + 1);
        }
        info->init(info, &a, 16, "0123456789abcdef");
        info->crypt(info, &a, sizeof(cipher), plain, cipher);
        info->init(info, &b, 16, "0123456789abcdef");
        info->crypt(info, &b, sizeof(back), cipher, back);
        if (memcmp(plain, back, sizeof(plain)) == 0) {
            passed++;
            printf("ok   rc4 round trip\n");
        }
        else {
            failed++;
            printf("FAIL rc4 round trip\n");
        }
    }

    printf("libcc_kext_rc4: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
