/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * PBKDF2 against the published vectors: RFC 6070 (HMAC-SHA1) cases 1-5 and
 * RFC 7914 §11 (HMAC-SHA256) cases 1 and 2. Case 5 of RFC 6070 derives 25
 * bytes from a 20-byte PRF output, so it also pins the partial last block.
 * The rest pins the rejections (`iterations == 0`, `dk_len == 0`, a null
 * output) and a canary that nothing is written past `dk_len`.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccpbkdf2.h>
#include <corecrypto/ccsha.h>

#include <stdio.h>
#include <string.h>

#define MAXBYTES 128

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
        fprintf(stderr, "  %s: did not hold\n", what);
        failed++;
    }
}

static size_t unhex(const char *s, unsigned char *out)
{
    size_t n = 0;

    while (s[0] != 0 && s[1] != 0) {
        unsigned hi = (s[0] <= '9') ? (unsigned)(s[0] - '0') : (unsigned)(s[0] - 'a' + 10);
        unsigned lo = (s[1] <= '9') ? (unsigned)(s[1] - '0') : (unsigned)(s[1] - 'a' + 10);

        out[n++] = (unsigned char)((hi << 4) | lo);
        s += 2;
    }
    return n;
}

static void case_hex(const char *name, const struct ccdigest_info *di, const char *password,
                     size_t password_len, const char *salt, size_t salt_len, unsigned iterations,
                     size_t dk_len, const char *want_hex)
{
    unsigned char want[MAXBYTES];
    unsigned char got[MAXBYTES + 8];
    size_t want_len = unhex(want_hex, want);

    memset(got, 0xa5, sizeof(got));
    if (ccpbkdf2(di, password_len, password, salt_len, salt, iterations, dk_len, got) != 0) {
        fprintf(stderr, "  %s: ccpbkdf2 failed\n", name);
        failed++;
        return;
    }
    expect(name, want_hex, got, want_len);
    expect_true("canary past dk_len", got[dk_len] == 0xa5);
    expect_true("canary at dk_len + 7", got[dk_len + 7] == 0xa5);
}

int main(void)
{
    const struct ccdigest_info *sha1 = ccsha1_di();
    const struct ccdigest_info *sha256 = ccsha256_di();
    unsigned char guard[32];
    char what[96];

    if (sha1 == NULL || sha256 == NULL) {
        fprintf(stderr, "  no digest\n");
        return 1;
    }

    /* RFC 6070 §2: P = "password", S = "salt". */
    case_hex("RFC 6070 c=1", sha1, "password", 8, "salt", 4, 1, 20,
             "0c60c80f961f0e71f3a9b524af6012062fe037a6");
    case_hex("RFC 6070 c=2", sha1, "password", 8, "salt", 4, 2, 20,
             "ea6c014dc72d6f8ccd1ed92ace1d41f0d8de8957");
    case_hex("RFC 6070 c=4096", sha1, "password", 8, "salt", 4, 4096, 20,
             "4b007901b765489abead49d926f721d065a429c1");
    case_hex("RFC 6070 long P and S", sha1, "passwordPASSWORDpassword", 24,
             "saltSALTsaltSALTsaltSALTsaltSALTsalt", 36, 4096, 25,
             "3d2eec4fe41c849b80c8d83662c0e44a8b291a964cf2f07038");
    case_hex("RFC 6070 embedded NUL", sha1, "pass\0word", 9, "sa\0lt", 5, 4096, 16,
             "56fa6aa75548099dcc37d7f03425e0c3");

    /* RFC 7914 §11: PBKDF2-HMAC-SHA256. */
    case_hex("RFC 7914 1", sha256, "passwd", 6, "salt", 4, 1, 64,
             "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"
             "49ca9cccf179b645991664b39d77ef317c71b845b1e30bd509112041d3a19783");
    case_hex("RFC 7914 2", sha256, "Password", 8, "NaCl", 4, 80000, 64,
             "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56"
             "a1d425a1225833549adb841b51c9b3176a272bdebba1d078478f62b397f33c8d");

    /* Empty password and empty salt are legal inputs. */
    snprintf(what, sizeof(what), "empty P and S");
    expect_true(what, ccpbkdf2(sha256, 0, NULL, 0, NULL, 1, 32, guard) == 0);

    /* Rejections must not touch the output. */
    memset(guard, 0x5a, sizeof(guard));
    expect_true("rejects iterations == 0",
                ccpbkdf2(sha256, 8, "password", 4, "salt", 0, 32, guard) != 0);
    expect_true("rejects dk_len == 0",
                ccpbkdf2(sha256, 8, "password", 4, "salt", 1, 0, guard) != 0);
    expect_true("rejects null output",
                ccpbkdf2(sha256, 8, "password", 4, "salt", 1, 32, NULL) != 0);
    expect_true("rejects null password with a length",
                ccpbkdf2(sha256, 8, NULL, 4, "salt", 1, 32, guard) != 0);
    expect_true("rejects null digest", ccpbkdf2(NULL, 8, "password", 4, "salt", 1, 32, guard) != 0);
    expect_true("rejection left the output alone", guard[0] == 0x5a);

    printf("libcc_kext_pbkdf2: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
