/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CAST-128 (RFC 2144) against the three test vectors in Appendix B.1, in both
 * directions. The 40- and 80-bit keys exercise the 12-round schedule and the
 * zero padding to 128 bits; the 128-bit key exercises all 16 rounds.
 */

#include <corecrypto/cc.h>
#include <corecrypto/cccast.h>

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

static void vector(const char *what, const uint8_t *key, size_t key_len, const uint8_t *plain,
                   const uint8_t *want)
{
    struct cccast_key sched;
    uint8_t got[CCCA_BLOCK_SIZE];
    uint8_t back[CCCA_BLOCK_SIZE];

    cccast_init(&sched, key_len, key);
    cccast_encrypt_block(&sched, plain, got);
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

    cccast_decrypt_block(&sched, want, back);
    ok(memcmp(back, plain, sizeof(back)) == 0, what);
}

int main(void)
{
    static const uint8_t key128[16] = {0x01, 0x23, 0x45, 0x67, 0x12, 0x34, 0x56, 0x78,
                                       0x23, 0x45, 0x67, 0x89, 0x34, 0x56, 0x78, 0x9a};
    static const uint8_t key80[10] = {0x01, 0x23, 0x45, 0x67, 0x12, 0x34, 0x56, 0x78, 0x23, 0x45};
    static const uint8_t key40[5] = {0x01, 0x23, 0x45, 0x67, 0x12};
    static const uint8_t plain[8] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
    static const uint8_t want128[8] = {0x23, 0x8b, 0x4f, 0xe5, 0x84, 0x7e, 0x44, 0xb2};
    static const uint8_t want80[8] = {0xeb, 0x6a, 0x71, 0x1a, 0x2c, 0x02, 0x27, 0x1b};
    static const uint8_t want40[8] = {0x7a, 0xc8, 0x16, 0xd1, 0x6e, 0x9b, 0x30, 0x2e};

    vector("rfc2144 128-bit key", key128, sizeof(key128), plain, want128);
    vector("rfc2144 80-bit key", key80, sizeof(key80), plain, want80);
    vector("rfc2144 40-bit key", key40, sizeof(key40), plain, want40);

    printf("libcc_kext_cast: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
