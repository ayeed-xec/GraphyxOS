/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The two digest-built KDFs against values computed from the standards
 * independently of this implementation (Python's hmac/hashlib): SP 800-108
 * counter mode with HMAC-SHA256, and ANSI X9.63 with SHA-256 over two output
 * blocks, so the counter chaining is exercised rather than luck.
 */

#include <stdio.h>
#include <string.h>

#include <corecrypto/ccansikdf.h>
#include <corecrypto/ccnistkdf.h>
#include <corecrypto/ccsha2.h>

#define EXPECTED_CHECKS 5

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
    char text[256];

    hex(got, len, text);
    if (strcmp(text, want) == 0) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s\n    want %s\n    got  %s\n", what, want, text);
        failed++;
    }
}

int main(void)
{
    unsigned char out[64];

    /* SP 800-108 counter mode, HMAC-SHA256, key "key", label "label",
     * context "context", L = 256 bits. */
    if (ccnistkdf_ctr_hmac(ccsha256_di(), 3, "key", 5, "label", 7, "context", 32, out) == 0) {
        expect("sp800-108 ctr/hmac-sha256",
               "b954e31d2d6749830dd1d2a6a95371ea32c434b0e16b037e7f313d2efe64984b", out, 32);
    }
    else {
        fprintf(stderr, "  sp800-108 refused a valid call\n");
        failed++;
    }

    /* X9.63, SHA-256, Z = 32 bytes of 0x9a, SharedInfo "shared-info", 40 bytes
     * of output: one full block and eight bytes of the next. */
    {
        unsigned char z[32];

        memset(z, 0x9a, sizeof(z));
        ccansikdf_x963(ccsha256_di(), sizeof(z), z, 11, "shared-info", 40, out);
        expect("x9.63 sha256",
               "4d673fb393e00b6e9375712e658b4c1c3650e5478f046fd7109410300d7758b8"
               "4af2ca12eec80145",
               out, 40);
    }

    /* A zero-length request writes nothing and succeeds. */
    if (ccnistkdf_ctr_hmac(ccsha256_di(), 3, "key", 0, NULL, 0, NULL, 0, out) == 0) {
        passed++;
    }
    else {
        fprintf(stderr, "  zero-length SP 800-108 failed\n");
        failed++;
    }

    /* The two functions do not collide on the same inputs' shape. */
    {
        unsigned char a[32], b[32];

        ccnistkdf_ctr_hmac(ccsha256_di(), 3, "key", 0, NULL, 0, NULL, 32, a);
        ccansikdf_x963(ccsha256_di(), 3, "key", 0, NULL, 32, b);
        if (memcmp(a, b, 32) != 0) {
            passed++;
        }
        else {
            fprintf(stderr, "  the two KDFs gave the same output\n");
            failed++;
        }
    }

    /* Output longer than one block chains the counter: the first 32 bytes must
     * equal the single-block output. */
    {
        unsigned char one[32], two[64];

        ccansikdf_x963(ccsha256_di(), 3, "key", 0, NULL, 32, one);
        ccansikdf_x963(ccsha256_di(), 3, "key", 0, NULL, 64, two);
        if (memcmp(one, two, 32) == 0) {
            passed++;
        }
        else {
            fprintf(stderr, "  x9.63 is not a prefix-extendable stream\n");
            failed++;
        }
    }

    if (passed + failed != EXPECTED_CHECKS) {
        fprintf(stderr, "  expected %d checks, ran %d\n", EXPECTED_CHECKS, passed + failed);
        failed++;
    }
    printf("libcc_kext_kdf: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
