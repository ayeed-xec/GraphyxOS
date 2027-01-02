/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ChaCha20, Poly1305 and the ChaCha20-Poly1305 AEAD against RFC 8439: the
 * block function (§2.3.2), the Poly1305 tag (§2.5.2), the stream cipher
 * (§2.4.2) and both AEAD examples (§2.8.2). The rest covers what the RFC
 * leaves to the caller: split crypt calls, empty AAD, in-place, tag
 * rejection, the counter limit and a write canary past `nbytes`.
 */

#include <corecrypto/cc.h>
#include <corecrypto/cc_priv.h>
#include <corecrypto/ccchacha20poly1305.h>
#include <corecrypto/ccchacha_compat.h>
#include <corecrypto/cchacha.h>
#include <corecrypto/ccpoly1305.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define MAXBYTES 512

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

    if (len > MAXBYTES) {
        fprintf(stderr, "  %s: vector too long\n", what);
        failed++;
        return;
    }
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

static size_t unhex(const char *s, unsigned char *out)
{
    size_t n = 0;

    while (s[0] != 0 && s[1] != 0) {
        out[n++] = (unsigned char)((nibble(s[0]) << 4) | nibble(s[1]));
        s += 2;
    }
    return n;
}

/* RFC 8439 §2.3.2. */
static void test_block(void)
{
    unsigned char key[32], nonce[12], state[CCCHACHA20_STATE_WORDS * 4], out[64];

    unhex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", key);
    unhex("000000090000004a00000000", nonce);
    ccchacha20_setup_state((uint32_t *)state, key, 1, nonce);
    ccchacha20_block((const uint32_t *)state, out);
    expect("§2.3.2 block function",
           "10f1e7e4d13b5915500fdd1fa32071c4c7d1f4c733c068030422aa9ac3d46c4e"
           "d2826446079faa0914c2d705d98b02a2b5129cd1de164eb9cbd083e8a2503c4e",
           out, 64);
}

/* RFC 8439 §2.5.2. */
static void test_poly1305(void)
{
    struct ccpoly1305_ctx ctx;
    unsigned char key[32], tag[16];

    unhex("85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b", key);
    ccpoly1305_init(&ctx, key);
    ccpoly1305_update(&ctx, 34, "Cryptographic Forum Research Group");
    ccpoly1305_finalize(&ctx, tag);
    expect("§2.5.2 tag", "a8061dc1305136c6c22b8baf0c0127a9", tag, 16);

    /* The same message in two pieces must give the same tag. */
    static const char msg[] = "Cryptographic Forum Research Group";

    ccpoly1305_init(&ctx, key);
    ccpoly1305_update(&ctx, 1, msg);
    ccpoly1305_update(&ctx, 33, &msg[1]);
    ccpoly1305_finalize(&ctx, tag);
    expect("§2.5.2 tag, split", "a8061dc1305136c6c22b8baf0c0127a9", tag, 16);
}

/* RFC 8439 §2.4.2: the stream cipher alone. */
static void test_stream(void)
{
    struct ccchacha20_ctx ctx;
    unsigned char key[32], nonce[12], out[MAXBYTES];

    unhex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", key);
    unhex("000000000000004a00000000", nonce);
    expect_true("init", ccchacha20_init(&ctx, 32, key) == 0);
    expect_true("nonce", ccchacha20_set_nonce(&ctx, nonce) == 0);
    expect_true("counter", ccchacha20_set_counter(&ctx, 1) == 0);
    expect_true("crypt", ccchacha20_crypt(&ctx, 114,
                                          "Ladies and Gentlemen of the class of '99: If I could "
                                          "offer you only one tip for the future, sunscreen "
                                          "would be it.",
                                          out) == 0);
    expect("§2.4.2 ciphertext",
           "6e2e359a2568f98041ba0728dd0d6981e97e7aec1d4360c20a27afccfd9fae0bf91b65c5524733ab"
           "8f593dabcd62b3571639d624e65152ab8f530c359f0861d807ca0dbf500d6a6156a38e088a22b65e"
           "52bc514d16ccf806818ce91ab77937365af90bbf74a35be6b40b8eedf2785e42874d",
           out, 114);
}

/* `in` and `out` may be the same buffer (cchacha.h). The keystream must not be
 * written over the input before it is XORed, and only a length that reaches the
 * wide path shows it: a shared buffer that the vector loop fills with keystream
 * first turns the whole call into zeroes. Overflowing the first four blocks is
 * the interesting case, so 512 zero bytes are encrypted twice, once in place. */
static void test_stream_in_place(void)
{
    struct ccchacha20_ctx inplace_ctx, reference_ctx;
    unsigned char key[32] = {0}, nonce[12] = {0};
    unsigned char buf[MAXBYTES], blank[MAXBYTES], reference[MAXBYTES];

    memset(blank, 0, sizeof(blank));
    memcpy(buf, blank, sizeof(buf));
    expect_true("in-place: init", ccchacha20_init(&inplace_ctx, 32, key) == 0);
    expect_true("in-place: nonce", ccchacha20_set_nonce(&inplace_ctx, nonce) == 0);
    expect_true("in-place: reference init", ccchacha20_init(&reference_ctx, 32, key) == 0);
    expect_true("in-place: reference nonce", ccchacha20_set_nonce(&reference_ctx, nonce) == 0);
    expect_true("in-place: crypt", ccchacha20_crypt(&inplace_ctx, sizeof(buf), buf, buf) == 0);
    expect_true("in-place: reference crypt",
                ccchacha20_crypt(&reference_ctx, sizeof(reference), blank, reference) == 0);
    /* RFC 8439 §2.3.1 keystream: zero key, zero nonce, counter 0. */
    expect("in-place: keystream starts at block 0",
           "76b8e0ada0f13d90405d6ae55386bd28bdd219b8a08ded1aa836efcc8b770dc7", buf, 32);
    expect_true("in-place: equals out-of-place", memcmp(buf, reference, sizeof(buf)) == 0);

    /* A counter set before the call is added to every lane, so a pass that adds
     * the base counter twice lands on the wrong keystream: 512 bytes from
     * counter 4 is one whole eight-block pass. Value from RFC 8439's block
     * function with counter 4. */
    memset(buf, 0, sizeof(buf));
    expect_true("counter: init", ccchacha20_init(&inplace_ctx, 32, key) == 0);
    expect_true("counter: nonce", ccchacha20_set_nonce(&inplace_ctx, nonce) == 0);
    expect_true("counter: set", ccchacha20_set_counter(&inplace_ctx, 4) == 0);
    expect_true("counter: crypt", ccchacha20_crypt(&inplace_ctx, sizeof(buf), buf, buf) == 0);
    expect("counter: keystream from block 4",
           "e5a688742b47c5adfb59d4df76fd1db1e51ee03b1ca9f82aca173edb8b729347", buf, 32);
}

/*
 * Any call that spans more than one vector pass against one scalar block per
 * counter, over a non-zero input: zero input leaves a pass that re-reads the
 * first pass's source looking correct, because the keystream alone is the same.
 * Lengths 1..64 blocks, partial tails, a two-call split at every offset of a
 * 24-block stream, in-place calls and counters near 2^32.
 */
#define BATCH_BLOCKS 64
#define BATCHBYTES (BATCH_BLOCKS * CCCHACHA20_BLOCK_SIZE)

static unsigned char batch_key[32], batch_nonce[12];
static unsigned char batch_in[BATCHBYTES + CCCHACHA20_BLOCK_SIZE];
static unsigned char batch_got[BATCHBYTES + CCCHACHA20_BLOCK_SIZE];
static unsigned char batch_want[BATCHBYTES + CCCHACHA20_BLOCK_SIZE];
static unsigned char batch_zero[CCCHACHA20_BLOCK_SIZE];

static unsigned char batch_byte(uint32_t *s)
{
    *s = *s * 1664525u + 1013904223u;
    return (unsigned char)(*s >> 24);
}

static const unsigned char *batch_fill(unsigned char *p, size_t n, uint32_t seed)
{
    uint32_t s = seed;

    for (size_t i = 0; i < n; i++) {
        p[i] = batch_byte(&s);
    }
    return p;
}

/* One scalar block per counter: the portable loop, never the wide path. */
static int batch_oracle(const unsigned char *in, size_t nbytes, uint32_t start, unsigned char *out)
{
    for (size_t off = 0; off < nbytes; off += CCCHACHA20_BLOCK_SIZE) {
        struct ccchacha20_ctx ctx;
        size_t take = nbytes - off < CCCHACHA20_BLOCK_SIZE ? nbytes - off : CCCHACHA20_BLOCK_SIZE;

        if (ccchacha20_init(&ctx, 32, batch_key) != 0 ||
            ccchacha20_set_nonce(&ctx, batch_nonce) != 0 ||
            ccchacha20_set_counter(&ctx, start + (uint32_t)(off / CCCHACHA20_BLOCK_SIZE)) != 0 ||
            ccchacha20_crypt(&ctx, CCCHACHA20_BLOCK_SIZE, batch_zero, out + off) != 0) {
            return -1;
        }
        for (size_t i = 0; i < take; i++) {
            out[off + i] = (unsigned char)(out[off + i] ^ in[off + i]);
        }
    }
    return 0;
}

static int batch_call(size_t nbytes, uint32_t start, const unsigned char *in, unsigned char *out)
{
    struct ccchacha20_ctx ctx;

    if (ccchacha20_init(&ctx, 32, batch_key) != 0 || ccchacha20_set_nonce(&ctx, batch_nonce) != 0 ||
        ccchacha20_set_counter(&ctx, start) != 0) {
        return -1;
    }
    return ccchacha20_crypt(&ctx, nbytes, in, out);
}

static void test_stream_batches(void)
{
    static const size_t tails[] = {1, 7, 63};
    static const size_t groups[] = {1, 2, 3, 4, 5, 8, 9, 16, 17};
    const size_t split_bytes = 24 * CCCHACHA20_BLOCK_SIZE;
    char label[96];

    batch_fill(batch_key, sizeof(batch_key), 0x72617679u);
    batch_fill(batch_nonce, sizeof(batch_nonce), 0x9e3779b9u);
    batch_fill(batch_in, sizeof(batch_in), 0x2545f491u);
    memset(batch_zero, 0, sizeof(batch_zero));

    for (size_t nb = 1; nb <= BATCH_BLOCKS; nb++) {
        snprintf(label, sizeof(label), "one call of %zu blocks vs per-block oracle", nb);
        expect_true("batch oracle",
                    batch_oracle(batch_in, nb * CCCHACHA20_BLOCK_SIZE, 1, batch_want) == 0);
        expect_true("batch call",
                    batch_call(nb * CCCHACHA20_BLOCK_SIZE, 1, batch_in, batch_got) == 0);
        expect_true(label, memcmp(batch_got, batch_want, nb * CCCHACHA20_BLOCK_SIZE) == 0);
    }

    for (size_t g = 0; g < sizeof(groups) / sizeof(groups[0]); g++) {
        for (size_t t = 0; t < sizeof(tails) / sizeof(tails[0]); t++) {
            size_t nbytes = groups[g] * CCCHACHA20_BLOCK_SIZE + tails[t];

            snprintf(label, sizeof(label), "%zu blocks plus %zu bytes vs per-block oracle",
                     groups[g], tails[t]);
            expect_true("batch oracle", batch_oracle(batch_in, nbytes, 1, batch_want) == 0);
            expect_true("batch call", batch_call(nbytes, 1, batch_in, batch_got) == 0);
            expect_true(label, memcmp(batch_got, batch_want, nbytes) == 0);
        }
    }

    expect_true("split oracle", batch_oracle(batch_in, split_bytes, 1, batch_want) == 0);
    for (size_t off = 1; off < split_bytes; off++) {
        struct ccchacha20_ctx ctx;

        snprintf(label, sizeof(label), "two calls split at byte %zu", off);
        expect_true("split init", ccchacha20_init(&ctx, 32, batch_key) == 0);
        expect_true("split nonce", ccchacha20_set_nonce(&ctx, batch_nonce) == 0);
        expect_true("split counter", ccchacha20_set_counter(&ctx, 1) == 0);
        expect_true("split first call", ccchacha20_crypt(&ctx, off, batch_in, batch_got) == 0);
        expect_true("split second call", ccchacha20_crypt(&ctx, split_bytes - off, batch_in + off,
                                                          batch_got + off) == 0);
        expect_true(label, memcmp(batch_got, batch_want, split_bytes) == 0);
    }

    for (size_t g = 0; g < sizeof(groups) / sizeof(groups[0]); g++) {
        size_t nbytes = groups[g] * CCCHACHA20_BLOCK_SIZE;

        snprintf(label, sizeof(label), "in place, %zu blocks vs per-block oracle", groups[g]);
        expect_true("batch oracle", batch_oracle(batch_in, nbytes, 1, batch_want) == 0);
        memcpy(batch_got, batch_in, nbytes);
        expect_true("batch call", batch_call(nbytes, 1, batch_got, batch_got) == 0);
        expect_true(label, memcmp(batch_got, batch_want, nbytes) == 0);
    }

    expect_true("counter near 2^32: oracle",
                batch_oracle(batch_in, 3 * CCCHACHA20_BLOCK_SIZE, 0xffffffc0u, batch_want) == 0);
    expect_true("counter near 2^32: call",
                batch_call(3 * CCCHACHA20_BLOCK_SIZE, 0xffffffc0u, batch_in, batch_got) == 0);
    expect_true("counter near 2^32 matches the per-block oracle",
                memcmp(batch_got, batch_want, 3 * CCCHACHA20_BLOCK_SIZE) == 0);

    expect_true("counter 2^32-2 matches the block function",
                batch_call(CCCHACHA20_BLOCK_SIZE, 0xfffffffeu, batch_zero, batch_got) == 0 &&
                    batch_oracle(batch_zero, CCCHACHA20_BLOCK_SIZE, 0xfffffffeu, batch_want) == 0 &&
                    memcmp(batch_got, batch_want, CCCHACHA20_BLOCK_SIZE) == 0);
    expect_true("a pass across 2^32 is refused",
                batch_call(4 * CCCHACHA20_BLOCK_SIZE, 0xfffffffdu, batch_in, batch_got) != 0);
}

static const char *const aead_key =
    "808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f";
static const char *const aead_nonce = "070000004041424344454647";
static const char *const aead_aad = "50515253c0c1c2c3c4c5c6c7";
static const char *const aead_plain = "Ladies and Gentlemen of the class of '99: If I could offer "
                                      "you only one tip for the future, sunscreen would be it.";
static const char *const aead_cipher =
    "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d63dbea45e8ca9671282"
    "fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b3692ddbd7f2d778b8c9803aee328091b58fab"
    "324e4fad675945585808b4831d7bc3ff4def08e4b7a9de576d26586cec64b6116";
static const char *const aead_tag = "1ae10b594f09e26a7e902ecbd0600691";

/* RFC 8439 §2.8.2, example 1. */
static void test_aead_one_shot(void)
{
    const struct ccmode_chacha20poly1305 *enc = ccchacha20poly1305_encrypt_mode();
    unsigned char key[32], nonce[12], aad[12], in[MAXBYTES], out[MAXBYTES], tag[16];

    unhex(aead_key, key);
    unhex(aead_nonce, nonce);
    unhex(aead_aad, aad);
    memset(in, 0, sizeof(in));
    memcpy(in, aead_plain, strlen(aead_plain));

    expect_true("one-shot encrypt", ccchacha20poly1305_one_shot(enc, key, 32, nonce, aad, 12, in,
                                                                114, out, tag, 16) == 0);
    expect("§2.8.2 ciphertext", aead_cipher, out, 114);
    expect("§2.8.2 tag", aead_tag, tag, 16);

    /* Decrypting the same bytes gives the plaintext back with the same tag. */
    {
        unsigned char back[MAXBYTES], tag2[16];
        unsigned char cipher[MAXBYTES];

        unhex(aead_cipher, cipher);
        unhex(aead_tag, tag2);
        expect_true("one-shot decrypt",
                    ccchacha20poly1305_one_shot(ccchacha20poly1305_decrypt_mode(), key, 32, nonce,
                                                aad, 12, cipher, 114, back, tag2, 16) == 0);
        expect_true("round trip", memcmp(back, aead_plain, 114) == 0);
        expect("round trip tag", aead_tag, tag2, 16);
    }
}

/* Split calls, empty AAD and in-place must all agree with the one-shot. */
static void test_aead_streaming(void)
{
    const struct ccmode_chacha20poly1305 *enc = ccchacha20poly1305_encrypt_mode();
    struct ccchacha20poly1305_ctx ctx;
    unsigned char key[32], nonce[12], aad[12], want[MAXBYTES], want_tag[16];
    unsigned char got[MAXBYTES], tag[16];

    unhex(aead_key, key);
    unhex(aead_nonce, nonce);
    unhex(aead_aad, aad);
    unhex(aead_cipher, want);
    unhex(aead_tag, want_tag);

    ccchacha20poly1305_one_shot(enc, key, 32, nonce, NULL, 0, want, 0, got, tag, 16);
    expect_true("empty message tag", tag[0] != 0 || tag[15] != 0);

    /* AAD in two pieces, text in three, sizes that straddle the block edge. */
    expect_true("split setkey", enc->setkey(enc, &ctx, 32, key) == 0);
    expect_true("split set_iv", enc->set_iv(enc, &ctx, nonce) == 0);
    expect_true("split aad 1", enc->aad(enc, &ctx, 5, aad) == 0);
    expect_true("split aad 2", enc->aad(enc, &ctx, 7, aad + 5) == 0);
    expect_true("split crypt 1", enc->crypt(enc, &ctx, 1, aead_plain, got) == 0);
    expect_true("split crypt 2", enc->crypt(enc, &ctx, 62, aead_plain + 1, got + 1) == 0);
    expect_true("split crypt 3", enc->crypt(enc, &ctx, 51, aead_plain + 63, got + 63) == 0);
    expect_true("split finalize", enc->finalize(enc, &ctx, 16, tag) == 0);
    expect("§2.8.2 ciphertext, split", aead_cipher, got, 114);
    expect("§2.8.2 tag, split", aead_tag, tag, 16);

    /* In place: the ciphertext replaces the plaintext in the same buffer. */
    memcpy(got, aead_plain, 114);
    expect_true("in-place encrypt", ccchacha20poly1305_one_shot(enc, key, 32, nonce, aad, 12, got,
                                                                114, got, tag, 16) == 0);
    expect("§2.8.2 ciphertext, in place", aead_cipher, got, 114);
}

static int is_zero(const unsigned char *p, size_t len)
{
    unsigned char any = 0;

    for (size_t i = 0; i < len; i++) {
        any |= p[i];
    }
    return any == 0;
}

/* A modified ciphertext or tag is refused by the mode itself, through either
   entry, and no plaintext is left for it. */
static void test_aead_rejection(void)
{
    const struct ccmode_chacha20poly1305 *dec = ccchacha20poly1305_decrypt_mode();
    unsigned char key[32], nonce[12], aad[12], cipher[MAXBYTES], out[MAXBYTES], tag[16];
    unsigned char wrong[16];

    unhex(aead_key, key);
    unhex(aead_nonce, nonce);
    unhex(aead_aad, aad);
    unhex(aead_cipher, cipher);

    unhex(aead_tag, tag);
    cipher[0] ^= 0x01;
    memset(out, 0x5a, 114);
    expect_true("flipped ciphertext is refused",
                ccchacha20poly1305_one_shot(dec, key, 32, nonce, aad, 12, cipher, 114, out, tag,
                                            16) == CCERR_INTEGRITY);
    expect_true("and leaves no plaintext", is_zero(out, 114));
    {
        unsigned char want[16];

        unhex(aead_tag, want);
        expect_true("the caller's tag is only read", memcmp(tag, want, 16) == 0);
    }
    cipher[0] ^= 0x01;

    memcpy(wrong, tag, sizeof(wrong));
    wrong[15] ^= 0x80;
    memset(out, 0x5a, 114);
    expect_true("flipped tag is refused",
                ccchacha20poly1305_one_shot(dec, key, 32, nonce, aad, 12, cipher, 114, out, wrong,
                                            16) == CCERR_INTEGRITY);
    expect_true("and leaves no plaintext either", is_zero(out, 114));
    expect_true(
        "good ciphertext and tag are accepted",
        ccchacha20poly1305_one_shot(dec, key, 32, nonce, aad, 12, cipher, 114, out, tag, 16) == 0);
    {
        ccchacha20poly1305_ctx_decl(dec, ctx);
        unsigned char computed[16];

        /* The stream: the received tag goes in, the computed one comes out. */
        memcpy(computed, wrong, sizeof(computed));
        expect_true("the stream refuses a flipped tag",
                    ccchacha20poly1305_init(dec, ctx, 32, key) == 0 &&
                        ccchacha20poly1305_set_iv(dec, ctx, nonce) == 0 &&
                        ccchacha20poly1305_aad(dec, ctx, 12, aad) == 0 &&
                        ccchacha20poly1305_update(dec, ctx, 114, cipher, out) == 0 &&
                        ccchacha20poly1305_finalize(dec, ctx, 16, computed) == CCERR_INTEGRITY);
        expect_true("and gives the computed tag", memcmp(computed, tag, 16) == 0);
    }
}

/* The counter is 32 bits: a stream starting at 2^32-1 gives one block. */
static void test_counter_limit(void)
{
    struct ccchacha20_ctx ctx;
    unsigned char key[32] = {0}, out[CCCHACHA20_BLOCK_SIZE * 2];

    expect_true("init", ccchacha20_init(&ctx, 32, key) == 0);
    expect_true("counter at the top", ccchacha20_set_counter(&ctx, 0xffffffffu) == 0);
    expect_true("last block", ccchacha20_crypt(&ctx, CCCHACHA20_BLOCK_SIZE, out, out) == 0);
    expect_true("wrap refused", ccchacha20_crypt(&ctx, 1, out, out) != 0);

    expect_true("init", ccchacha20_init(&ctx, 32, key) == 0);
    expect_true("counter at zero", ccchacha20_set_counter(&ctx, 0) == 0);
    ctx.state[12] = 0xffffffffu;
    ctx.blocks = 0xffffffffu;
    expect_true("block 2^32 - 1 from zero",
                ccchacha20_crypt(&ctx, CCCHACHA20_BLOCK_SIZE, out, out) == 0);
    expect_true("block 2^32 from zero refused", ccchacha20_crypt(&ctx, 1, out, out) != 0);
    expect_true("a vector pass at block 2^32 from zero refused",
                ccchacha20_crypt(&ctx, sizeof(out), out, out) != 0);
}

/* The same limit with a full SIMD pass: the vector path must stand aside and
 * the scalar loop refuse exactly where the 32-bit counter would wrap. */
static void test_simd_counter_limit(void)
{
    struct ccchacha20_ctx ctx;
    unsigned char key[32] = {0}, nonce[12] = {0}, in[CCCHACHA20_BLOCK_SIZE * 8];
    unsigned char out[CCCHACHA20_BLOCK_SIZE * 8], first[CCCHACHA20_BLOCK_SIZE];

    memset(in, 0, sizeof(in));
    expect_true("init", ccchacha20_init(&ctx, 32, key) == 0);
    expect_true("nonce", ccchacha20_set_nonce(&ctx, nonce) == 0);
    expect_true("counter", ccchacha20_set_counter(&ctx, 0xfffffffcu) == 0);
    expect_true("SIMD pass near the top refuses", ccchacha20_crypt(&ctx, sizeof(in), in, out) != 0);

    /* Eight blocks from a quiet counter go through the vector path; the first
     * block must still match the block function. */
    memset(in, 0, sizeof(in));
    expect_true("init", ccchacha20_init(&ctx, 32, key) == 0);
    expect_true("nonce", ccchacha20_set_nonce(&ctx, nonce) == 0);
    expect_true("counter", ccchacha20_set_counter(&ctx, 0) == 0);
    ccchacha20_block(ctx.state, first);
    expect_true("512-byte stream", ccchacha20_crypt(&ctx, sizeof(in), in, out) == 0);
    expect("vector path matches the block function",
           "76b8e0ada0f13d90405d6ae55386bd28"
           "bdd219b8a08ded1aa836efcc8b770dc7"
           "da41597c5157488d7724e03fb8d84a37"
           "6a43b8f41518a11cc387b669b2ee6586",
           out, 64);
    expect_true("block function agrees", memcmp(out, first, 64) == 0);
}

/* Argument rejection across the stream, Poly1305 and AEAD entry points. */
static void test_api_rejections(void)
{
    struct ccchacha20_ctx ctx;
    unsigned char key[32] = {0}, nonce[12] = {0}, buf[16], tag[16];

    memset(&ctx, 0, sizeof(ctx));
    expect_true("init rejects NULL ctx", ccchacha20_init(NULL, 32, key) != 0);
    expect_true("init rejects NULL key", ccchacha20_init(&ctx, 32, NULL) != 0);
    expect_true("init rejects a 31-byte key", ccchacha20_init(&ctx, 31, key) != 0);
    expect_true("init rejects a 33-byte key", ccchacha20_init(&ctx, 33, key) != 0);
    expect_true("nonce rejects NULL ctx", ccchacha20_set_nonce(NULL, nonce) != 0);
    expect_true("nonce rejects NULL nonce", ccchacha20_set_nonce(&ctx, NULL) != 0);
    expect_true("nonce before key", ccchacha20_set_nonce(&ctx, nonce) != 0);
    expect_true("counter rejects NULL ctx", ccchacha20_set_counter(NULL, 1) != 0);
    expect_true("counter before key", ccchacha20_set_counter(&ctx, 1) != 0);
    expect_true("crypt rejects NULL ctx", ccchacha20_crypt(NULL, 1, buf, buf) != 0);
    expect_true("crypt rejects NULL in", ccchacha20_crypt(&ctx, 1, NULL, buf) != 0);
    expect_true("crypt rejects NULL out", ccchacha20_crypt(&ctx, 1, buf, NULL) != 0);
    expect_true("crypt before key", ccchacha20_crypt(&ctx, 1, buf, buf) != 0);
    expect_true("init", ccchacha20_init(&ctx, 32, key) == 0);
    expect_true("empty crypt takes NULL buffers", ccchacha20_crypt(&ctx, 0, NULL, NULL) == 0);
    expect_true("empty crypt keeps the stream", ccchacha20_set_counter(&ctx, 1) == 0);

    /* Poly1305 itself has no rejections; the AEAD one-shot forwards a NULL
     * mode to the implementation check. */
    expect_true("AEAD one-shot rejects NULL mode",
                ccchacha20poly1305_one_shot(NULL, key, 32, nonce, NULL, 0, buf, sizeof(buf), buf,
                                            tag, sizeof(tag)) != 0);
}

/* Poly1305 fed in pieces that fill the buffer on a later call: the fit of the
 * last piece is chosen by the pending bytes, not by the caller. */
static void test_poly1305_tail(void)
{
    struct ccpoly1305_ctx ctx;
    unsigned char key[32], tag[16];
    static const char msg[] = "Cryptographic Forum Research Group";

    unhex("85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b", key);
    ccpoly1305_init(&ctx, key);
    ccpoly1305_update(&ctx, 5, msg);
    ccpoly1305_update(&ctx, 3, &msg[5]);
    ccpoly1305_update(&ctx, 8, &msg[8]);
    ccpoly1305_update(&ctx, 18, &msg[16]);
    ccpoly1305_finalize(&ctx, tag);
    expect("§2.5.2 tag, buffer-filling splits", "a8061dc1305136c6c22b8baf0c0127a9", tag, 16);
}

/* The g_crypto_funcs vtable must give the same answer as the mode API. */
static void test_fns_vtable(void)
{
    const struct ccchacha20poly1305_fns *fns = &ccchacha20poly1305_fns;
    const struct ccchacha20poly1305_info *info = fns->info();
    struct ccchacha20poly1305_ctx ctx, fresh;
    unsigned char key[32], nonce[12], nonce2[12], aad[12];
    unsigned char in[MAXBYTES], out[MAXBYTES], back[MAXBYTES], tag[16];

    unhex(aead_key, key);
    unhex(aead_nonce, nonce);
    unhex(aead_aad, aad);
    memset(in, 0, sizeof(in));
    memcpy(in, aead_plain, strlen(aead_plain));

    expect_true("fns: info", info != NULL);
    expect_true("fns: init", fns->init(info, &ctx, key) == 0);
    expect_true("fns: setnonce", fns->setnonce(info, &ctx, nonce) == 0);
    expect_true("fns: aad", fns->aad(info, &ctx, 12, aad) == 0);
    expect_true("fns: encrypt", fns->encrypt(info, &ctx, 114, in, out) == 0);
    expect("fns: ciphertext", aead_cipher, out, 114);
    expect_true("fns: finalize", fns->finalize(info, &ctx, tag) == 0);
    expect("fns: tag", aead_tag, tag, 16);

    /* verify finalises itself, so a fresh decrypt context is needed for each
     * attempt. */
    expect_true("fns: init for decrypt", fns->init(info, &ctx, key) == 0);
    expect_true("fns: reset keeps the key", fns->reset(info, &ctx) == 0);
    expect_true("fns: setnonce", fns->setnonce(info, &ctx, nonce) == 0);
    expect_true("fns: aad", fns->aad(info, &ctx, 12, aad) == 0);
    expect_true("fns: decrypt", fns->decrypt(info, &ctx, 114, out, back) == 0);
    expect_true("fns: round trip", memcmp(back, aead_plain, 114) == 0);
    expect_true("fns: verify", fns->verify(info, &ctx, tag) == 0);

    expect_true("fns: init for a bad tag", fns->init(info, &ctx, key) == 0);
    expect_true("fns: setnonce", fns->setnonce(info, &ctx, nonce) == 0);
    expect_true("fns: aad", fns->aad(info, &ctx, 12, aad) == 0);
    expect_true("fns: decrypt", fns->decrypt(info, &ctx, 114, out, back) == 0);
    tag[0] ^= 1;
    expect_true("fns: verify rejects a changed tag", fns->verify(info, &ctx, tag) != 0);
    tag[0] ^= 1;

    /* incnonce bumps the little-endian nonce and reseats the stream. */
    memcpy(nonce2, nonce, sizeof(nonce2));
    expect_true("fns: incnonce", fns->incnonce(info, &ctx, nonce2) == 0);
    expect_true("fns: incnonce carries into byte 0", nonce2[0] == (unsigned char)(nonce[0] + 1) &&
                                                         memcmp(&nonce2[1], &nonce[1], 11) == 0);

    memset(&fresh, 0, sizeof(fresh));
    expect_true("fns: init rejects NULL ctx", fns->init(NULL, NULL, key) != 0);
    expect_true("fns: init rejects NULL key", fns->init(NULL, &fresh, NULL) != 0);
    expect_true("fns: reset rejects NULL ctx", fns->reset(NULL, NULL) != 0);
    expect_true("fns: reset before key", fns->reset(NULL, &fresh) != 0);
    expect_true("fns: setnonce rejects NULL ctx", fns->setnonce(NULL, NULL, nonce) != 0);
    expect_true("fns: setnonce rejects NULL nonce", fns->setnonce(NULL, &fresh, NULL) != 0);
    expect_true("fns: incnonce rejects NULL ctx", fns->incnonce(NULL, NULL, nonce2) != 0);
    expect_true("fns: incnonce rejects NULL nonce", fns->incnonce(NULL, &fresh, NULL) != 0);
    expect_true("fns: verify rejects NULL ctx", fns->verify(NULL, NULL, tag) != 0);
    expect_true("fns: verify rejects NULL tag", fns->verify(NULL, &ctx, NULL) != 0);
}

/* A message that walks the 32-bit counter off the top must fail rather than
 * reuse counter blocks; both the whole-block and the buffered loop are fed
 * from a context parked one block below the wrap. */
static void test_aead_counter_limit(void)
{
    const struct ccmode_chacha20poly1305 *enc = ccchacha20poly1305_encrypt_mode();
    struct ccchacha20poly1305_ctx ctx;
    unsigned char key[32] = {0}, nonce[12] = {0}, in[128], out[128];

    memset(in, 0, sizeof(in));
    expect_true("AEAD init", enc->setkey(enc, &ctx, 32, key) == 0);
    expect_true("AEAD set_iv", enc->set_iv(enc, &ctx, nonce) == 0);
    ctx.chacha.state[12] = 0xffffffffu;
    ctx.chacha.blocks = 1;
    expect_true("AEAD whole-block loop refuses the wrap",
                enc->crypt(enc, &ctx, sizeof(in), in, out) != 0);

    expect_true("AEAD init", enc->setkey(enc, &ctx, 32, key) == 0);
    expect_true("AEAD set_iv", enc->set_iv(enc, &ctx, nonce) == 0);
    ctx.chacha.state[12] = 0xffffffffu;
    ctx.chacha.blocks = 1;
    expect_true("AEAD last whole block", enc->crypt(enc, &ctx, 64, in, out) == 0);
    expect_true("AEAD buffered loop refuses the wrap", enc->crypt(enc, &ctx, 1, in, out) != 0);
}

/* The length counters are 64-bit; a caller cannot add enough bytes to wrap
 * them, and the guard must refuse instead of letting the count wrap. The
 * fields are part of the context contract, so the test drives them directly. */
static void test_aead_length_overflow(void)
{
    const struct ccmode_chacha20poly1305 *enc = ccchacha20poly1305_encrypt_mode();
    struct ccchacha20poly1305_ctx ctx;
    unsigned char key[32] = {0}, nonce[12] = {0}, buf[16];

    expect_true("AEAD init", enc->setkey(enc, &ctx, 32, key) == 0);
    expect_true("AEAD set_iv", enc->set_iv(enc, &ctx, nonce) == 0);
    ctx.aad_len = UINT64_MAX;
    expect_true("AEAD rejects an AAD length overflow", enc->aad(enc, &ctx, 1, buf) != 0);

    expect_true("AEAD init", enc->setkey(enc, &ctx, 32, key) == 0);
    expect_true("AEAD set_iv", enc->set_iv(enc, &ctx, nonce) == 0);
    ctx.text_len = UINT64_MAX;
    expect_true("AEAD rejects a text length overflow", enc->crypt(enc, &ctx, 1, buf, buf) != 0);
}

int main(void)
{
    test_block();
    test_poly1305();
    test_stream();
    test_stream_in_place();
    test_stream_batches();
    test_aead_one_shot();
    test_aead_streaming();
    test_aead_rejection();
    test_counter_limit();
    test_simd_counter_limit();
    test_api_rejections();
    test_poly1305_tail();
    test_fns_vtable();
    test_aead_counter_limit();
    test_aead_length_overflow();

    printf("libcc_kext_chacha: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
