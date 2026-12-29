/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-GCM against the NIST SP 800-38D example vectors (the same cases appear
 * in the GCM specification's Appendix B): a 96-bit IV, a non-96-bit IV that
 * goes through the GHASH-derived J0, empty plaintext, empty AAD, partial AAD
 * and multi-block data. Encryption and decryption are both checked, streaming
 * calls are checked against one-shot, and tag verification must reject a
 * flipped tag bit and a flipped ciphertext bit.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccgcm.h>

#include <stdint.h>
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

static void expect(const char *what, const char *want, const unsigned char *got, size_t len)
{
    char text[2 * 128 + 1];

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

static unsigned char nibble(char c)
{
    return (c <= '9') ? (unsigned char)(c - '0') : (unsigned char)(c - 'a' + 10);
}

static size_t unhex(const char *text, unsigned char *out)
{
    size_t len = strlen(text) / 2;

    for (size_t i = 0; i < len; i++) {
        out[i] = (unsigned char)(nibble(text[2 * i]) << 4 | nibble(text[2 * i + 1]));
    }
    return len;
}

#define MAXBYTES 128
#define NO_FLIP SIZE_MAX

/*
 * Encrypt and decrypt one vector with ccgcm_one_shot. `pt` and `ct` are hex,
 * so their lengths tell the two directions apart; the tag is checked both
 * ways. Four checks per case.
 */
static void test_case(const char *name, const char *key_hex, const char *iv_hex,
                      const char *aad_hex, const char *pt_hex, const char *ct_hex,
                      const char *tag_hex)
{
    const struct ccmode_gcm *enc = ccaes_gcm_encrypt_mode();
    const struct ccmode_gcm *dec = ccaes_gcm_decrypt_mode();
    unsigned char key[MAXBYTES], iv[MAXBYTES], aad[MAXBYTES];
    unsigned char pt[MAXBYTES], ct[MAXBYTES];
    unsigned char out[MAXBYTES];
    unsigned char got_tag[CCGCM_TAG_SIZE];
    size_t key_len = unhex(key_hex, key);
    size_t iv_len = unhex(iv_hex, iv);
    size_t aad_len = unhex(aad_hex, aad);
    size_t pt_len = unhex(pt_hex, pt);
    size_t ct_len = unhex(ct_hex, ct);
    char what[96];

    snprintf(what, sizeof(what), "%s: encrypt", name);
    expect_true(what, ccgcm_one_shot(enc, key, key_len, iv, iv_len, aad, aad_len, pt, pt_len, out,
                                     got_tag, CCGCM_TAG_SIZE) == 0);
    expect(what, ct_hex, out, ct_len);

    snprintf(what, sizeof(what), "%s: encrypt tag", name);
    expect(what, tag_hex, got_tag, CCGCM_TAG_SIZE);

    snprintf(what, sizeof(what), "%s: decrypt", name);
    expect_true(what, ccgcm_one_shot(dec, key, key_len, iv, iv_len, aad, aad_len, ct, ct_len, out,
                                     got_tag, CCGCM_TAG_SIZE) == 0);
    expect(what, pt_hex, out, pt_len);

    snprintf(what, sizeof(what), "%s: decrypt tag", name);
    expect(what, tag_hex, got_tag, CCGCM_TAG_SIZE);
}

/* Test case 3's 96-bit IV, multi-block plaintext and empty AAD. */
static const char tc3_key[] = "feffe9928665731c6d6a8f9467308308";
static const char tc3_iv[] = "cafebabefacedbaddecaf888";
static const char tc3_pt[] = "d9313225f88406e5a55909c5aff5269a"
                             "86a7a9531534f7da2e4c303d8a318a72"
                             "1c3c0c95956809532fcf0e2449a6b525"
                             "b16aedf5aa0de657ba637b391aafd255";
static const char tc3_ct[] = "42831ec2217774244b7221b784d0d49c"
                             "e3aa212f2c02a4e035c17e2329aca12e"
                             "21d514b25466931c7d8f6a5aac84aa05"
                             "1ba30b396a0aac973d58e091473f5985";
static const char tc3_tag[] = "4d5c2af327cd64a62cf35abd2ba6fab4";
static const char tc4_tag[] = "5bc94fbc3221a5db94fae95ae7121a47";

/* The same data driven through streaming calls in awkward pieces. */
static void test_streaming(void)
{
    const struct ccmode_gcm *enc = ccaes_gcm_encrypt_mode();
    static const size_t aad_chunks[] = {7, 13};
    static const size_t pt_chunks[] = {5, 1, 16, 7, 13, 18};
    unsigned char key[MAXBYTES], iv[MAXBYTES], aad[MAXBYTES], pt[MAXBYTES];
    unsigned char out[MAXBYTES];
    unsigned char tag[CCGCM_TAG_SIZE];
    size_t key_len = unhex(tc3_key, key);
    size_t iv_len = unhex(tc3_iv, iv);
    size_t aad_len = unhex("feedfacedeadbeeffeedfacedeadbeefabaddad2", aad);
    size_t pt_len = 60; /* test case 4's plaintext */
    size_t got = 0;
    size_t off = 0;
    int ok = 1;
    const char *tc4_ct = "42831ec2217774244b7221b784d0d49c"
                         "e3aa212f2c02a4e035c17e2329aca12e"
                         "21d514b25466931c7d8f6a5aac84aa05"
                         "1ba30b396a0aac973d58e091";

    ccgcm_ctx_decl(enc, ctx);

    ok &= ccgcm_init(enc, ctx, key_len, key) == 0;
    ok &= ccgcm_set_iv(enc, ctx, iv_len, iv) == 0;
    for (size_t i = 0; i < sizeof(aad_chunks) / sizeof(aad_chunks[0]); i++) {
        ok &= ccgcm_aad(enc, ctx, aad_chunks[i], aad + off) == 0;
        off += aad_chunks[i];
    }
    if (off != aad_len) {
        ok = 0;
    }

    /* Test case 4's plaintext is the first 60 bytes of test case 3's. */
    unhex(tc3_pt, pt);
    off = 0;
    for (size_t i = 0; i < sizeof(pt_chunks) / sizeof(pt_chunks[0]); i++) {
        ok &= ccgcm_update(enc, ctx, pt_chunks[i], pt + off, out + got) == 0;
        off += pt_chunks[i];
        got += pt_chunks[i];
    }
    if (off != pt_len) {
        ok = 0;
    }
    ok &= ccgcm_finalize(enc, ctx, CCGCM_TAG_SIZE, tag) == 0;
    expect_true("streaming: calls succeeded", ok);
    expect("streaming: ciphertext", tc4_ct, out, got);
    expect("streaming: tag", tc4_tag, tag, CCGCM_TAG_SIZE);
}

/* Truncated tags are a prefix of the full tag (SP 800-38D allows 96..128 bits). */
static void test_truncated_tag(void)
{
    const struct ccmode_gcm *enc = ccaes_gcm_encrypt_mode();
    unsigned char key[MAXBYTES], iv[MAXBYTES], pt[MAXBYTES], out[MAXBYTES], tag[CCGCM_TAG_SIZE];
    size_t key_len = unhex(tc3_key, key);
    size_t iv_len = unhex(tc3_iv, iv);
    size_t pt_len = unhex(tc3_pt, pt);

    expect_true("truncated: encrypt", ccgcm_one_shot(enc, key, key_len, iv, iv_len, NULL, 0, pt,
                                                     pt_len, out, tag, 12) == 0);
    expect("truncated: 96-bit tag", "4d5c2af327cd64a62cf35abd", tag, 12);
}

/* Decrypts test case 4 with one bit changed in the text or in the received tag. */
static int decrypt_tc4(size_t text_flip, size_t tag_flip, size_t tag_len, unsigned char *plain,
                       unsigned char *tag)
{
    unsigned char key[MAXBYTES], iv[MAXBYTES], aad[MAXBYTES], ct[MAXBYTES];
    size_t key_len = unhex("feffe9928665731c6d6a8f9467308308", key);
    size_t iv_len = unhex("cafebabefacedbaddecaf888", iv);
    size_t aad_len = unhex("feedfacedeadbeeffeedfacedeadbeefabaddad2", aad);
    size_t ct_len = unhex("42831ec2217774244b7221b784d0d49c"
                          "e3aa212f2c02a4e035c17e2329aca12e"
                          "21d514b25466931c7d8f6a5aac84aa05"
                          "1ba30b396a0aac973d58e091",
                          ct);

    unhex(tc4_tag, tag);
    if (text_flip != NO_FLIP) {
        ct[text_flip / 8] ^= (unsigned char)(1u << text_flip % 8);
    }
    if (tag_flip != NO_FLIP) {
        tag[tag_flip / 8] ^= (unsigned char)(1u << tag_flip % 8);
    }
    return ccgcm_one_shot(ccaes_gcm_decrypt_mode(), key, key_len, iv, iv_len, aad, aad_len, ct,
                          ct_len, plain, tag, tag_len);
}

/* The decryption mode compares the received tag itself: ESP looks at nothing but
 * the return value. */
static void test_tag_rejection(void)
{
    unsigned char tag[CCGCM_TAG_SIZE], plain[MAXBYTES];
    int refused = 1;

    expect_true("reject: genuine tag accepted",
                decrypt_tc4(NO_FLIP, NO_FLIP, CCGCM_TAG_SIZE, plain, tag) == 0);
    for (size_t bit = 0; bit < 8 * CCGCM_TAG_SIZE; bit++) {
        refused &= decrypt_tc4(NO_FLIP, bit, CCGCM_TAG_SIZE, plain, tag) ==
                   CCMODE_INTEGRITY_FAILURE;
    }
    expect_true("reject: each flipped tag bit refused", refused);
    expect("reject: the computed tag is written", tc4_tag, tag, CCGCM_TAG_SIZE);
    refused = 1;
    for (size_t bit = 0; bit < 8 * 60; bit++) {
        refused &= decrypt_tc4(bit, NO_FLIP, CCGCM_TAG_SIZE, plain, tag) ==
                   CCMODE_INTEGRITY_FAILURE;
    }
    expect_true("reject: each flipped ciphertext bit refused", refused);
}

/* A shorter tag is compared over its own length: all of it, and nothing after it. */
static void test_truncated_tag_rejection(void)
{
    unsigned char tag[CCGCM_TAG_SIZE], plain[MAXBYTES];

    expect_true("truncated: genuine 96-bit tag accepted",
                decrypt_tc4(NO_FLIP, NO_FLIP, 12, plain, tag) == 0);
    expect_true("truncated: a change after the tag is not seen",
                decrypt_tc4(NO_FLIP, 8 * 12, 12, plain, tag) == 0);
    tag[12] ^= 1;
    expect("truncated: nothing is written after the tag", tc4_tag, tag, CCGCM_TAG_SIZE);
    expect_true("truncated: flipped last bit refused",
                decrypt_tc4(NO_FLIP, 8 * 12 - 1, 12, plain, tag) == CCMODE_INTEGRITY_FAILURE);
    expect_true("truncated: flipped ciphertext bit refused",
                decrypt_tc4(0, NO_FLIP, 12, plain, tag) == CCMODE_INTEGRITY_FAILURE);
    expect_true("truncated: an empty tag refused", decrypt_tc4(0, NO_FLIP, 0, plain, tag) == -1);
}

/* Decryption through streaming calls: the partial keystream block left by one
 * call has to be consumed by the next, and the GHASH must see the ciphertext
 * as it arrives. Test case 4 again, in pieces that straddle block edges. */
static void test_streaming_decrypt(void)
{
    const struct ccmode_gcm *dec = ccaes_gcm_decrypt_mode();
    static const size_t chunks[] = {3, 13, 7, 37};
    unsigned char key[MAXBYTES], iv[MAXBYTES], aad[MAXBYTES], ct[MAXBYTES];
    unsigned char pt[MAXBYTES], out[MAXBYTES];
    unsigned char tag[CCGCM_TAG_SIZE];
    size_t key_len = unhex("feffe9928665731c6d6a8f9467308308", key);
    size_t iv_len = unhex("cafebabefacedbaddecaf888", iv);
    size_t aad_len = unhex("feedfacedeadbeeffeedfacedeadbeefabaddad2", aad);
    const char *tc4_ct = "42831ec2217774244b7221b784d0d49c"
                         "e3aa212f2c02a4e035c17e2329aca12e"
                         "21d514b25466931c7d8f6a5aac84aa05"
                         "1ba30b396a0aac973d58e091";
    size_t ct_len = unhex(tc4_ct, ct);
    size_t got = 0;
    int ok = 1;

    ccgcm_ctx_decl(dec, ctx);
    unhex(tc3_pt, pt);
    unhex(tc4_tag, tag);

    ok &= ccgcm_init(dec, ctx, key_len, key) == 0;
    ok &= ccgcm_set_iv(dec, ctx, iv_len, iv) == 0;
    ok &= ccgcm_aad(dec, ctx, aad_len, aad) == 0;
    for (size_t i = 0; i < sizeof(chunks) / sizeof(chunks[0]); i++) {
        ok &= ccgcm_update(dec, ctx, chunks[i], ct + got, out + got) == 0;
        got += chunks[i];
    }
    ok &= ccgcm_finalize(dec, ctx, CCGCM_TAG_SIZE, tag) == 0;
    expect_true("decrypt stream: calls succeeded", ok);
    expect("decrypt stream: plaintext",
           "d9313225f88406e5a55909c5aff5269a"
           "86a7a9531534f7da2e4c303d8a318a72"
           "1c3c0c95956809532fcf0e2449a6b525"
           "b16aedf5aa0de657ba637b39",
           out, 60);
    expect("decrypt stream: tag", tc4_tag, tag, CCGCM_TAG_SIZE);
    expect_true("decrypt stream: length", got == ct_len);
}

/* A chunking that leaves a partly used keystream block and a partly filled
 * GHASH buffer across several calls must still produce the one-shot answer. */
static void test_streaming_chunk_edges(void)
{
    const struct ccmode_gcm *enc = ccaes_gcm_encrypt_mode();
    static const size_t chunks[] = {16, 4, 12, 7, 21};
    unsigned char key[MAXBYTES], iv[MAXBYTES], aad[MAXBYTES], pt[MAXBYTES], out[MAXBYTES];
    unsigned char tag[CCGCM_TAG_SIZE];
    size_t key_len = unhex(tc3_key, key);
    size_t iv_len = unhex(tc3_iv, iv);
    size_t aad_len = unhex("feedfacedeadbeeffeedfacedeadbeefabaddad2", aad);
    size_t pt_len = unhex("d9313225f88406e5a55909c5aff5269a"
                          "86a7a9531534f7da2e4c303d8a318a72"
                          "1c3c0c95956809532fcf0e2449a6b525"
                          "b16aedf5aa0de657ba637b39",
                          pt);
    size_t got = 0;
    int ok = 1;

    ccgcm_ctx_decl(enc, ctx);
    ok &= ccgcm_init(enc, ctx, key_len, key) == 0;
    ok &= ccgcm_set_iv(enc, ctx, iv_len, iv) == 0;
    ok &= ccgcm_aad(enc, ctx, aad_len, aad) == 0;
    for (size_t i = 0; i < sizeof(chunks) / sizeof(chunks[0]); i++) {
        ok &= ccgcm_update(enc, ctx, chunks[i], pt + got, out + got) == 0;
        got += chunks[i];
    }
    ok &= ccgcm_finalize(enc, ctx, CCGCM_TAG_SIZE, tag) == 0;
    expect_true("chunk edges: calls succeeded", ok);
    expect_true("chunk edges: length", got == pt_len);
    expect("chunk edges: ciphertext",
           "42831ec2217774244b7221b784d0d49c"
           "e3aa212f2c02a4e035c17e2329aca12e"
           "21d514b25466931c7d8f6a5aac84aa05"
           "1ba30b396a0aac973d58e091",
           out, 60);
    expect("chunk edges: tag", "5bc94fbc3221a5db94fae95ae7121a47", tag, CCGCM_TAG_SIZE);
}

/*
 * A 16-byte AAD and 65 blocks of zero text under a 96-bit IV: long enough to
 * fill the eight-counter batch and to clamp it at GCM_BATCH. The first eight
 * blocks are pinned to an independently computed keystream; the rest are
 * checked by decrypting one-shot and in pieces, which also pins the tag to
 * the value both call patterns agree on.
 */
static void test_long_message(void)
{
    const struct ccmode_gcm *enc = ccaes_gcm_encrypt_mode();
    const struct ccmode_gcm *dec = ccaes_gcm_decrypt_mode();
    static unsigned char key[16], iv[12], aad[16], in[1040], out[1040], back[1040];
    unsigned char tag[CCGCM_TAG_SIZE], tag2[CCGCM_TAG_SIZE];

    for (size_t i = 0; i < sizeof(key); i++) {
        key[i] = (unsigned char)i;
    }
    for (size_t i = 0; i < sizeof(iv); i++) {
        iv[i] = (unsigned char)i;
    }
    for (size_t i = 0; i < sizeof(aad); i++) {
        aad[i] = (unsigned char)i;
    }
    memset(in, 0, sizeof(in));

    expect_true("long: encrypt", ccgcm_one_shot(enc, key, 16, iv, 12, aad, 16, in, sizeof(in), out,
                                                tag, CCGCM_TAG_SIZE) == 0);
    expect("long: first eight ciphertext blocks",
           "936ca7ce661bf7544bd2618a36a37008b3261ae653edfdf6e621f12d1444a26c"
           "85a4dbf7f480b7e340f409e7c089d792cc9f14f00487367b2e4e72d2aa4c16e4"
           "9a0ef54e5f4cca1e2330715f7c3a085b68ac856b099c9dc2f6fdc7d7bc498a08"
           "60254b14160bdf74a05f7edff3e9d61bdbd3bbe0a34d0af925bc9e72cceafc79",
           out, 128);
    /* Past the first 128 bytes every batch has to move the counter block on:
     * a batch that restarts at 1 repeats the keystream every 128 bytes and
     * still round-trips, so only outside values catch it. Pinned against
     * OpenSSL 3.x AES-128-GCM for the same key, IV, AAD and plaintext. */
    expect("long: ninth to sixteenth ciphertext blocks",
           "6eb480c3bf572298f4a884555f69276e93ad73329a94e9c62cbe92b855953c32"
           "97e678db6a650fca9dfe32298fa9f601d561470d1f0963b34a0ff0e2bc05f593"
           "0851ac0ed1a142718cd6a3b8117356f23c96a1f79b8474d894de90a161b6c049"
           "a2c647a9c840d0cc6befa6d148e7c0e60f4ac609c239d0c3cf9b358da789c2d4",
           out + 128, 128);
    expect("long: final ciphertext block", "441636b96cef80f766ebdb70094fbb6f", out + 1024, 16);
    expect("long: tag over the whole message", "a9f34cb15480c0d271e9321f70f675fe", tag,
           CCGCM_TAG_SIZE);

    memcpy(tag2, tag, sizeof(tag2));
    expect_true("long: one-shot decrypt",
                ccgcm_one_shot(dec, key, 16, iv, 12, aad, 16, out, sizeof(out), back, tag2,
                               CCGCM_TAG_SIZE) == 0);
    expect_true("long: round trip", memcmp(back, in, sizeof(in)) == 0);
    expect_true("long: one-shot tags agree", memcmp(tag, tag2, CCGCM_TAG_SIZE) == 0);

    ccgcm_ctx_decl(dec, ctx);
    expect_true("long: init", ccgcm_init(dec, ctx, 16, key) == 0);
    expect_true("long: set_iv", ccgcm_set_iv(dec, ctx, 12, iv) == 0);
    expect_true("long: aad", ccgcm_aad(dec, ctx, 16, aad) == 0);
    expect_true("long: decrypt batch", ccgcm_update(dec, ctx, 1024, out, back) == 0);
    expect_true("long: decrypt tail", ccgcm_update(dec, ctx, 16, out + 1024, back + 1024) == 0);
    expect_true("long: streaming plaintext", memcmp(back, in, sizeof(in)) == 0);
    expect_true("long: finalize", ccgcm_finalize(dec, ctx, CCGCM_TAG_SIZE, tag2) == 0);
    expect_true("long: streaming tag agrees", memcmp(tag, tag2, CCGCM_TAG_SIZE) == 0);
}

/* reset needs a key; a context that was never keyed must be refused. */
static void test_reset_without_key(void)
{
    const struct ccmode_gcm *enc = ccaes_gcm_encrypt_mode();

    ccgcm_ctx_decl(enc, ctx);
    memset(ctx, 0, ccgcm_ctx_size(enc));
    expect_true("reset: rejects an unkeyed context", ccgcm_reset(enc, ctx) != 0);
}

static void test_text_limit(void)
{
    const struct ccmode_gcm *enc = ccaes_gcm_encrypt_mode();
    static const unsigned char key[16], iv[12];
    unsigned char in[32] = {0}, out[32];
    const uint64_t limit = (1ULL << 36) - 32;

    ccgcm_ctx_decl(enc, ctx);
    expect_true("limit: init", ccgcm_init(enc, ctx, sizeof(key), key) == 0);
    expect_true("limit: set_iv", ccgcm_set_iv(enc, ctx, sizeof(iv), iv) == 0);
    ((struct ccgcm_ctx *)ctx)->text_bits = (limit - 32) * 8;
    expect_true("limit: one byte too many is refused", ccgcm_update(enc, ctx, 33, in, out) != 0);
    expect_true("limit: the last 32 bytes are taken", ccgcm_update(enc, ctx, 32, in, out) == 0);
    expect_true("limit: nothing after them", ccgcm_update(enc, ctx, 1, in, out) != 0);
}

int main(void)
{
    /* SP 800-38D / GCM specification Appendix B test cases 1, 2, 3, 4, 5. */
    test_case("tc1 empty AAD and text", "00000000000000000000000000000000",
              "000000000000000000000000", "", "", "", "58e2fccefa7e3061367f1d57a4e7455a");
    test_case("tc2 one block", "00000000000000000000000000000000", "000000000000000000000000", "",
              "00000000000000000000000000000000", "0388dace60b6a392f328c2b971b2fe78",
              "ab6e47d42cec13bdf53a67b21257bddf");
    test_case("tc3 multi-block", tc3_key, tc3_iv, "", tc3_pt, tc3_ct, tc3_tag);
    test_case("tc4 partial AAD", "feffe9928665731c6d6a8f9467308308", "cafebabefacedbaddecaf888",
              "feedfacedeadbeeffeedfacedeadbeefabaddad2",
              "d9313225f88406e5a55909c5aff5269a"
              "86a7a9531534f7da2e4c303d8a318a72"
              "1c3c0c95956809532fcf0e2449a6b525"
              "b16aedf5aa0de657ba637b39",
              "42831ec2217774244b7221b784d0d49c"
              "e3aa212f2c02a4e035c17e2329aca12e"
              "21d514b25466931c7d8f6a5aac84aa05"
              "1ba30b396a0aac973d58e091",
              "5bc94fbc3221a5db94fae95ae7121a47");
    /* 64-bit IV: J0 comes from GHASH, not the 96-bit shortcut. */
    test_case("tc5 non-96-bit IV", "feffe9928665731c6d6a8f9467308308", "cafebabefacedbad",
              "feedfacedeadbeeffeedfacedeadbeefabaddad2",
              "d9313225f88406e5a55909c5aff5269a"
              "86a7a9531534f7da2e4c303d8a318a72"
              "1c3c0c95956809532fcf0e2449a6b525"
              "b16aedf5aa0de657ba637b39",
              "61353b4c2806934a777ff51fa22a4755"
              "699b2a714fcdc6f83766e5f97b6c7423"
              "73806900e49f24b22b097544d4896b42"
              "4989b5e1ebac0f07c23f4598",
              "3612d2e79e3b0785561be14aaca2fccb");

    test_streaming();
    test_streaming_decrypt();
    test_streaming_chunk_edges();
    test_truncated_tag();
    test_tag_rejection();
    test_truncated_tag_rejection();
    test_long_message();
    test_reset_without_key();
    test_text_limit();

    if (passed + failed != 75) {
        fprintf(stderr, "  expected 75 checks, ran %d\n", passed + failed);
        failed++;
    }
    printf("libcc_kext_gcm: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
