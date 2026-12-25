/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * MD4 (RFC 1320) against the worked examples of RFC 1320 Appendix A.5. The
 * empty and the 80-byte inputs also cover the two padding paths.
 */

#include <corecrypto/ccdigest.h>
#include <corecrypto/ccmd4.h>

#include <stdio.h>
#include <string.h>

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

static void digest(const char *msg, const char *want)
{
    unsigned char out[16];
    char text[33];
    const struct ccdigest_info *di = ccmd4_di();

    ccdigest(di, strlen(msg), msg, out);
    hex(out, sizeof(out), text);
    if (strcmp(text, want) == 0) {
        passed++;
        printf("ok   md4(%s)\n", msg);
    }
    else {
        failed++;
        printf("FAIL md4(%s)\n  want %s\n  got  %s\n", msg, want, text);
    }
}

int main(void)
{
    digest("", "31d6cfe0d16ae931b73c59d7e0c089c0");
    digest("abc", "a448017aaf21d8525fc10ae87aa6729d");
    digest("message digest", "d9130a8164549fe818874806e1c7014b");
    digest("abcdefghijklmnopqrstuvwxyz", "d79e1c308aa5bbcdeea8ed63df412da9");
    digest("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789",
           "043f8582f241db351ce627e153e7f0e4");
    digest("1234567890123456789012345678901234567890123456789012345678901234567890123456"
           "7890",
           "e33b4ddc9c38f2199c3e7b164fcc0536");

    printf("libcc_kext_md4: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
