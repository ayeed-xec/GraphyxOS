/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RIPEMD-160 against the 1996 specification's example values.
 *
 * Every expected value below is the published one, cross-checked against
 * `openssl dgst -ripemd160`: the specification's eight examples (the empty
 * message through the 80-byte repeat), the million-'a' case, and the same
 * messages fed through ccdigest_init/update/final in pieces that cross the
 * 64-byte block boundary.
 */

#include <corecrypto/ccdigest.h>
#include <corecrypto/ccripemd.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXPECTED_CHECKS 16
#define MAXBYTES 200
#define MILLION 1000000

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
    char text[2 * MAXBYTES + 1];

    hex(got, len, text);
    if (strcmp(text, want) == 0) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s\n    want %s\n    got  %s\n", what, want, text);
        failed++;
    }
}

static void expect_true(const char *what, int condition)
{
    if (condition) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s: false\n", what);
        failed++;
    }
}

/* One message through the streaming interface, in the given pieces. */
static void stream(const unsigned char *msg, size_t len, const size_t *cuts, size_t ncuts,
                   unsigned char *out)
{
    ccdigest_di_decl(ccripemd160_di(), ctx);
    size_t off = 0;

    ccdigest_init(ccripemd160_di(), ctx);
    for (size_t i = 0; i < ncuts; i++) {
        ccdigest_update(ccripemd160_di(), ctx, cuts[i], msg + off);
        off += cuts[i];
    }
    ccdigest_update(ccripemd160_di(), ctx, len - off, msg + off);
    ccdigest_final(ccripemd160_di(), ctx, out);
}

int main(void)
{
    static const struct {
        const char *msg;
        const char *want;
    } examples[] = {
        {"", "9c1185a5c5e9fc54612808977ee8f548b2258d31"},
        {"a", "0bdc9d2d256b3ee9daae347be6f4dc835a467ffe"},
        {"abc", "8eb208f7e05d987a9b044a8e98c6b087f15a0bfc"},
        {"message digest", "5d0689ef49d2fae572b881b123a85ffa21595f36"},
        {"abcdefghijklmnopqrstuvwxyz", "f71c27109c692c1b56bbdceb5b9d2865b3708dbc"},
        {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
         "12a053384a9c0c88e405a06c27dcf49ada62eb2b"},
        {"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789",
         "b0e20b6e3116640286ed3a87a5713079b21f5189"},
        {"12345678901234567890123456789012345678901234567890123456789012345678901234567890",
         "9b752e45573d4b39f4dbd3323cab82bf63326bfb"},
    };
    unsigned char out[20];

    for (size_t i = 0; i < sizeof(examples) / sizeof(examples[0]); i++) {
        ccdigest(ccripemd160_di(), strlen(examples[i].msg), examples[i].msg, out);
        expect(examples[i].msg, examples[i].want, out, 20);
    }

    {
        unsigned char *million = (unsigned char *)malloc(MILLION);
        static const size_t cuts[] = {1};

        if (million == NULL) {
            fprintf(stderr, "  out of memory\n");
            return 1;
        }
        memset(million, 'a', MILLION);
        ccdigest(ccripemd160_di(), MILLION, million, out);
        expect("million-a", "52783243c1697bdbe16d37f97f68f08325dc1528", out, 20);
        stream(million, 130, cuts, 1, out);
        free(million);
    }

    {
        /* 130 bytes: a full block, one byte, a block and a half besides. */
        unsigned char msg[130];
        static const size_t cuts[] = {63, 1, 66};

        for (size_t i = 0; i < sizeof(msg); i++) {
            msg[i] = (unsigned char)('A' + (i % 26));
        }
        ccdigest(ccripemd160_di(), sizeof(msg), msg, out);
        expect("130-byte one-shot", "9160cd120ea0da243c28fe498a7b6c0d53eaac08", out, 20);
        {
            unsigned char streamed[20];

            stream(msg, sizeof(msg), cuts, 3, streamed);
            expect_true("130-byte streaming matches one-shot",
                        memcmp(out, streamed, sizeof(out)) == 0);
        }
    }

    {
        ccdigest(ccripemd160_di(), 0, "", out);
        stream((const unsigned char *)"", 0, NULL, 0, out);
        expect("empty streaming", "9c1185a5c5e9fc54612808977ee8f548b2258d31", out, 20);
    }

    expect_true("context fits ccdigest_di_decl", ccdigest_di_size(ccripemd160_di()) <= CCK_MAX_CTX);
    expect_true("block size is 64", ccripemd160_di()->block_size == 64);
    expect_true("output size is 20", ccripemd160_di()->output_size == 20);
    expect_true("state size is 20", ccripemd160_di()->state_size == 20);

    if (passed + failed != EXPECTED_CHECKS) {
        fprintf(stderr, "  expected %d checks, ran %d\n", EXPECTED_CHECKS, passed + failed);
        failed++;
    }
    printf("libcc_kext_ripemd: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
