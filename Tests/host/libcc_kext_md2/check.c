/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * MD2 against RFC 1319 Appendix A.5. Every published vector is hashed
 * one-shot, and the 80-digit message is hashed again in uneven pieces to check
 * that update buffers across block boundaries.
 */

#include <corecrypto/ccmd2.h>

#include <stdio.h>
#include <string.h>

static int failed;
static int passed;

static void text_hex(const unsigned char *in, size_t len, char *out)
{
    static const char digits[] = "0123456789abcdef";

    for (size_t i = 0; i < len; i++) {
        out[2 * i] = digits[in[i] >> 4];
        out[2 * i + 1] = digits[in[i] & 0xf];
    }
    out[2 * len] = 0;
}

static void vector(const char *name, const char *msg, const char *want)
{
    const struct ccdigest_info *di = ccmd2_di();
    unsigned char digest[16];
    char text[33];

    ccdigest(di, strlen(msg), msg, digest);
    text_hex(digest, sizeof(digest), text);
    if (strcmp(text, want) == 0) {
        passed++;
        printf("ok   md2 %s\n", name);
    }
    else {
        failed++;
        printf("FAIL md2 %s\n  want %s\n  got  %s\n", name, want, text);
    }
}

static void split(const char *name, const char *msg, const char *want)
{
    const struct ccdigest_info *di = ccmd2_di();
    ccdigest_di_decl(di, ctx);
    unsigned char digest[16];
    char text[33];
    size_t len = strlen(msg);
    size_t off = 0;
    static const size_t pieces[] = {1, 2, 5, 7, 3, 11, 13, 19, 4};

    ccdigest_init(di, ctx);
    for (size_t i = 0; off < len; i++) {
        size_t take = pieces[i % (sizeof(pieces) / sizeof(pieces[0]))];

        if (take > len - off) {
            take = len - off;
        }
        ccdigest_update(di, ctx, take, msg + off);
        off += take;
    }
    ccdigest_final(di, ctx, digest);
    ccdigest_di_clear(di, ctx);

    text_hex(digest, sizeof(digest), text);
    if (strcmp(text, want) == 0) {
        passed++;
        printf("ok   md2 %s (split)\n", name);
    }
    else {
        failed++;
        printf("FAIL md2 %s (split)\n  want %s\n  got  %s\n", name, want, text);
    }
}

int main(void)
{
    static const char digits80[] =
        "12345678901234567890123456789012345678901234567890123456789012345678901234567890";

    vector("empty", "", "8350e5a3e24c153df2275c9f80692773");
    vector("a", "a", "32ec01ec4a6dac72c0ab96fb34c0b5d1");
    vector("abc", "abc", "da853b0d3f88d99b30283a69e6ded6bb");
    vector("message digest", "message digest", "ab4f496bfb2a530b219ff33031fe06b0");
    vector("alphabet", "abcdefghijklmnopqrstuvwxyz", "4e8ddff3650292ab5a4108c3aa47940b");
    vector("alphanumeric", "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789",
           "da33def2a42df13975352846c30338cd");
    vector("digits80", digits80, "d5976f79d83d3a0dc9806c3c66f3efd8");
    split("digits80", digits80, "d5976f79d83d3a0dc9806c3c66f3efd8");

    printf("libcc_kext_md2: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
