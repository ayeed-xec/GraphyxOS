/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * scrypt (RFC 7914) in Kernel/libcc_kext: the three example parameter sets the
 * RFC publishes, plus the parameter rejections the header promises. The
 * expected values were cross-checked against OpenSSL 3.5's EVP_PBE_scrypt, so
 * the suite is not pinned to this implementation.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <corecrypto/ccscrypt.h>

#define EXPECTED_CHECKS 13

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

static void expect(int condition, const char *what)
{
    if (condition) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s: failed\n", what);
        failed++;
    }
}

/* Runs one case and compares the key with an expected hex string. Returns 0 on
 * success so the callers can chain. */
static int run_case(const char *password, const char *salt, uint64_t n, unsigned r, unsigned p,
                    size_t key_nbytes, const char *want, const char *what)
{
    size_t ws = ccscrypt_workspace_nbytes(n, r, p);
    unsigned char *buf = malloc(ws == 0 ? 1 : ws);
    unsigned char key[128];
    struct ccscrypt_ctx ctx = {buf};
    char text[257];
    int rc;

    if (buf == NULL) {
        fprintf(stderr, "  %s: out of memory\n", what);
        failed++;
        return -1;
    }
    rc = ccscrypt(&ctx, strlen(password), password, strlen(salt), salt, n, r, p, key_nbytes, key);
    hex(key, key_nbytes, text);
    if (rc == 0 && strcmp(text, want) == 0) {
        passed++;
        free(buf);
        return 0;
    }
    fprintf(stderr, "  %s\n    want %s\n    got  %s\n", what, want, rc == 0 ? text : "(error)");
    failed++;
    free(buf);
    return -1;
}

int main(void)
{
    unsigned char key[64];
    struct ccscrypt_ctx none = {NULL};

    (void)run_case("", "", 16, 1, 1, 64,
                   "77d6576238657b203b19ca42c18a0497f16b4844e3074ae8dfdffa3fede21442"
                   "fcd0069ded0948f8326a753a0fc81f17e8d3e0fb2e0d3628cf35e20c38d18906",
                   "RFC 7914 case 1");
    (void)run_case("password", "NaCl", 1024, 8, 16, 64,
                   "fdbabe1c9d3472007856e7190d01e9fe7c6ad7cbc8237830e77376634b373162"
                   "2eaf30d92e22a3886ff109279d9830dac727afb94a83ee6d8360cbdfa2cc0640",
                   "RFC 7914 case 2");
    (void)run_case("pleaseletmein", "SodiumChloride", 16384, 8, 1, 64,
                   "7023bdcb3afd7348461c06cd81fd38ebfda8fbba904f8e3ea9b543f6545da1f2"
                   "d5432955613f0fcf62d49705242a9af9e61e85dc0d651e40dfcf017b45575887",
                   "RFC 7914 case 3");
    (void)run_case("pw", "salty", 2, 1, 1, 32,
                   "50ab1187ae2306e7323acad05bd04777934c71f66f4142984fe730fe9440366d",
                   "smallest N");

    /* Sizing: one workspace for the whole parameter set, and 0 when the
     * parameters cannot be used at all. */
    expect(ccscrypt_workspace_nbytes(1024, 8, 16) == 128u * 8u * (1024u + 16u + 2u),
           "workspace is 128*r*(N+p+2)");
    expect(ccscrypt_workspace_nbytes(3, 8, 1) == 0, "N not a power of two");
    expect(ccscrypt_workspace_nbytes(1, 8, 1) == 0, "N below two");
    expect(ccscrypt_workspace_nbytes(16, 0, 1) == 0, "r of zero");
    expect(ccscrypt_workspace_nbytes(16, 1, 0) == 0, "p of zero");

    /* Rejections: the same parameters the sizing refuses, and a NULL buffer. */
    expect(ccscrypt(&none, 2, "pw", 5, "salty", 16, 1, 1, 32, key) == -1, "NULL workspace");

    {
        size_t ws = ccscrypt_workspace_nbytes(16, 1, 1);
        unsigned char *buf = malloc(ws + 4);
        struct ccscrypt_ctx aligned = {buf};
        struct ccscrypt_ctx odd = {buf + 1};

        expect(ccscrypt(&aligned, 2, "pw", 5, "salty", 3, 1, 1, 32, key) == -1,
               "non-power-of-two N refused");
        expect(ccscrypt(&odd, 2, "pw", 5, "salty", 16, 1, 1, 32, key) == -1,
               "misaligned workspace refused");
        expect(ccscrypt(&aligned, 2, "pw", 5, "salty", 16, 1, 1, 0, key) == -1,
               "zero-length key refused");
        free(buf);
    }

    if (passed + failed != EXPECTED_CHECKS) {
        fprintf(stderr, "  expected %d checks, ran %d\n", EXPECTED_CHECKS, passed + failed);
        failed++;
    }
    printf("libcc_kext_scrypt: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
