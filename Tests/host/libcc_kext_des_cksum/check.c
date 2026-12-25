/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * FIPS 113 (X9.9) CBC-MAC from Kernel/libcc_kext. The vectors are what
 * OpenSSL 3.5.5 produces for `enc -des-cbc` / `-des-ede3-cbc` with the IV set
 * to zero over the same bytes (single DES through -provider legacy); the rest
 * pin the refusals and the degenerate EDE schedule an 8-byte key fills.
 */

#include <corecrypto/ccdes.h>
#include <stdio.h>
#include <string.h>

static int failed;

static void check(int ok, const char *what)
{
    if (!ok) {
        printf("FAIL: %s\n", what);
        failed++;
    }
}

static void check_bytes(const void *got, const void *want, size_t n, const char *what)
{
    check(memcmp(got, want, n) == 0, what);
}

int main(void)
{
    static const unsigned char key[8] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
    static const unsigned char key3[24] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
                                           0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10,
                                           0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
    static const char plain_str[] = "0123456789abcdef";
    static const unsigned char want1[8] = {0x3f, 0x37, 0xf3, 0x7e, 0xb2, 0x4e, 0x6d, 0x98};
    static const unsigned char want1_chain[16] = {0xfe, 0xce, 0x28, 0xf5, 0x86, 0x18, 0xb1, 0x0a,
                                                  0x3f, 0x37, 0xf3, 0x7e, 0xb2, 0x4e, 0x6d, 0x98};
    static const char msg_str[] = "0123456789abcdef0123456789abcdef01234567";
    static const unsigned char want3[8] = {0x18, 0x56, 0x63, 0x61, 0x73, 0xcc, 0x0d, 0x2a};
    struct ccdes_key k;
    struct ccdes_key k3;
    unsigned char out[16];
    unsigned char chain[16];
    unsigned char iv[8] = {0};

    ccdes_init(&k, sizeof(key), key);
    ccdes_init(&k3, sizeof(key3), key3);

    memset(out, 0xff, sizeof(out));
    check(ccdes_cbc_cksum(&k, (const unsigned char *)plain_str, 16, out) == 0,
          "des cksum returns 0");
    check_bytes(out, want1, sizeof(want1), "des cksum vector");

    /* The checksum is the last block of the same CBC encryption under a zero IV. */
    memset(iv, 0, sizeof(iv));
    ccdes_cbc_encrypt(&k, iv, 16 / 8, (const unsigned char *)plain_str, chain);
    check_bytes(chain, want1_chain, sizeof(chain), "des cbc chain");
    check_bytes(chain + 8, out, sizeof(want1), "cksum is the final cbc block");

    memset(out, 0xff, sizeof(out));
    check(ccdes3_cbc_cksum(&k3, (const unsigned char *)msg_str, 40, out) == 0,
          "3des cksum returns 0");
    check_bytes(out, want3, sizeof(want3), "3des cksum vector");

    /* An 8-byte key fills all three EDE schedules, so EDE degenerates to DES. */
    memset(out, 0xff, sizeof(out));
    check(ccdes3_cbc_cksum(&k, (const unsigned char *)plain_str, 16, out) == 0,
          "degenerate 3des returns 0");
    check_bytes(out, want1, sizeof(want1), "degenerate 3des equals des");

    /* Refusals: zero length and a partial block, with the output cleared. */
    memset(out, 0xff, sizeof(out));
    check(ccdes_cbc_cksum(&k, (const unsigned char *)plain_str, 0, out) == -1,
          "zero length refused");
    check_bytes(out, (const unsigned char[8]){0}, 8, "zero length clears output");
    memset(out, 0xff, sizeof(out));
    check(ccdes_cbc_cksum(&k, (const unsigned char *)plain_str, 5, out) == -1,
          "partial block refused");
    check_bytes(out, (const unsigned char[8]){0}, 8, "partial block clears output");
    check(ccdes3_cbc_cksum(&k3, (const unsigned char *)msg_str, 39, out) == -1,
          "3des partial block refused");

    /* In-place is allowed: the checksum does not read past what it writes. */
    memcpy(chain, plain_str, 16);
    check(ccdes_cbc_cksum(&k, chain, 16, chain) == 0, "in-place returns 0");
    check_bytes(chain, want1, sizeof(want1), "in-place checksum");

    if (failed != 0) {
        printf("libcc_kext_des_cksum: %d failed\n", failed);
        return 1;
    }
    printf("libcc_kext_des_cksum: %d passed, 0 failed\n", 14);
    return 0;
}
