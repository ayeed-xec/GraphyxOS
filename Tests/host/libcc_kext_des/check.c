/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * DES and Triple-DES EDE (Kernel/libcc_kext) against the published examples:
 * the FIPS 46-3 single-DES key/plaintext/ciphertext, SP 800-67 appendix B.2
 * for three-key EDE, and the FIPS 81 CBC example with key 0123456789ABCDEF and
 * IV 1234567890ABCDEF over "Now is the time for all ". The three-block 3DES
 * CBC ciphertext has no vector in the standard, so it was produced with
 * OpenSSL 3.5.5 and agrees with the ECB vectors above.
 *
 * Also checked: decryption, in-place operation, the IV carried forward across
 * calls, weak and semi-weak keys from FIPS 74, parity rewriting, and that a
 * bad key length leaves an empty schedule instead of asserting.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccdes.h>

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define EXPECTED_CHECKS 316
#define MAXBYTES 64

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

static int same_hex(const char *a, const char *b)
{
    for (;; a++, b++) {
        unsigned char ca = (unsigned char)*a;
        unsigned char cb = (unsigned char)*b;

        if (tolower(ca) != tolower(cb)) {
            return 0;
        }
        if (ca == 0) {
            return 1;
        }
    }
}

static void expect(const char *what, const char *want, const unsigned char *got, size_t len)
{
    char text[2 * MAXBYTES + 1];

    hex(got, len, text);
    if (same_hex(text, want)) {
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

static unsigned char nibble(char c)
{
    if (c <= '9') {
        return (unsigned char)(c - '0');
    }
    return (unsigned char)((c >= 'a' ? c - 'a' : c - 'A') + 10);
}

static size_t unhex(const char *text, unsigned char *out)
{
    size_t len = strlen(text) / 2;

    for (size_t i = 0; i < len; i++) {
        out[i] = (unsigned char)(nibble(text[2 * i]) << 4 | nibble(text[2 * i + 1]));
    }
    return len;
}

static int same_schedule(const uint64_t a[16], const uint64_t b[16])
{
    return memcmp(a, b, 16 * sizeof(uint64_t)) == 0;
}

/* FIPS 46-3: K = 133457799BBCDFF1, P = 0123456789ABCDEF, C = 85E813540F0AB405. */
static void test_des_ecb(void)
{
    static const char *key_hex = "133457799BBCDFF1";
    static const char *pt_hex = "0123456789ABCDEF";
    static const char *ct_hex = "85E813540F0AB405";
    unsigned char key_raw[8], pt[8], ct[8], buf[8];
    struct ccdes_key key;

    unhex(key_hex, key_raw);
    unhex(pt_hex, pt);
    unhex(ct_hex, ct);
    ccdes_init(&key, 8, key_raw);

    ccdes_ecb_encrypt(&key, pt, buf);
    expect("FIPS 46-3 DES ECB encrypt", ct_hex, buf, 8);

    ccdes_ecb_decrypt(&key, ct, buf);
    expect("FIPS 46-3 DES ECB decrypt", pt_hex, buf, 8);

    memcpy(buf, pt, 8);
    ccdes_ecb_encrypt(&key, buf, buf);
    expect("DES ECB encrypt in place", ct_hex, buf, 8);

    ccdes_ecb_decrypt(&key, buf, buf);
    expect("DES ECB decrypt in place", pt_hex, buf, 8);

    /* An 8-byte key fills all three EDE positions, so 3DES degenerates. */
    expect_true("8-byte key gives three equal schedules",
                same_schedule(key.subkeys3[0], key.subkeys) &&
                    same_schedule(key.subkeys3[1], key.subkeys) &&
                    same_schedule(key.subkeys3[2], key.subkeys));
    ccdes3_ecb_encrypt(&key, pt, buf);
    expect("3DES on an 8-byte key equals DES", ct_hex, buf, 8);
}

/* SP 800-67 appendix B.2: three-key EDE over "The quick brown ". */
static void test_3des_ecb(void)
{
    static const char *key_hex = "0123456789ABCDEF23456789ABCDEF01456789ABCDEF0123";
    static const char *pt_hex = "54686520717566636B2062726F776E20";
    static const char *ct_hex = "A826FD8CE53B855FCCE21C8112256FE6";
    unsigned char key_raw[24], pt[16], ct[16], buf[16];
    struct ccdes_key key, first;

    unhex(key_hex, key_raw);
    unhex(pt_hex, pt);
    unhex(ct_hex, ct);
    ccdes_init(&key, 24, key_raw);

    /* The appendix B.2 example covers two blocks. */
    ccdes3_ecb_encrypt(&key, pt, buf);
    ccdes3_ecb_encrypt(&key, pt + 8, buf + 8);
    expect("SP 800-67 B.2 3DES ECB encrypt", ct_hex, buf, 16);

    ccdes3_ecb_decrypt(&key, ct, buf);
    ccdes3_ecb_decrypt(&key, ct + 8, buf + 8);
    expect("SP 800-67 B.2 3DES ECB decrypt", pt_hex, buf, 16);

    ccdes_init(&first, 8, key_raw);
    expect_true("24-byte key expands K1 as the DES schedule",
                same_schedule(first.subkeys, key.subkeys));

    /* A second published-style vector, agreed with OpenSSL. */
    unhex("0123456789ABCDEFFEDCBA987654321089ABCDEF01234567", key_raw);
    ccdes_init(&key, 24, key_raw);
    unhex("0123456789ABCDEF", pt);
    ccdes3_ecb_encrypt(&key, pt, buf);
    expect("3DES EDE K1/K2/K3 vector", "691747FD88B6D228", buf, 8);

    unhex("691747FD88B6D228", ct);
    ccdes3_ecb_decrypt(&key, ct, buf);
    expect("3DES EDE K1/K2/K3 decrypt", "0123456789ABCDEF", buf, 8);
}

/* FIPS 81 CBC: K = 0123456789ABCDEF, IV = 1234567890ABCDEF. */
static void test_des_cbc(void)
{
    static const char *key_hex = "0123456789ABCDEF";
    static const char *pt_hex = "4E6F77206973207468652074696D6520666F7220616C6C20";
    static const char *ct_hex = "E5C7CDDE872BF27C43E934008C389C0F683788499A7C05F6";
    unsigned char key_raw[8], iv[8], pt[24], ct[24], in_place[24];
    struct ccdes_key key;

    unhex(key_hex, key_raw);
    unhex("1234567890ABCDEF", iv);
    unhex(pt_hex, pt);
    unhex(ct_hex, ct);
    ccdes_init(&key, 8, key_raw);

    ccdes_cbc_encrypt(&key, iv, 3, pt, in_place);
    expect("FIPS 81 CBC encrypt", ct_hex, in_place, 24);
    expect("FIPS 81 CBC IV advanced to last block", "683788499A7C05F6", iv, 8);

    unhex("1234567890ABCDEF", iv);
    ccdes_cbc_decrypt(&key, iv, 3, ct, in_place);
    expect("FIPS 81 CBC decrypt", pt_hex, in_place, 24);
    expect("FIPS 81 CBC decrypt IV advanced", "683788499A7C05F6", iv, 8);

    unhex("1234567890ABCDEF", iv);
    memcpy(in_place, ct, 24);
    ccdes_cbc_decrypt(&key, iv, 3, in_place, in_place);
    expect("FIPS 81 CBC decrypt in place", pt_hex, in_place, 24);

    /* One CBC block with a zero IV is ECB, and the IV becomes the block. */
    unhex("133457799BBCDFF1", key_raw);
    unhex("0123456789ABCDEF", pt);
    ccdes_init(&key, 8, key_raw);
    memset(iv, 0, sizeof(iv));
    ccdes_cbc_encrypt(&key, iv, 1, pt, in_place);
    expect("one-block CBC equals ECB", "85E813540F0AB405", in_place, 8);
    expect("one-block CBC updates IV", "85E813540F0AB405", iv, 8);

    memset(iv, 0x5a, sizeof(iv));
    ccdes_cbc_encrypt(&key, iv, 0, pt, in_place);
    expect("zero-block CBC leaves IV alone", "5a5a5a5a5a5a5a5a", iv, 8);
}

static void test_3des_cbc(void)
{
    static const char *key_hex = "0123456789ABCDEF23456789ABCDEF01456789ABCDEF0123";
    static const char *pt_hex = "0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF";
    static const char *ct_hex = "92B5EA146F930370641C9B89BB6AFEE9AA61105C6A18304F";
    unsigned char key_raw[24], iv[8], pt[24], ct[24], buf[24];
    struct ccdes_key key;

    unhex(key_hex, key_raw);
    unhex("1234567890ABCDEF", iv);
    unhex(pt_hex, pt);
    unhex(ct_hex, ct);
    ccdes_init(&key, 24, key_raw);

    ccdes3_cbc_encrypt(&key, iv, 3, pt, buf);
    expect("3DES CBC encrypt", ct_hex, buf, 24);
    expect("3DES CBC IV advanced", "AA61105C6A18304F", iv, 8);

    unhex("1234567890ABCDEF", iv);
    memcpy(buf, ct, 24);
    ccdes3_cbc_decrypt(&key, iv, 3, buf, buf);
    expect("3DES CBC decrypt in place", pt_hex, buf, 24);
}

static void test_weak_keys(void)
{
    static const char *weak[] = {
        "0101010101010101", "FEFEFEFEFEFEFEFE", "E0E0E0E0F1F1F1F1", "1F1F1F1F0E0E0E0E",
        "01FE01FE01FE01FE", "FE01FE01FE01FE01", "1FE01FE00EF10EF1", "E01FE01FF10EF10E",
        "01E001E001F101F1", "E001E001F101F101", "1FFE1FFE0EFE0EFE", "FE1FFE1FFE0EFE0E",
        "011F011F010E010E", "1F011F010E010E01", "E0FEE0FEF1FEF1FE", "FEE0FEE0FEF1FEF1",
    };
    unsigned char raw[24];
    char text[64];

    for (size_t i = 0; i < 16; i++) {
        unhex(weak[i], raw);
        snprintf(text, sizeof(text), "weak/semi-weak key %s", weak[i]);
        expect_true(text, ccdes_key_is_weak(raw, 8));
    }

    unhex("133457799BBCDFF1", raw);
    expect_true("strong DES key is not weak", !ccdes_key_is_weak(raw, 8));

    /* Parity bits are not part of the key, so clearing them keeps it weak. */
    memset(raw, 0, 8);
    expect_true("weak key with parity bits cleared", ccdes_key_is_weak(raw, 8));

    unhex("0123456789ABCDEF23456789ABCDEF01456789ABCDEF0123", raw);
    expect_true("distinct three-key 3DES is not weak", !ccdes_key_is_weak(raw, 24));

    unhex("0123456789ABCDEF0123456789ABCDEFFFFFFFFFFFFFFF", raw);
    expect_true("3DES with K1 equal to K2 is weak", ccdes_key_is_weak(raw, 24));

    unhex("0123456789ABCDEF23456789ABCDEF010123456789ABCDEF", raw);
    expect_true("3DES with K1 equal to K3 is weak", ccdes_key_is_weak(raw, 24));

    unhex("010101010101010123456789ABCDEF01456789ABCDEF0123", raw);
    expect_true("3DES with a weak component is weak", ccdes_key_is_weak(raw, 24));

    expect_true("seven bytes is not a DES key", !ccdes_key_is_weak(raw, 7));
    expect_true("NULL is not a weak key", !ccdes_key_is_weak(NULL, 8));
}

static void test_odd_parity(void)
{
    unsigned char key[24];
    int all_odd = 1;
    int data_bits_kept = 1;

    for (unsigned v = 0; v < 256; v++) {
        unsigned char byte = (unsigned char)v;
        unsigned char out = byte;
        unsigned ones = 0;

        ccdes_key_set_odd_parity(&out, 1);
        for (unsigned b = out; b != 0; b >>= 1) {
            ones += b & 1u;
        }
        expect_true("parity of every byte becomes odd", (ones & 1u) != 0);
    }

    /* The low bit is the only one rewritten. */
    for (unsigned v = 0; v < 256; v++) {
        unsigned char in = (unsigned char)v;
        unsigned char out = in;

        ccdes_key_set_odd_parity(&out, 1);
        if ((out & 0xfe) != (in & 0xfe)) {
            data_bits_kept = 0;
        }
    }
    expect_true("odd parity keeps the seven key bits", data_bits_kept);

    memset(key, 0xa5, sizeof(key));
    ccdes_key_set_odd_parity(key, sizeof(key));
    all_odd = 1;
    for (size_t i = 0; i < sizeof(key); i++) {
        unsigned ones = 0;

        for (unsigned b = key[i]; b != 0; b >>= 1) {
            ones += b & 1u;
        }
        if ((ones & 1u) == 0) {
            all_odd = 0;
        }
    }
    expect_true("24-byte key gets odd parity", all_odd);

    unhex("133457799BBCDFF1", key);
    ccdes_key_set_odd_parity(key, 8);
    expect("already odd-parity key is unchanged", "133457799BBCDFF1", key, 8);
}

static void test_bad_key_length(void)
{
    unsigned char raw[8] = {0};
    struct ccdes_key key;
    int zero = 1;

    memset(&key, 0xff, sizeof(key));
    ccdes_init(&key, 7, raw);
    for (size_t i = 0; i < 16; i++) {
        if (key.subkeys[i] != 0) {
            zero = 0;
        }
        for (size_t j = 0; j < 3; j++) {
            if (key.subkeys3[j][i] != 0) {
                zero = 0;
            }
        }
    }
    expect_true("bad key length leaves an empty schedule", zero);
}

/*
 * FIPS 113 CBC-MAC: zero-IV CBC over whole blocks, final block written out.
 * The expected final blocks are CBC ciphertext blocks from OpenSSL 3.
 */
static void test_cbc_cksum(void)
{
    unsigned char raw[24], in[MAXBYTES], out[8];
    struct ccdes_key key;

    unhex("0123456789abcdef", raw);
    unhex("0123456789abcdef", in);
    ccdes_init(&key, 8, raw);

    ccdes_cbc_cksum(&key, in, 8, out);
    expect("CBC-MAC one block", "56cc09e7cfdc4cef", out, 8);

    unhex("0123456789abcdeffedcba9876543210", in);
    ccdes_cbc_cksum(&key, in, 16, out);
    expect("CBC-MAC two blocks", "67fa7ac1e76356af", out, 8);

    memset(out, 0xff, sizeof(out));
    expect_true("CBC-MAC rejects a zero length", ccdes_cbc_cksum(&key, in, 0, out) != 0);
    {
        static const unsigned char zero[8] = {0};
        expect_true("CBC-MAC zeroes the output on error", memcmp(out, zero, 8) == 0);
    }

    memset(out, 0xff, sizeof(out));
    expect_true("CBC-MAC rejects a partial block", ccdes_cbc_cksum(&key, in, 12, out) != 0);
    {
        static const unsigned char zero[8] = {0};
        expect_true("CBC-MAC partial error zeroes the output", memcmp(out, zero, 8) == 0);
    }

    unhex("0123456789abcdef23456789abcdef01456789abcdef0123", raw);
    ccdes_init(&key, 24, raw);

    unhex("0123456789abcdef", in);
    ccdes3_cbc_cksum(&key, in, 8, out);
    expect("3DES CBC-MAC one block", "f2afd84ee809e2b5", out, 8);

    unhex("0123456789abcdeffedcba9876543210", in);
    ccdes3_cbc_cksum(&key, in, 16, out);
    expect("3DES CBC-MAC two blocks", "4323c84321bd5a51", out, 8);

    memset(out, 0xff, sizeof(out));
    expect_true("3DES CBC-MAC rejects a zero length", ccdes3_cbc_cksum(&key, in, 0, out) != 0);
    memset(out, 0xff, sizeof(out));
    expect_true("3DES CBC-MAC rejects a partial block", ccdes3_cbc_cksum(&key, in, 15, out) != 0);
}

int main(void)
{
    test_des_ecb();
    test_3des_ecb();
    test_des_cbc();
    test_3des_cbc();
    test_weak_keys();
    test_odd_parity();
    test_bad_key_length();
    test_cbc_cksum();

    if (passed + failed != EXPECTED_CHECKS) {
        fprintf(stderr, "  expected %d checks, ran %d\n", EXPECTED_CHECKS, passed + failed);
        failed++;
    }
    printf("libcc_kext_des: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
