/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-CCM against the four examples in SP 800-38C Appendix C, then round trips over every payload
 * length 0..40 with tag 16 and a 13-byte nonce, in-place operation, and a tag rejection that must
 * leave no plaintext.
 *
 * The example values were cross-checked against Python's `cryptography`
 * AESCCM before being written here.
 */

#include <corecrypto/ccccm.h>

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

static void expect(const char *what, const char *want_hex, const unsigned char *got, size_t len)
{
    unsigned char want[MAXBYTES];
    size_t want_len = unhex(want_hex, want);

    if (want_len == len && memcmp(want, got, len) == 0) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s\n    want %s\n    got  ", what, want_hex);
        for (size_t i = 0; i < len; i++) {
            fprintf(stderr, "%02x", got[i]);
        }
        fprintf(stderr, "\n");
        failed++;
    }
}

static void test_examples(void)
{
    unsigned char key[16], nonce[13], aad[16], plain[48];
    unsigned char out[MAXBYTES], back[MAXBYTES];

    unhex("404142434445464748494a4b4c4d4e4f", key);

    /* C.1: 7-byte nonce, 8-byte AAD, 4-byte payload, 4-byte tag. */
    unhex("10111213141516", nonce);
    unhex("0001020304050607", aad);
    unhex("20212223", plain);
    ok("C.1 encrypt", ccm_encrypt(16, key, nonce, 7, aad, 8, plain, 4, out, 4) == 0);
    expect("C.1 ciphertext", "7162015b4dac255d", out, 8);
    ok("C.1 decrypt", ccm_decrypt(16, key, nonce, 7, aad, 8, out, 4, back, 4) == 0);
    ok("C.1 plaintext", memcmp(back, plain, 4) == 0);

    /* C.2: 8-byte nonce, 16-byte AAD, 16-byte payload, 6-byte tag. */
    unhex("1011121314151617", nonce);
    unhex("000102030405060708090a0b0c0d0e0f", aad);
    unhex("202122232425262728292a2b2c2d2e2f", plain);
    ok("C.2 encrypt", ccm_encrypt(16, key, nonce, 8, aad, 16, plain, 16, out, 6) == 0);
    expect("C.2 ciphertext", "d2a1f0e051ea5f62081a7792073d593d1fc64fbfaccd", out, 22);
    ok("C.2 decrypt", ccm_decrypt(16, key, nonce, 8, aad, 16, out, 16, back, 6) == 0);
    ok("C.2 plaintext", memcmp(back, plain, 16) == 0);

    /* A flipped ciphertext byte must be rejected. */
    out[0] ^= 0x01;
    ok("C.2 tamper rejected", ccm_decrypt(16, key, nonce, 8, aad, 16, out, 16, back, 6) != 0);
}

/* C.3 has a payload that is not whole blocks, and C.4 the second form of the
 * AAD length: 0xfffe and four bytes. */
static void test_long_examples(void)
{
    static unsigned char aad[65536];
    unsigned char key[16], nonce[13], plain[32], out[MAXBYTES], back[MAXBYTES];

    for (size_t i = 0; i < sizeof(aad); i++) {
        aad[i] = (unsigned char)i;
    }
    for (size_t i = 0; i < sizeof(plain); i++) {
        plain[i] = (unsigned char)(0x20 + i);
    }
    unhex("404142434445464748494a4b4c4d4e4f", key);
    unhex("101112131415161718191a1b1c", nonce);

    ok("C.3 encrypt", ccm_encrypt(16, key, nonce, 12, aad, 20, plain, 24, out, 8) == 0);
    expect("C.3 ciphertext", "e3b201a9f5b71a7a9b1ceaeccd97e70b6176aad9a4428aa5484392fbc1b09951",
           out, 32);
    ok("C.4 encrypt", ccm_encrypt(16, key, nonce, 13, aad, sizeof(aad), plain, 32, out, 14) == 0);
    expect("C.4 ciphertext",
           "69915dad1e84c6376a68c2967e4dab615ae0fd1faec44cc484828529463ccf72"
           "b4ac6bec93e8598e7f0dadbcea5b",
           out, 46);
    ok("C.4 decrypt", ccm_decrypt(16, key, nonce, 13, aad, sizeof(aad), out, 32, back, 14) == 0 &&
                          memcmp(back, plain, 32) == 0);
}

static void test_round_trips(void)
{
    unsigned char key[32], nonce[13], aad[32], plain[64], out[80], back[64];

    for (size_t i = 0; i < sizeof(key); i++) {
        key[i] = (unsigned char)(i * 3 + 1);
    }
    for (size_t i = 0; i < sizeof(nonce); i++) {
        nonce[i] = (unsigned char)(i * 7 + 2);
    }
    for (size_t i = 0; i < sizeof(aad); i++) {
        aad[i] = (unsigned char)(i * 5 + 3);
    }
    for (size_t i = 0; i < sizeof(plain); i++) {
        plain[i] = (unsigned char)(i * 11 + 4);
    }

    for (size_t len = 0; len <= 40; len++) {
        char what[80];

        snprintf(what, sizeof(what), "round trip %zu bytes", len);
        ok(what, ccm_encrypt(32, key, nonce, 13, aad, 20, plain, len, out, 16) == 0 &&
                     ccm_decrypt(32, key, nonce, 13, aad, 20, out, len, back, 16) == 0 &&
                     memcmp(back, plain, len) == 0);
    }

    /* In place, 13-byte nonce, empty AAD. */
    memcpy(out, plain, 32);
    ok("in-place encrypt", ccm_encrypt(16, key, nonce, 13, NULL, 0, out, 32, out, 16) == 0);
    ok("in-place decrypt", ccm_decrypt(16, key, nonce, 13, NULL, 0, out, 32, out, 16) == 0);
    ok("in-place round trip", memcmp(out, plain, 32) == 0);
}

static void test_rejections(void)
{
    unsigned char key[16] = {0}, nonce[13] = {0}, data[32] = {0}, out[48];

    ok("tag 3 rejected", ccm_encrypt(16, key, nonce, 12, NULL, 0, data, 4, out, 3) != 0);
    ok("tag 18 rejected", ccm_encrypt(16, key, nonce, 12, NULL, 0, data, 4, out, 18) != 0);
    ok("6-byte nonce rejected", ccm_encrypt(16, key, nonce, 6, NULL, 0, data, 4, out, 16) != 0);
    ok("14-byte nonce rejected", ccm_encrypt(16, key, nonce, 14, NULL, 0, data, 4, out, 16) != 0);
    ok("bad key size rejected", ccm_encrypt(20, key, nonce, 12, NULL, 0, data, 4, out, 16) != 0);
    ok("null output rejected", ccm_encrypt(16, key, nonce, 12, NULL, 0, data, 4, NULL, 16) != 0);
}

/*
 * A 13-byte nonce means L = 2, so the message length field holds at most
 * 2^16-1 bytes. One byte more must be refused before anything is written. The
 * AAD has its own length encoding (A.2.2) and is not limited by the nonce:
 * example 4 of the standard has a 13-byte nonce and 65536 bytes of AAD.
 */
static void test_length_limit(void)
{
    static unsigned char data[65536];
    static unsigned char out[65536 + 16];
    unsigned char key[16] = {0}, nonce[13] = {0};

    memset(data, 0x3c, sizeof(data));
    memset(out, 0x5a, sizeof(out));
    ok("nbytes over the L=2 limit rejected",
       ccm_encrypt(16, key, nonce, sizeof(nonce), NULL, 0, data, 65536, out, 16) != 0);
    ok("nothing written for a refused length", out[0] == 0x5a && out[65535] == 0x5a);
}

int main(void)
{
    test_examples();
    test_long_examples();
    test_round_trips();
    test_rejections();
    test_length_limit();

    printf("libcc_kext_ccm: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
