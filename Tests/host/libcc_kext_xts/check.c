/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-XTS against the test vectors in IEEE 1619-2007 Annex B (XTS-AES-128 and
 * XTS-AES-256) and IEEE P1619/D16 Annex B (data units that are not a multiple
 * of 16 bytes), plus round trips at the block boundaries and in place.
 *
 * The mode itself counts in blocks, as its callers do (xnu's corecrypto_aesxts.c
 * passes `ptlen / 16`); ccpad_xts_* takes bytes and steals. A vector of whole
 * blocks goes through both.
 */

#include <corecrypto/ccpad.h>
#include <corecrypto/ccxts.h>

#include <stdio.h>
#include <string.h>

#define MAXBYTES 256

static int passed;
static int failed;

static void result(int ok, const char *name)
{
    if (ok != 0) {
        passed++;
        printf("ok   %s\n", name);
    }
    else {
        failed++;
        printf("FAIL %s\n", name);
    }
}

static int nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/* Decode hex into out; returns the byte count, or (size_t)-1 on bad input. */
static size_t from_hex(uint8_t *out, size_t cap, const char *hex)
{
    size_t len = strlen(hex);
    size_t n;

    if (len % 2 != 0) {
        return (size_t)-1;
    }
    n = len / 2;
    if (n > cap) {
        return (size_t)-1;
    }
    for (size_t i = 0; i < n; i++) {
        int hi = nibble(hex[2 * i]);
        int lo = nibble(hex[2 * i + 1]);

        if (hi < 0 || lo < 0) {
            return (size_t)-1;
        }
        out[i] = (uint8_t)((unsigned)hi << 4 | (unsigned)lo);
    }
    return n;
}

/* Two equal keys are reported and still work: callers ignore the error, and
 * vector 1 of the standard has a data key and a tweak key of zero. */
static int init_ok(int rc, const uint8_t *key, size_t key_len)
{
    return (rc != 0) == (memcmp(key, key + key_len, key_len) == 0);
}

static void vector(const char *name, const char *key_hex, const char *tweak_hex, const char *pt_hex,
                   const char *ct_hex)
{
    const struct ccmode_xts *enc = ccaes_xts_encrypt_mode();
    const struct ccmode_xts *dec = ccaes_xts_decrypt_mode();
    ccxts_ctx_decl(ccxts_ctx_size(enc), enc_ctx);
    ccxts_ctx_decl(ccxts_ctx_size(dec), dec_ctx);
    uint8_t key[64];
    uint8_t raw_tweak[CCAES_BLOCK_SIZE];
    uint8_t tweak[CCAES_BLOCK_SIZE];
    uint8_t pt[MAXBYTES];
    uint8_t ct[MAXBYTES];
    uint8_t got[MAXBYTES];
    uint8_t back[MAXBYTES];
    size_t raw = from_hex(key, sizeof(key), key_hex);
    size_t n = from_hex(pt, sizeof(pt), pt_hex);
    size_t m = from_hex(ct, sizeof(ct), ct_hex);
    size_t t = from_hex(raw_tweak, sizeof(raw_tweak), tweak_hex);
    int ok = raw != (size_t)-1 && n != (size_t)-1 && m == n && t == sizeof(raw_tweak) &&
             raw % 2 == 0 &&
             init_ok(ccxts_init(enc, enc_ctx, raw / 2, key, key + raw / 2), key, raw / 2);

    memset(got, 0xa5, sizeof(got));
    memset(back, 0xa5, sizeof(back));
    if (ok != 0) {
        ccxts_set_tweak(enc, enc_ctx, tweak, raw_tweak);
        ccpad_xts_encrypt(enc, enc_ctx, tweak, n, pt, got);
        ok = memcmp(got, ct, n) == 0;
    }
    if (ok != 0 && n % CCAES_BLOCK_SIZE == 0) {
        memset(got, 0xa5, sizeof(got));
        ccxts_set_tweak(enc, enc_ctx, tweak, raw_tweak);
        ccxts_update(enc, enc_ctx, tweak, n / CCAES_BLOCK_SIZE, pt, got);
        ok = memcmp(got, ct, n) == 0;
    }
    if (ok != 0) {
        ok = init_ok(ccxts_init(dec, dec_ctx, raw / 2, key, key + raw / 2), key, raw / 2);
    }
    if (ok != 0) {
        ccxts_set_tweak(dec, dec_ctx, tweak, raw_tweak);
        ccpad_xts_decrypt(dec, dec_ctx, tweak, n, ct, back);
        ok = memcmp(back, pt, n) == 0;
    }
    if (ok != 0 && n % CCAES_BLOCK_SIZE == 0) {
        memset(back, 0xa5, sizeof(back));
        ccxts_set_tweak(dec, dec_ctx, tweak, raw_tweak);
        ccxts_update(dec, dec_ctx, tweak, n / CCAES_BLOCK_SIZE, ct, back);
        ok = memcmp(back, pt, n) == 0;
    }
    result(ok, name);
}

/* Encrypt and decrypt nbytes of patterned data with a double key of key_len
 * bytes. The plaintext is the same bytes the vectors use, so stealing crosses
 * both zero and non-zero bytes. */
static void roundtrip(size_t key_len, size_t nbytes, int in_place)
{
    const struct ccmode_xts *enc = ccaes_xts_encrypt_mode();
    const struct ccmode_xts *dec = ccaes_xts_decrypt_mode();
    ccxts_ctx_decl(ccxts_ctx_size(enc), enc_ctx);
    ccxts_ctx_decl(ccxts_ctx_size(dec), dec_ctx);
    uint8_t key[64];
    uint8_t raw_tweak[CCAES_BLOCK_SIZE];
    uint8_t tweak[CCAES_BLOCK_SIZE];
    uint8_t in[MAXBYTES];
    uint8_t out[MAXBYTES];
    uint8_t back[MAXBYTES];
    char name[96];
    int ok = nbytes <= MAXBYTES;

    for (size_t i = 0; i < sizeof(key); i++) {
        key[i] = (uint8_t)(0x40u + (unsigned)i);
    }
    for (size_t i = 0; i < sizeof(raw_tweak); i++) {
        raw_tweak[i] = (uint8_t)(0x90u + (unsigned)i);
    }
    for (size_t i = 0; i < nbytes; i++) {
        in[i] = (uint8_t)i;
    }

    if (ok != 0) {
        ok = ccxts_init(enc, enc_ctx, key_len, key, key + key_len) == 0 &&
             ccxts_init(dec, dec_ctx, key_len, key, key + key_len) == 0;
    }
    if (ok != 0 && in_place != 0) {
        memcpy(out, in, nbytes);
        ccxts_set_tweak(enc, enc_ctx, tweak, raw_tweak);
        ccpad_xts_encrypt(enc, enc_ctx, tweak, nbytes, out, out);
        ok = memcmp(out, in, nbytes) != 0;
        ccxts_set_tweak(dec, dec_ctx, tweak, raw_tweak);
        ccpad_xts_decrypt(dec, dec_ctx, tweak, nbytes, out, out);
        ok = ok != 0 && memcmp(out, in, nbytes) == 0;
    }
    else if (ok != 0) {
        memset(out, 0xa5, sizeof(out));
        memset(back, 0xa5, sizeof(back));
        ccxts_set_tweak(enc, enc_ctx, tweak, raw_tweak);
        ccpad_xts_encrypt(enc, enc_ctx, tweak, nbytes, in, out);
        ok = memcmp(out, in, nbytes) != 0;
        ccxts_set_tweak(dec, dec_ctx, tweak, raw_tweak);
        ccpad_xts_decrypt(dec, dec_ctx, tweak, nbytes, out, back);
        ok = ok != 0 && memcmp(back, in, nbytes) == 0;
    }

    snprintf(name, sizeof(name), "roundtrip %s key=%zu data=%zu",
             in_place != 0 ? "in-place" : "out-of-place", key_len, nbytes);
    result(ok, name);
}

/* A data unit shorter than one block is outside IEEE 1619: crypt must not
 * touch the output. */
static void short_unit(size_t nbytes)
{
    const struct ccmode_xts *enc = ccaes_xts_encrypt_mode();
    ccxts_ctx_decl(ccxts_ctx_size(enc), ctx);
    uint8_t key[32] = {0};
    uint8_t tweak[CCAES_BLOCK_SIZE] = {0};
    uint8_t in[MAXBYTES];
    uint8_t out[MAXBYTES];
    char name[64];
    int ok;

    key[0] = 1;
    ok = ccxts_init(enc, ctx, 16, key, key + 16) == 0;

    memset(in, 0x11, sizeof(in));
    memset(out, 0x5a, sizeof(out));
    if (ok != 0) {
        ccpad_xts_encrypt(enc, ctx, tweak, nbytes, in, out);
        ok = out[0] == 0x5a && out[sizeof(out) - 1] == 0x5a;
    }
    snprintf(name, sizeof(name), "short data unit %zu left untouched", nbytes);
    result(ok, name);
}

int main(void)
{
    /* IEEE 1619-2007 Annex B, XTS-AES-128 (two 128-bit keys). */
    vector("IEEE 1619 vector 1 (32-byte data)",
           "0000000000000000000000000000000000000000000000000000000000000000",
           "00000000000000000000000000000000",
           "0000000000000000000000000000000000000000000000000000000000000000",
           "917CF69EBD68B2EC9B9FE9A3EADDA692CD43D2F59598ED858C02C2652FBF922E");
    vector("IEEE 1619 vector 2 (32-byte data)",
           "1111111111111111111111111111111122222222222222222222222222222222",
           "33333333330000000000000000000000",
           "4444444444444444444444444444444444444444444444444444444444444444",
           "C454185E6A16936E39334038ACEF838BFB186FFF7480ADC4289382ECD6D394F0");

    /* IEEE 1619-2007 vector 4 is a 512-byte XTS-AES-128 unit; its first blocks
     * do not depend on the unit length, so they pin the 16- and 32-byte cases. */
    vector("IEEE 1619 vector 4 prefix, 16-byte data",
           "2718281828459045235360287471352631415926535897932384626433832795",
           "00000000000000000000000000000000", "000102030405060708090A0B0C0D0E0F",
           "27A7479BEFA1D476489F308CD4CFA6E2");
    vector("IEEE 1619 vector 4 prefix, 32-byte data",
           "2718281828459045235360287471352631415926535897932384626433832795",
           "00000000000000000000000000000000",
           "000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F",
           "27A7479BEFA1D476489F308CD4CFA6E2A96E4BBE3208FF25287DD3819616E89C");

    /* IEEE 1619-2007 Annex B vector 10: XTS-AES-256, 512-bit key. */
    vector("IEEE 1619 vector 10, 16-byte data",
           "2718281828459045235360287471352662497757247093699959574966967627"
           "3141592653589793238462643383279502884197169399375105820974944592",
           "FF000000000000000000000000000000", "000102030405060708090A0B0C0D0E0F",
           "1C3B3A102F770386E4836C99E370CF9B");
    vector("IEEE 1619 vector 10, 32-byte data",
           "2718281828459045235360287471352662497757247093699959574966967627"
           "3141592653589793238462643383279502884197169399375105820974944592",
           "FF000000000000000000000000000000",
           "000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F",
           "1C3B3A102F770386E4836C99E370CF9BEA00803F5E482357A4AE12D414A3E63B");

    /* IEEE P1619/D16 Annex B vectors 15-18: data units of 17 to 20 bytes,
     * the ciphertext stealing path. */
    vector("P1619/D16 vector 15 (17-byte data)",
           "FFFEFDFCFBFAF9F8F7F6F5F4F3F2F1F0BFBEBDBCBBBAB9B8B7B6B5B4B3B2B1B0",
           "9A785634120000000000000000000000", "000102030405060708090A0B0C0D0E0F10",
           "6C1625DB4671522D3D7599601DE7CA09ED");
    vector("P1619/D16 vector 16 (18-byte data)",
           "FFFEFDFCFBFAF9F8F7F6F5F4F3F2F1F0BFBEBDBCBBBAB9B8B7B6B5B4B3B2B1B0",
           "9A785634120000000000000000000000", "000102030405060708090A0B0C0D0E0F1011",
           "D069444B7A7E0CAB09E24447D24DEB1FEDBF");
    vector("P1619/D16 vector 17 (19-byte data)",
           "FFFEFDFCFBFAF9F8F7F6F5F4F3F2F1F0BFBEBDBCBBBAB9B8B7B6B5B4B3B2B1B0",
           "9A785634120000000000000000000000", "000102030405060708090A0B0C0D0E0F101112",
           "E5DF1351C0544BA1350B3363CD8EF4BEEDBF9D");
    vector("P1619/D16 vector 18 (20-byte data)",
           "FFFEFDFCFBFAF9F8F7F6F5F4F3F2F1F0BFBEBDBCBBBAB9B8B7B6B5B4B3B2B1B0",
           "9A785634120000000000000000000000", "000102030405060708090A0B0C0D0E0F10111213",
           "9D84C813F719AA2C7BE3F66171C7C5C2EDBF9DAC");

    /* Vector 4's data unit at eight blocks, one whole tweak batch; the first
     * two blocks are the standard's own prefix. */
    vector("IEEE 1619 vector 4 (128-byte unit, eight blocks)",
           "2718281828459045235360287471352631415926535897932384626433832795",
           "00000000000000000000000000000000",
           "000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F"
           "202122232425262728292A2B2C2D2E2F303132333435363738393A3B3C3D3E3F"
           "404142434445464748494A4B4C4D4E4F505152535455565758595A5B5C5D5E5F"
           "606162636465666768696A6B6C6D6E6F707172737475767778797A7B7C7D7E7F",
           "27A7479BEFA1D476489F308CD4CFA6E2A96E4BBE3208FF25287DD3819616E89C"
           "C78CF7F5E543445F8333D8FA7F56000005279FA5D8B5E4AD40E736DDB4D35412"
           "328063FD2AAB53E5EA1E0A9F332500A5DF9487D07A5C92CC512C8866C7E860CE"
           "93FDF166A24912B422976146AE20CE846BB7DC9BA94A767AAEF20C0D61AD0265");

    /* Block boundaries and longer stealing cases, for both a 128-bit and a
     * 256-bit data key: 0, 1 and 15 are rejected, 16 has no tail, 17 and 31
     * steal against one block, 33 and 48 against two or three, and 128, 136,
     * 144 and 256 cross the eight-block tweak batch. */
    short_unit(0);
    short_unit(1);
    short_unit(15);
    for (size_t key_len = 16; key_len <= 32; key_len += 16) {
        static const size_t lengths[] = {16, 17, 31, 32, 33, 47, 48, 64, 128, 136, 144, 256};
        for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
            roundtrip(key_len, lengths[i], 0);
            roundtrip(key_len, lengths[i], 1);
        }
    }
    roundtrip(24, 17, 0);
    roundtrip(24, 48, 0);

    /* XTS takes two equal data keys of 16 or 32 bytes; anything else is a
     * programming error, not a different cipher. */
    {
        const struct ccmode_xts *enc = ccaes_xts_encrypt_mode();
        unsigned char key[64] = {0};

        ccxts_ctx_decl(ccxts_ctx_size(enc), ctx);
        key[0] = 1;
        result(ccxts_init(enc, ctx, 8, key, key + 8) != 0, "key size 8 rejected");
        result(ccxts_init(enc, ctx, 20, key, key + 20) != 0, "key size 20 rejected");
        result(ccxts_init(enc, ctx, 0, key, key) != 0, "key size 0 rejected");
    }

    printf("libcc_kext_xts: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
