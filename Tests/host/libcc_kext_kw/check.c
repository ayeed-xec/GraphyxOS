/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES Key Wrap against the published vectors: RFC 3394 §4.1 to §4.4 (128,
 * 192 and 256-bit KEKs) and RFC 5649 §6 examples 1 and 2, then round trips
 * for every padded length 1..40 bytes, in-place wrap, and the rejections a
 * tampered ciphertext and a short plaintext must produce.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccaes.h>
#include <corecrypto/ccwrap.h>

#include <stdio.h>
#include <string.h>

#define MAXBYTES 128

static int passed;
static int failed;

static unsigned char nibble(char c)
{
    return (unsigned char)(c <= '9' ? c - '0' : c - 'a' + 10);
}

static size_t unhex(const char *s, unsigned char *out)
{
    size_t n = 0;

    while (s[0] != 0 && s[1] != 0) {
        out[n++] = (unsigned char)((nibble(s[0]) << 4) | nibble(s[1]));
        s += 2;
    }
    return n;
}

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

static void ok(const char *what, int condition)
{
    if (condition) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s: did not hold\n", what);
        failed++;
    }
}

static void kw_case(const char *name, const char *kek_hex, const char *data_hex,
                    const char *want_hex)
{
    unsigned char kek[MAXBYTES], data[MAXBYTES], out[MAXBYTES + 8], back[MAXBYTES];
    size_t kek_len = unhex(kek_hex, kek);
    size_t data_len = unhex(data_hex, data);
    char what[128];

    snprintf(what, sizeof(what), "%s wrap", name);
    ok(what, cckw_wrap(kek_len, kek, data_len, data, out) == 0);
    expect(what, want_hex, out, data_len + 8);

    snprintf(what, sizeof(what), "%s unwrap", name);
    ok(what, cckw_unwrap(kek_len, kek, data_len + 8, out, back) == 0);
    expect(what, data_hex, back, data_len);
}

static void test_rfc3394(void)
{
    const char *kek128 = "000102030405060708090a0b0c0d0e0f";
    const char *kek192 = "000102030405060708090a0b0c0d0e0f1011121314151617";
    const char *kek256 = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";
    const char *data128 = "00112233445566778899aabbccddeeff";
    const char *data160 = "00112233445566778899aabbccddeeff0001020304050607";
    const char *data256 = "00112233445566778899aabbccddeeff000102030405060708090a0b0c0d0e0f";

    kw_case("§4.1", kek128, data128, "1fa68b0a8112b447aef34bd8fb5a7b829d3e862371d2cfe5");
    kw_case("§4.2", kek192, data128, "96778b25ae6ca435f92b5b97c050aed2468ab8a17ad84e5d");
    kw_case("§4.3", kek256, data128, "64e8c3f9ce0f5ba263e9777905818a2a93c8191e7d6e8ae7");
    kw_case("§4.4", kek192, data160,
            "031d33264e15d33268f24ec260743edce1c6c7ddee725a936ba814915c6762d2");
    kw_case("§4.6", kek256, data256,
            "28c9f404c4b810f4cbccb35cfb87f8263f5786e2d80ed326cbc7f0e71a99f43b"
            "fb988b9b7a02dd21");
}

static void test_rfc5649(void)
{
    unsigned char kek[MAXBYTES], data[MAXBYTES], out[MAXBYTES + 8], back[MAXBYTES];

    /* RFC 5649 §6 example 1: 20 bytes in, 32 out. */
    unhex("5840df6e29b02af1ab493b705bf16ea1ae8338f4dcc176a8", kek);
    unhex("c37b7e6492584340bed12207808941155068f738", data);
    ok("§6.1 wrap", cckwp_wrap(24, kek, 20, data, out) == 0);
    expect("§6.1 wrapped", "138bdeaa9b8fa7fc61f97742e72248ee5ae6ae5360d1ae6a5f54f373fa543b6a", out,
           32);
    ok("§6.1 unwrap", cckwp_unwrap(24, kek, 32, out, back) == 0);
    expect("§6.1 plain", "c37b7e6492584340bed12207808941155068f738", back, 20);

    /* Example 2: 7 bytes in, 16 out. */
    unhex("466f7250617369", data);
    ok("§6.2 wrap", cckwp_wrap(24, kek, 7, data, out) == 0);
    expect("§6.2 wrapped", "afbeb0f07dfbf5419200f2ccb50bb24f", out, 16);
    ok("§6.2 unwrap", cckwp_unwrap(24, kek, 16, out, back) == 0);
    expect("§6.2 plain", "466f7250617369", back, 7);
}

static void test_round_trips(void)
{
    unsigned char kek[32], data[64], out[72], back[64];

    for (size_t i = 0; i < sizeof(kek); i++) {
        kek[i] = (unsigned char)(i * 5 + 1);
    }
    for (size_t i = 0; i < sizeof(data); i++) {
        data[i] = (unsigned char)(i * 11 + 7);
    }
    for (size_t len = 1; len <= 40; len++) {
        size_t wrapped = cckwp_wrapped_size(len);
        char what[64];

        snprintf(what, sizeof(what), "padded round trip %zu bytes", len);
        ok(what, cckwp_wrap(32, kek, len, data, out) == 0 && wrapped <= sizeof(out) &&
                     cckwp_unwrap(32, kek, wrapped, out, back) == 0 &&
                     memcmp(back, data, len) == 0);
    }

    /* In place: wrap over the plaintext buffer. */
    memcpy(out, data, 32);
    ok("in-place wrap", cckw_wrap(16, kek, 32, out, out) == 0);
    ok("in-place unwrap", cckw_unwrap(16, kek, 40, out, out) == 0);
    ok("in-place round trip", memcmp(out, data, 32) == 0);
}

static void test_rejections(void)
{
    unsigned char kek[32] = {0}, data[32] = {0}, out[48], back[48];

    ok("short key data", cckw_wrap(16, kek, 8, data, out) != 0);
    ok("key data not a multiple of 8", cckw_wrap(16, kek, 20, data, out) != 0);
    ok("bad KEK size", cckw_wrap(20, kek, 16, data, out) != 0);
    ok("null key", cckw_wrap(16, NULL, 16, data, out) != 0);
    ok("empty padded input", cckwp_wrap(16, kek, 0, data, out) != 0);
    ok("padded unwrap of 8 bytes", cckwp_unwrap(16, kek, 8, data, out) != 0);
    ok("unwrap of one block is too short", cckw_unwrap(16, kek, 16, data, out) != 0);
    ok("unwrap of a partial block pair", cckw_unwrap(16, kek, 20, data, out) != 0);

    /* n == 1 decrypts the single block and holds the AIV plus the payload in
     * it; a valid AIV with a non-zero pad byte after the 7-byte payload must
     * still be refused. The block below is AES(KEK, AIV || "ForPasi" || 0x01). */
    {
        unsigned char kek24[24], block[16];
        struct ccaes_key sched;

        unhex("5840df6e29b02af1ab493b705bf16ea1ae8338f4dcc176a8", kek24);
        unhex("a65959a600000007466f725061736901", block);
        ccaes_expand_key(&sched, sizeof(kek24), kek24);
        ccaes_encrypt_block(&sched, block, block);
        memset(back, 0x77, sizeof(back));
        ok("padded unwrap rejects non-zero padding", cckwp_unwrap(24, kek24, 16, block, back) != 0);
        ok("padding rejection left no plaintext", back[0] == 0 && back[7] == 0);
    }

    /* A flipped bit in the wrapped form must be caught, and leave no plaintext. */
    memset(out, 0, sizeof(out));
    ok("wrap for tamper", cckw_wrap(16, kek, 16, data, out) == 0);
    out[9] ^= 0x40;
    memset(back, 0x77, sizeof(back));
    ok("tampered ciphertext rejected", cckw_unwrap(16, kek, 24, out, back) != 0);
    ok("rejected unwrap left no plaintext", back[0] == 0 && back[15] == 0);

    memset(out, 0, sizeof(out));
    ok("padded wrap for tamper", cckwp_wrap(16, kek, 16, data, out) == 0);
    out[3] ^= 0x01;
    ok("tampered padded ciphertext rejected", cckwp_unwrap(16, kek, 24, out, back) != 0);
}

int main(void)
{
    test_rfc3394();
    test_rfc5649();
    test_round_trips();
    test_rejections();

    printf("libcc_kext_kw: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
