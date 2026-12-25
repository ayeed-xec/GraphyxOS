/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RC2 (RFC 2268) against every test vector in section 5 of the RFC, in both
 * directions. Each vector fixes the key length and the effective key length,
 * so a key-expansion or mask error cannot pass by luck.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccrc2.h>

#include <stdio.h>
#include <string.h>

static int passed;
static int failed;

static void ok(int cond, const char *what)
{
    if (cond) {
        passed++;
    }
    else {
        printf("FAIL %s\n", what);
        failed++;
    }
}

static void vector(const char *what, const uint8_t *key, size_t key_len, size_t effective_bits,
                   const uint8_t *plain, const uint8_t *want)
{
    struct ccrc2_key sched;
    uint8_t got[CCR2_BLOCK_SIZE];
    uint8_t back[CCR2_BLOCK_SIZE];

    ccrc2_init(&sched, key_len, key, effective_bits);
    ccrc2_encrypt_block(&sched, plain, got);
    if (memcmp(got, want, sizeof(got)) != 0) {
        printf("FAIL %s encrypt\n", what);
        printf("  want ");
        for (size_t i = 0; i < sizeof(got); i++) {
            printf("%02x", want[i]);
        }
        printf("\n  got  ");
        for (size_t i = 0; i < sizeof(got); i++) {
            printf("%02x", got[i]);
        }
        printf("\n");
        failed++;
        return;
    }
    passed++;

    ccrc2_decrypt_block(&sched, want, back);
    ok(memcmp(back, plain, sizeof(back)) == 0, what);
}

int main(void)
{
    static const uint8_t zero[8] = {0};
    static const uint8_t ff[8] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    static const uint8_t key3[8] = {0x30, 0, 0, 0, 0, 0, 0, 0};
    static const uint8_t plain3[8] = {0x10, 0, 0, 0, 0, 0, 0, 0x01};
    static const uint8_t key4[1] = {0x88};
    static const uint8_t key5[7] = {0x88, 0xbc, 0xa9, 0x0e, 0x90, 0x87, 0x5a};
    static const uint8_t key6[16] = {0x88, 0xbc, 0xa9, 0x0e, 0x90, 0x87, 0x5a, 0x7f,
                                     0x0f, 0x79, 0xc3, 0x84, 0x62, 0x7b, 0xaf, 0xb2};
    static const uint8_t key8[33] = {
        0x88, 0xbc, 0xa9, 0x0e, 0x90, 0x87, 0x5a, 0x7f, 0x0f, 0x79, 0xc3,
        0x84, 0x62, 0x7b, 0xaf, 0xb2, 0x16, 0xf8, 0x0a, 0x6f, 0x85, 0x92,
        0x05, 0x84, 0xc4, 0x2f, 0xce, 0xb0, 0xbe, 0x25, 0x5d, 0xaf, 0x1e,
    };
    static const uint8_t want1[8] = {0xeb, 0xb7, 0x73, 0xf9, 0x93, 0x27, 0x8e, 0xff};
    static const uint8_t want2[8] = {0x27, 0x8b, 0x27, 0xe4, 0x2e, 0x2f, 0x0d, 0x49};
    static const uint8_t want3[8] = {0x30, 0x64, 0x9e, 0xdf, 0x9b, 0xe7, 0xd2, 0xc2};
    static const uint8_t want4[8] = {0x61, 0xa8, 0xa2, 0x44, 0xad, 0xac, 0xcc, 0xf0};
    static const uint8_t want5[8] = {0x6c, 0xcf, 0x43, 0x08, 0x97, 0x4c, 0x26, 0x7f};
    static const uint8_t want6[8] = {0x1a, 0x80, 0x7d, 0x27, 0x2b, 0xbe, 0x5d, 0xb1};
    static const uint8_t want7[8] = {0x22, 0x69, 0x55, 0x2a, 0xb0, 0xf8, 0x5c, 0xa6};
    static const uint8_t want8[8] = {0x5b, 0x78, 0xd3, 0xa4, 0x3d, 0xff, 0xf1, 0xf1};

    vector("rfc2268 63-bit key", zero, 8, 63, zero, want1);
    vector("rfc2268 64-bit key", ff, 8, 64, ff, want2);
    vector("rfc2268 8-byte key", key3, 8, 64, plain3, want3);
    vector("rfc2268 1-byte key", key4, 1, 64, zero, want4);
    vector("rfc2268 7-byte key", key5, 7, 64, zero, want5);
    vector("rfc2268 16-byte key, 64 bits", key6, 16, 64, zero, want6);
    vector("rfc2268 16-byte key, 128 bits", key6, 16, 128, zero, want7);
    vector("rfc2268 33-byte key, 129 bits", key8, 33, 129, zero, want8);

    printf("libcc_kext_rc2: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
