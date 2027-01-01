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
#include <corecrypto/ccaes.h>
#include <corecrypto/ccgcm.h>

#include <stdio.h>
#include <string.h>

#include "../../../Kernel/libcc_kext/src/cpu/cc_cpu.h"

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

static int is_zero(const unsigned char *p, size_t len)
{
    unsigned char any = 0;

    for (size_t i = 0; i < len; i++) {
        any |= p[i];
    }
    return any == 0;
}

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
    expect_true(what, ccgcm_one_shot(enc, key_len, key, iv_len, iv, aad_len, aad, pt_len, pt, out,
                                     CCGCM_TAG_SIZE, got_tag) == 0);
    expect(what, ct_hex, out, ct_len);

    snprintf(what, sizeof(what), "%s: encrypt tag", name);
    expect(what, tag_hex, got_tag, CCGCM_TAG_SIZE);

    snprintf(what, sizeof(what), "%s: decrypt", name);
    unhex(tag_hex, got_tag);
    expect_true(what, ccgcm_one_shot(dec, key_len, key, iv_len, iv, aad_len, aad, ct_len, ct, out,
                                     CCGCM_TAG_SIZE, got_tag) == 0);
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
    const char *tc4_tag = "5bc94fbc3221a5db94fae95ae7121a47";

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

    expect_true("truncated: encrypt", ccgcm_one_shot(enc, key_len, key, iv_len, iv, 0, NULL, pt_len,
                                                     pt, out, 12, tag) == 0);
    expect("truncated: 96-bit tag", "4d5c2af327cd64a62cf35abd", tag, 12);
}

/* The mode compares the received tag itself, gives the computed one back in its
 * place, and leaves no plaintext behind when they differ. */
static void test_tag_rejection(void)
{
    const struct ccmode_gcm *dec = ccaes_gcm_decrypt_mode();
    unsigned char key[MAXBYTES], iv[MAXBYTES], aad[MAXBYTES], ct[MAXBYTES];
    unsigned char want_tag[MAXBYTES], got_tag[CCGCM_TAG_SIZE], plain[MAXBYTES];
    size_t key_len = unhex("feffe9928665731c6d6a8f9467308308", key);
    size_t iv_len = unhex("cafebabefacedbaddecaf888", iv);
    size_t aad_len = unhex("feedfacedeadbeeffeedfacedeadbeefabaddad2", aad);
    size_t ct_len = unhex("42831ec2217774244b7221b784d0d49c"
                          "e3aa212f2c02a4e035c17e2329aca12e"
                          "21d514b25466931c7d8f6a5aac84aa05"
                          "1ba30b396a0aac973d58e091",
                          ct);
    int ok;

    unhex("5bc94fbc3221a5db94fae95ae7121a47", want_tag);

    memcpy(got_tag, want_tag, sizeof(got_tag));
    ok = ccgcm_one_shot(dec, key_len, key, iv_len, iv, aad_len, aad, ct_len, ct, plain,
                        CCGCM_TAG_SIZE, got_tag);
    expect_true("reject: genuine tag accepted", ok == 0);

    memset(plain, 0x5a, sizeof(plain));
    memcpy(got_tag, want_tag, sizeof(got_tag));
    got_tag[0] ^= 0x01;
    ok = ccgcm_one_shot(dec, key_len, key, iv_len, iv, aad_len, aad, ct_len, ct, plain,
                        CCGCM_TAG_SIZE, got_tag);
    expect_true("reject: flipped tag bit refused", ok == CCMODE_INTEGRITY_FAILURE);
    expect_true("reject: no plaintext after a flipped tag bit", is_zero(plain, ct_len));

    memset(plain, 0x5a, sizeof(plain));
    memcpy(got_tag, want_tag, sizeof(got_tag));
    ct[0] ^= 0x01;
    ok = ccgcm_one_shot(dec, key_len, key, iv_len, iv, aad_len, aad, ct_len, ct, plain,
                        CCGCM_TAG_SIZE, got_tag);
    expect_true("reject: flipped ciphertext bit refused", ok == CCMODE_INTEGRITY_FAILURE);
    expect_true("reject: no plaintext after a flipped ciphertext bit", is_zero(plain, ct_len));
    expect_true("reject: the caller's tag is not the genuine one",
                cc_cmp_safe(CCGCM_TAG_SIZE, got_tag, want_tag) == 0);
}

/* Decryption compares no tag shorter than 64 bits, right or wrong, through
 * either entry, and decrypts nothing for one; from 64 bits on the prefix
 * of the genuine tag is accepted. */
static void test_short_tag(void)
{
    const struct ccmode_gcm *enc = ccaes_gcm_encrypt_mode();
    const struct ccmode_gcm *dec = ccaes_gcm_decrypt_mode();
    unsigned char key[MAXBYTES], iv[MAXBYTES], pt[MAXBYTES], ct[MAXBYTES], plain[MAXBYTES];
    unsigned char want_tag[CCGCM_TAG_SIZE], got_tag[CCGCM_TAG_SIZE];
    size_t key_len = unhex(tc3_key, key);
    size_t iv_len = unhex(tc3_iv, iv);
    size_t pt_len = unhex(tc3_pt, pt);
    int refused = 1, silent = 1, stream_refused = 1, accepted = 1, handed = 1;

    expect_true("short tag: encrypt", ccgcm_one_shot(enc, key_len, key, iv_len, iv, 0, NULL, pt_len,
                                                     pt, ct, CCGCM_TAG_SIZE, want_tag) == 0);
    for (size_t tag_len = 1; tag_len <= CCGCM_TAG_SIZE; tag_len++) {
        ccgcm_ctx_decl(ccgcm_context_size(dec), ctx);
        int one_shot, stream;

        memset(plain, 0x5a, sizeof(plain));
        memcpy(got_tag, want_tag, sizeof(got_tag));
        one_shot = ccgcm_one_shot(dec, key_len, key, iv_len, iv, 0, NULL, pt_len, ct, plain,
                                  tag_len, got_tag);
        memcpy(got_tag, want_tag, sizeof(got_tag));
        stream = ccgcm_init(dec, ctx, key_len, key);
        stream |= ccgcm_set_iv(dec, ctx, iv_len, iv);
        stream |= ccgcm_update(dec, ctx, pt_len, ct, pt);
        expect_true("short tag: the stream up to the tag", stream == 0);
        stream = ccgcm_finalize(dec, ctx, tag_len, got_tag);
        if (tag_len < 8) {
            refused &= one_shot == CCERR_PARAMETER;
            for (size_t i = 0; i < pt_len; i++) {
                silent &= plain[i] == 0x5a;
            }
            stream_refused &= stream == CCERR_PARAMETER;
            handed &= memcmp(got_tag, want_tag, tag_len) == 0;
            /* A wrong tag of that length gets the same answer, and the right tag. */
            memset(got_tag, 0xee, sizeof(got_tag));
            stream = ccgcm_init(dec, ctx, key_len, key);
            stream |= ccgcm_set_iv(dec, ctx, iv_len, iv);
            stream |= ccgcm_update(dec, ctx, pt_len, ct, pt);
            stream_refused &= stream == 0;
            stream_refused &= ccgcm_finalize(dec, ctx, tag_len, got_tag) == CCERR_PARAMETER;
            handed &= memcmp(got_tag, want_tag, tag_len) == 0;
        }
        else {
            accepted &= one_shot == 0 && stream == 0;
        }
    }
    expect_true("short tag: one call refuses a tag under 64 bits", refused);
    expect_true("short tag: and writes no plaintext", silent);
    expect_true("short tag: the stream refuses a tag under 64 bits", stream_refused);
    expect_true("short tag: and still hands over the computed tag", handed);
    expect_true("short tag: 64 bits and more are compared", accepted);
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

    ok &= ccgcm_init(dec, ctx, key_len, key) == 0;
    ok &= ccgcm_set_iv(dec, ctx, iv_len, iv) == 0;
    ok &= ccgcm_aad(dec, ctx, aad_len, aad) == 0;
    for (size_t i = 0; i < sizeof(chunks) / sizeof(chunks[0]); i++) {
        ok &= ccgcm_update(dec, ctx, chunks[i], ct + got, out + got) == 0;
        got += chunks[i];
    }
    unhex("5bc94fbc3221a5db94fae95ae7121a47", tag);
    ok &= ccgcm_finalize(dec, ctx, CCGCM_TAG_SIZE, tag) == 0;
    expect_true("decrypt stream: calls succeeded", ok);
    expect("decrypt stream: plaintext",
           "d9313225f88406e5a55909c5aff5269a"
           "86a7a9531534f7da2e4c303d8a318a72"
           "1c3c0c95956809532fcf0e2449a6b525"
           "b16aedf5aa0de657ba637b39",
           out, 60);
    expect("decrypt stream: tag", "5bc94fbc3221a5db94fae95ae7121a47", tag, CCGCM_TAG_SIZE);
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

    expect_true("long: encrypt", ccgcm_one_shot(enc, 16, key, 12, iv, 16, aad, sizeof(in), in, out,
                                                CCGCM_TAG_SIZE, tag) == 0);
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
    expect_true("long: one-shot decrypt", ccgcm_one_shot(dec, 16, key, 12, iv, 16, aad, sizeof(out),
                                                         out, back, CCGCM_TAG_SIZE, tag2) == 0);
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

/*
 * The fused AES-NI GCM kernel (src/arch/x86_64/gcm_ni.c) called by name, so
 * whatever backend the dispatch picks, the kernel itself is held to the
 * standard on any host with AES-NI, PCLMULQDQ and SSSE3. The oracle is built
 * from SP 800-38D directly: counter blocks encrypted one at a time with the
 * portable AES, and GHASH (Algorithm 1) in plain C.
 */
#if defined(__x86_64__) || defined(__i386__)
int ccaes_ni_gcm_blocks(const struct ccaes_key *key, const uint64_t h[2], uint64_t y[2],
                        unsigned char *counter, size_t nblocks, const void *in, void *out,
                        int decrypt, unsigned char *keystream) __attribute__((weak));

#define GNI_MAX_BLOCKS 40
#define GNI_CHECKS 39
static int gcm_ni_checks;
static uint32_t gni_rng = 0x2545f491u;

static unsigned char gni_byte(void)
{
    gni_rng ^= gni_rng << 13;
    gni_rng ^= gni_rng >> 17;
    gni_rng ^= gni_rng << 5;
    return (unsigned char)(gni_rng >> 24);
}

static uint64_t gni_be64(const unsigned char *p)
{
    uint64_t v = 0;

    for (size_t i = 0; i < 8; i++) {
        v = (v << 8) | (uint64_t)p[i];
    }
    return v;
}

static void gni_counter(unsigned char blk[16], const unsigned char base[16], uint32_t c)
{
    memcpy(blk, base, 16);
    blk[12] = (unsigned char)(c >> 24);
    blk[13] = (unsigned char)(c >> 16);
    blk[14] = (unsigned char)(c >> 8);
    blk[15] = (unsigned char)c;
}

static uint32_t gni_counter_low(const unsigned char blk[16])
{
    return ((uint32_t)blk[12] << 24) | ((uint32_t)blk[13] << 16) | ((uint32_t)blk[14] << 8) |
           (uint32_t)blk[15];
}

static void gni_ghash_mul(const unsigned char x[16], const unsigned char h[16],
                          unsigned char out[16])
{
    unsigned char z[16] = {0};
    unsigned char v[16];
    memcpy(v, h, 16);
    for (int i = 0; i < 128; i++) {
        if (((x[i / 8] >> (7 - i % 8)) & 1) != 0) {
            for (size_t j = 0; j < 16; j++) {
                z[j] ^= v[j];
            }
        }
        unsigned char lsb = (unsigned char)(v[15] & 1);
        for (size_t j = 15; j > 0; j--) {
            v[j] = (unsigned char)((v[j] >> 1) | (unsigned char)(v[j - 1] << 7));
        }
        v[0] = (unsigned char)(v[0] >> 1);
        if (lsb != 0) {
            v[0] ^= 0xe1;
        }
    }
    memcpy(out, z, 16);
}

/* One direct call pattern: encrypt and decrypt nblocks whole blocks, with the
 * input and output either separate or the same buffer (`inplace`), at a byte
 * offset that breaks 16-byte alignment. Both directions must match the oracle
 * in the data, the GHASH state, the counter and the last keystream block. */
static void gni_call_case(const char *what, size_t key_len, size_t nblocks, size_t offset,
                          int inplace, uint32_t c)
{
    struct ccaes_key key;
    unsigned char raw[32], zero[16] = {0}, hblock[16], base[16], ybytes[16];
    unsigned char pt[GNI_MAX_BLOCKS * 16], ct[GNI_MAX_BLOCKS * 16], want_y[16];
    unsigned char ks[GNI_MAX_BLOCKS][16];
    unsigned char win[GNI_MAX_BLOCKS * 16 + 16], wout[GNI_MAX_BLOCKS * 16 + 16];
    unsigned char blk[16], got_ks[16], ctr[16];
    uint64_t hw[2], yw[2], wy[2];
    size_t len = nblocks * 16;
    int ok = 1;

    for (size_t i = 0; i < sizeof(raw); i++) {
        raw[i] = gni_byte();
    }
    ccaes_expand_key(&key, key_len, raw);
    ccaes_portable_impl()->encrypt_blocks(&key, 1, zero, hblock);
    hw[0] = gni_be64(hblock);
    hw[1] = gni_be64(hblock + 8);

    for (size_t i = 0; i < 16; i++) {
        base[i] = gni_byte();
        ybytes[i] = gni_byte();
    }
    for (size_t i = 0; i < len; i++) {
        pt[i] = gni_byte();
    }

    memcpy(want_y, ybytes, 16);
    for (size_t b = 0; b < nblocks; b++) {
        unsigned char x[16];

        gni_counter(blk, base, c + 1u + (uint32_t)b);
        ccaes_portable_impl()->encrypt_blocks(&key, 1, blk, ks[b]);
        for (size_t j = 0; j < 16; j++) {
            ct[b * 16 + j] = pt[b * 16 + j] ^ ks[b][j];
            x[j] = want_y[j] ^ ct[b * 16 + j];
        }
        gni_ghash_mul(x, hblock, want_y);
    }
    wy[0] = gni_be64(want_y);
    wy[1] = gni_be64(want_y + 8);

    for (int decrypt = 0; decrypt <= 1; decrypt++) {
        const unsigned char *in = decrypt != 0 ? ct : pt;
        unsigned char *dst;

        memcpy(win + offset, in, len);
        if (inplace != 0) {
            dst = win + offset;
        }
        else {
            for (size_t i = 0; i < sizeof(wout); i++) {
                wout[i] = 0xa5;
            }
            dst = wout + offset;
        }
        yw[0] = gni_be64(ybytes);
        yw[1] = gni_be64(ybytes + 8);
        gni_counter(ctr, base, c);
        for (size_t i = 0; i < sizeof(got_ks); i++) {
            got_ks[i] = 0x5a;
        }
        if (ccaes_ni_gcm_blocks(&key, hw, yw, ctr, nblocks, win + offset, dst, decrypt, got_ks) !=
            0) {
            ok = 0;
        }
        if (memcmp(dst, decrypt != 0 ? pt : ct, len) != 0) {
            ok = 0;
        }
        if (yw[0] != wy[0] || yw[1] != wy[1]) {
            ok = 0;
        }
        if (gni_counter_low(ctr) != c + (uint32_t)nblocks) {
            ok = 0;
        }
        if (memcmp(got_ks, ks[nblocks - 1], 16) != 0) {
            ok = 0;
        }
    }
    gcm_ni_checks++;
    expect_true(what, ok);
}

/* The kernel's two refusal conditions: fewer than eight blocks, and a run the
 * low 32-bit counter field cannot hold. Both must return -1 and touch nothing. */
static void gni_reject_cases(void)
{
    struct ccaes_key key;
    unsigned char raw[16], zero[16] = {0}, hblock[16], base[16];
    unsigned char ctr_low7[16], ctr_low7_want[16], ctr_over[16], ctr_over_want[16];
    unsigned char in[8 * 16], buf[8 * 16], out[8 * 16], ks[16], ks_want[16];
    uint64_t hw[2], yw[2], y0[2];
    int ok = 1;

    for (size_t i = 0; i < 16; i++) {
        raw[i] = gni_byte();
        base[i] = gni_byte();
    }
    for (size_t i = 0; i < sizeof(in); i++) {
        in[i] = gni_byte();
    }
    ccaes_expand_key(&key, 16, raw);
    ccaes_portable_impl()->encrypt_blocks(&key, 1, zero, hblock);
    hw[0] = gni_be64(hblock);
    hw[1] = gni_be64(hblock + 8);
    y0[0] = 0x0123456789abcdefULL;
    y0[1] = 0xfedcba9876543210ULL;
    gni_counter(ctr_low7_want, base, 0u);
    gni_counter(ctr_over_want, base, 0xffffffffu);
    for (size_t i = 0; i < sizeof(out); i++) {
        out[i] = 0x3c;
    }
    for (size_t i = 0; i < sizeof(ks); i++) {
        ks_want[i] = 0x5a;
    }

    memcpy(ctr_low7, ctr_low7_want, 16);
    memcpy(buf, in, sizeof(in));
    memcpy(yw, y0, sizeof(yw));
    memcpy(ks, ks_want, sizeof(ks));
    ok = ccaes_ni_gcm_blocks(&key, hw, yw, ctr_low7, 7, buf, out, 0, ks) == -1;
    ok &= memcmp(yw, y0, sizeof(yw)) == 0;
    ok &= memcmp(buf, in, sizeof(in)) == 0;
    ok &= memcmp(ctr_low7, ctr_low7_want, 16) == 0;
    ok &= memcmp(ks, ks_want, sizeof(ks)) == 0;
    for (size_t i = 0; i < sizeof(out); i++) {
        ok &= out[i] == 0x3c;
    }
    gcm_ni_checks++;
    expect_true("fused gcm kernel: fewer than 8 blocks refused", ok);

    memcpy(ctr_over, ctr_over_want, 16);
    memcpy(buf, in, sizeof(in));
    memcpy(yw, y0, sizeof(yw));
    ok = ccaes_ni_gcm_blocks(&key, hw, yw, ctr_over, 8, buf, out, 1, ks) == -1;
    ok &= memcmp(yw, y0, sizeof(yw)) == 0;
    ok &= memcmp(buf, in, sizeof(in)) == 0;
    ok &= memcmp(ctr_over, ctr_over_want, 16) == 0;
    gcm_ni_checks++;
    expect_true("fused gcm kernel: counter overflow refused", ok);
}

/* In-place decryption through the mode, at a length past the fused kernel's
 * threshold and not a multiple of eight blocks, and a tag that does not match. */
static void gni_mode_inplace(void)
{
    const struct ccmode_gcm *enc = ccaes_gcm_encrypt_mode();
    const struct ccmode_gcm *dec = ccaes_gcm_decrypt_mode();
    unsigned char key[32], iv[12], pt[23 * 16], ct[23 * 16], buf[23 * 16];
    unsigned char tag[CCGCM_TAG_SIZE], tag2[CCGCM_TAG_SIZE];
    size_t len = sizeof(pt);
    int ok;

    for (size_t i = 0; i < sizeof(key); i++) {
        key[i] = gni_byte();
    }
    for (size_t i = 0; i < sizeof(iv); i++) {
        iv[i] = gni_byte();
    }
    for (size_t i = 0; i < len; i++) {
        pt[i] = gni_byte();
    }
    ok = ccgcm_one_shot(enc, sizeof(key), key, sizeof(iv), iv, 0, NULL, len, pt, ct, CCGCM_TAG_SIZE,
                        tag) == 0;
    memcpy(buf, ct, len);
    memcpy(tag2, tag, sizeof(tag2));
    ok &= ccgcm_one_shot(dec, sizeof(key), key, sizeof(iv), iv, 0, NULL, len, buf, buf,
                         CCGCM_TAG_SIZE, tag2) == 0;
    ok &= memcmp(buf, pt, len) == 0;
    ok &= cc_cmp_safe(CCGCM_TAG_SIZE, tag, tag2) == 0;
    gcm_ni_checks++;
    expect_true("in-place decrypt, 23 blocks: plaintext and tag", ok);

    memcpy(buf, ct, len);
    tag2[0] ^= 0x01;
    ok = ccgcm_one_shot(dec, sizeof(key), key, sizeof(iv), iv, 0, NULL, len, buf, buf,
                        CCGCM_TAG_SIZE, tag2) == CCMODE_INTEGRITY_FAILURE;
    ok &= is_zero(buf, len);
    gcm_ni_checks++;
    expect_true("in-place decrypt, 23 blocks: wrong tag refused", ok);
}

static void test_gcm_ni_kernel(void)
{
    static const size_t blocks[] = {8, 9, 15, 16, 23, 24, 31, 39};
    char what[96];

    if (ccaes_ni_gcm_blocks == NULL || !cc_cpu_has(CC_CPU_AES) || !cc_cpu_has(CC_CPU_CLMUL) ||
        !cc_cpu_has(CC_CPU_SSSE3)) {
        printf("libcc_kext_gcm: no AES-NI, PCLMULQDQ or SSSE3, fused GCM kernel cases skipped\n");
        return;
    }
    for (size_t i = 0; i < sizeof(blocks) / sizeof(blocks[0]); i++) {
        size_t n = blocks[i];

        snprintf(what, sizeof(what), "fused gcm kernel: %zu blocks, separate", n);
        gni_call_case(what, 16, n, 0, 0, 0xffffff80u);
        snprintf(what, sizeof(what), "fused gcm kernel: %zu blocks, in place", n);
        gni_call_case(what, 16, n, 0, 1, 0xffffff80u);
        snprintf(what, sizeof(what), "fused gcm kernel: %zu blocks, misaligned separate", n);
        gni_call_case(what, 16, n, 5, 0, 0xffffff80u);
        snprintf(what, sizeof(what), "fused gcm kernel: %zu blocks, misaligned in place", n);
        gni_call_case(what, 16, n, 9, 1, 0xffffff80u);
    }
    gni_call_case("fused gcm kernel: 24-byte key, 17 blocks, in place", 24, 17, 3, 1, 0xffffff80u);
    gni_call_case("fused gcm kernel: 32-byte key, 40 blocks, separate", 32, 40, 7, 0, 0xffffff80u);
    gni_call_case("fused gcm kernel: counter ends at 2^32-1, 8 blocks", 16, 8, 0, 0, 0xfffffff7u);
    gni_reject_cases();
    gni_mode_inplace();
    if (gcm_ni_checks != GNI_CHECKS) {
        fprintf(stderr, "  expected %d fused kernel checks, ran %d\n", GNI_CHECKS, gcm_ni_checks);
        failed++;
    }
}
#endif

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
    test_short_tag();
    test_long_message();
    test_reset_without_key();
    test_text_limit();
    if (passed + failed != 93) {
        fprintf(stderr, "  expected 93 checks, ran %d\n", passed + failed);
        failed++;
    }
    printf("libcc_kext_gcm: %d passed, %d failed\n", passed, failed);

    /* Counted apart: not every host has the kernel, and the line above is the suite's. */
#if defined(__x86_64__) || defined(__i386__)
    const int before = failed;

    test_gcm_ni_kernel();
    if (gcm_ni_checks > 0) {
        printf("libcc_kext_gcm: fused kernel: %d checks, %d failed\n", gcm_ni_checks,
               failed - before);
    }
#endif
    return failed != 0;
}
