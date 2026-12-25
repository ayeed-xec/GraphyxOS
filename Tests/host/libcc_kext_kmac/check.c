/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * cSHAKE128/256 and KMAC128/256 (SP 800-185) in Kernel/libcc_kext.
 *
 * The KMAC values are fixed by OpenSSL 3.5's KMAC-128/KMAC-256 through
 * EVP_MAC, with the same key, message, customization string and tag length —
 * long keys, long customization strings and non-default tag lengths included,
 * because those are the cases the bytepad/encode_string encoding can get
 * wrong. The cSHAKE checks are the standard's own section 3.3 rule: an empty N
 * and S is SHAKE, byte for byte.
 */

#include <stdio.h>
#include <string.h>

#include <corecrypto/cccshake.h>
#include <corecrypto/cckmac.h>
#include <corecrypto/ccsha3.h>

#define EXPECTED_CHECKS 8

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
    char text[257];

    hex(got, len, text);
    if (strcmp(text, want) == 0) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s\n    want %s\n    got  %s\n", what, want, text);
        failed++;
    }
}

static void fill(unsigned char *p, size_t n, unsigned mul, unsigned add)
{
    for (size_t i = 0; i < n; i++) {
        p[i] = (unsigned char)(i * mul + add);
    }
}

int main(void)
{
    unsigned char key[200], msg[300], custom[50], out[64];

    fill(key, sizeof(key), 7, 1);
    fill(msg, sizeof(msg), 3, 5);
    for (size_t i = 0; i < sizeof(custom); i++) {
        custom[i] = (unsigned char)('a' + i % 26);
    }

    cckmac128(16, key, 0, msg, 32, out, 0, custom);
    expect("kmac128 k=16 msg=0 tag=32 S=0",
           "5da22bb78f8f60139fd307da1fbd7a767518b8200c00d0141ab9356513ed2e39", out, 32);

    cckmac128(32, key, 64, msg, 32, out, 4, custom);
    expect("kmac128 k=32 msg=64 tag=32 S=4",
           "bd0bed7e6d4391b40c3c734b935b2f70ae5fa27f9edd30b4eebb14f04df604e6", out, 32);

    cckmac256(32, key, 100, msg, 64, out, 10, custom);
    expect("kmac256 k=32 msg=100 tag=64 S=10",
           "dcbe31da4de507d19cf37262f2b07f6aa9136b28021cad17800853c9f85df3e84ab2d8f7fd923ce2"
           "a7bf76121f6678efff74023717c42324ad19459720382114",
           out, 64);

    /* A key longer than the rate block and a message longer than two: the
     * bytepad of a multi-block key is the case a fixed buffer gets wrong. */
    cckmac256(200, key, 300, msg, 32, out, 0, custom);
    expect("kmac256 k=200 msg=300 tag=32 S=0",
           "63bdf665045174c21b60614e191a6a3f005dd31b2bf30d04170d3b7c9ba10849", out, 32);

    cckmac128(45, key, 17, msg, 17, out, 33, custom);
    expect("kmac128 k=45 msg=17 tag=17 S=33", "e660b32f3d9eb4b902100ebae8880b7e53", out, 17);

    /* Section 3.3: empty N and S is SHAKE. */
    {
        unsigned char a[40], b[40];

        cccshake128(40, a, 50, custom, 0, NULL, 0, NULL);
        ccshake128(40, b, 50, custom);
        if (memcmp(a, b, sizeof(a)) == 0) {
            passed++;
        }
        else {
            fprintf(stderr, "  cshake128 with empty N,S differs from shake128\n");
            failed++;
        }
        cccshake256(40, a, 50, custom, 0, NULL, 0, NULL);
        ccshake256(40, b, 50, custom);
        if (memcmp(a, b, sizeof(a)) == 0) {
            passed++;
        }
        else {
            fprintf(stderr, "  cshake256 with empty N,S differs from shake256\n");
            failed++;
        }
    }

    /* A non-empty N is not the same as none: the domain byte and the prefix
     * both change. */
    {
        unsigned char a[32], b[32];

        cccshake128(32, a, 16, msg, 4, "Test", 0, NULL);
        ccshake128(32, b, 16, msg);
        if (memcmp(a, b, sizeof(a)) != 0) {
            passed++;
        }
        else {
            fprintf(stderr, "  cshake with a function name matched plain shake\n");
            failed++;
        }
    }

    if (passed + failed != EXPECTED_CHECKS) {
        fprintf(stderr, "  expected %d checks, ran %d\n", EXPECTED_CHECKS, passed + failed);
        failed++;
    }
    printf("libcc_kext_kmac: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
