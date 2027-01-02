/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host checks for the GRAPHYX trust cache format and Ed25519 verification.
 * RFC 8032 vectors come from the RFC; SHA-512("abc") is the FIPS 180-4 example.
 * The test signs with its own seed through the test-only signer.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* xnu's own values, to hold the policy's copies against. The header needs
 * one macro of xnu's <sys/cdefs.h> that the host's has not. */
#define __enum_decl(_name, _type, ...)                                                             \
    typedef _type _name;                                                                           \
    enum __VA_ARGS__
#include <kern/cs_blobs.h>

#include "dyld_policy.h"
#include "ed25519.h"
#include "entitlements_gate.h"
#include "entitlements_xml.h"
#include "signature_policy.h"
#include "trustcache.h"

extern void ed25519_sign(const uint8_t seed[32], const uint8_t *message, size_t message_length,
                         uint8_t signature[64], uint8_t public_key[32]);

static int checks;
static int failures;

static void check(int ok, const char *name)
{
    checks++;
    if (!ok) {
        failures++;
        printf("FAIL %s\n", name);
    }
}

static void hex2(const char *hex, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned v = 0;
        for (int k = 0; k < 2; k++) {
            char c = hex[2 * i + (size_t)k];
            v <<= 4;
            if (c >= '0' && c <= '9') {
                v |= (unsigned)(c - '0');
            }
            else {
                v |= (unsigned)(c - 'a' + 10);
            }
        }
        out[i] = (uint8_t)v;
    }
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void make_entry(uint8_t out[TC_ENTRY_SIZE], uint8_t base, uint8_t hash_type, uint8_t flags)
{
    memset(out, 0, TC_ENTRY_SIZE);
    for (unsigned i = 0; i < TC_HASH_SIZE; i++) {
        out[i] = (uint8_t)(base + i);
    }
    out[20] = hash_type;
    out[21] = flags;
    out[22] = 0;
}

static size_t make_body(uint8_t *body, uint32_t magic_tail, uint32_t version, uint32_t key_id,
                        uint32_t flags, uint32_t entry_count, const uint8_t *entries,
                        size_t entries_len)
{
    memset(body, 0, TC_HEADER_SIZE);
    body[0] = 'T';
    body[1] = 'C';
    body[2] = 'H';
    body[3] = (uint8_t)magic_tail;
    put32(body + 4, version);
    put32(body + 8, TC_HEADER_SIZE);
    put32(body + 12, entry_count);
    put32(body + 16, TC_ENTRY_SIZE);
    put32(body + 20, flags);
    put32(body + 24, key_id);
    for (unsigned i = 0; i < TC_UUID_SIZE; i++) {
        body[28 + i] = (uint8_t)(1 + i);
    }
    if (entries_len > 0) {
        memcpy(body + TC_HEADER_SIZE, entries, entries_len);
    }
    return TC_HEADER_SIZE + entries_len;
}

static size_t sign_image(uint8_t *image, size_t body_len, const uint8_t seed[32],
                         uint8_t pubkey[32])
{
    ed25519_sign(seed, image, body_len, image + body_len, pubkey);
    return body_len + TC_SIGNATURE_SIZE;
}

static void test_crypto(void)
{
    uint8_t seed[32], sig[64], pub[32], expected_sig[64], expected_pub[32];
    uint8_t sha[64];
    sha512_ctx_t ctx;

    sha512_init(&ctx);
    sha512_update(&ctx, (const uint8_t *)"abc", 3);
    sha512_final(&ctx, sha);
    hex2("ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
         "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f",
         expected_sig, 64);
    check(memcmp(sha, expected_sig, 64) == 0, "sha512 abc");

    /* RFC 8032 test 1: empty message. */
    hex2("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", seed, 32);
    hex2("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", expected_pub, 32);
    hex2("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
         "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b",
         expected_sig, 64);
    check(ed25519_verify(expected_sig, (const uint8_t *)"", 0, expected_pub), "rfc8032 verify 1");
    ed25519_sign(seed, (const uint8_t *)"", 0, sig, pub);
    check(memcmp(sig, expected_sig, 64) == 0 && memcmp(pub, expected_pub, 32) == 0,
          "rfc8032 sign 1");

    /* RFC 8032 test 2: one-byte message 0x72. */
    hex2("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb", seed, 32);
    hex2("3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", expected_pub, 32);
    hex2("92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
         "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00",
         expected_sig, 64);
    check(ed25519_verify(expected_sig, (const uint8_t *)"\x72", 1, expected_pub),
          "rfc8032 verify 2");
    ed25519_sign(seed, (const uint8_t *)"\x72", 1, sig, pub);
    check(memcmp(sig, expected_sig, 64) == 0 && memcmp(pub, expected_pub, 32) == 0,
          "rfc8032 sign 2");

    sig[0] ^= 0x01;
    check(!ed25519_verify(sig, (const uint8_t *)"\x72", 1, expected_pub),
          "rfc8032 tampered signature refused");
}

static void test_trustcache(void)
{
    static const uint8_t seed_a[32] = {0x9d, 0x61, 0xb1, 0x9d, 0xef, 0xfd, 0x5a, 0x60,
                                       0xba, 0x84, 0x4f, 0xa4, 0x92, 0xec, 0x2c, 0xc4,
                                       0x44, 0x49, 0xc5, 0x69, 0x7b, 0x32, 0x69, 0x19,
                                       0x70, 0x3b, 0xac, 0x03, 0x1c, 0xae, 0x7f, 0x60};
    static const uint8_t seed_b[32] = {0x4c, 0xcd, 0x08, 0x9b, 0x28, 0xff, 0x96, 0xda,
                                       0x9d, 0xb6, 0xc3, 0x46, 0xec, 0x11, 0x4e, 0x0f,
                                       0x5b, 0x8a, 0x31, 0x9f, 0x35, 0xab, 0xa6, 0x24,
                                       0xda, 0x8c, 0xf6, 0xed, 0x4f, 0xb8, 0xa6, 0xfb};
    uint8_t body[TC_HEADER_SIZE + 2 * TC_ENTRY_SIZE];
    uint8_t image[TC_HEADER_SIZE + 2 * TC_ENTRY_SIZE + TC_SIGNATURE_SIZE + 8];
    uint8_t entries[2 * TC_ENTRY_SIZE];
    uint8_t other[TC_HEADER_SIZE + TC_SIGNATURE_SIZE];
    uint8_t pub[32], pub_b[32], sig_b[TC_SIGNATURE_SIZE], hash_type = 0, flags = 0;
    uint8_t missing[TC_HASH_SIZE];
    tc_validated_t tc;
    size_t blen, ilen;
    tc_result_t r;

    make_entry(entries, 0x10, TC_HASH_SHA256, TC_FLAG_PLATFORM);
    make_entry(entries + TC_ENTRY_SIZE, 0xa0, TC_HASH_SHA1, 0);
    blen = make_body(body, 'E', TC_VERSION, TC_KEY_ID, 0, 2, entries, sizeof(entries));
    memcpy(image, body, blen);
    ilen = sign_image(image, blen, seed_a, pub);

    r = tc_validate(image, ilen, pub, TC_KEY_ID, &tc);
    check(r == TC_OK, "valid image accepted");
    check(tc.entry_count == 2 && tc.uuid[0] == 1 && tc.uuid[15] == 16, "valid image header fields");

    memset(missing, 0, sizeof(missing));
    for (unsigned i = 0; i < TC_HASH_SIZE; i++) {
        missing[i] = (uint8_t)(0x10 + i);
    }
    check(tc_entry_contains(&tc, missing, &hash_type, &flags) && hash_type == TC_HASH_SHA256 &&
              flags == TC_FLAG_PLATFORM,
          "entry lookup first");
    for (unsigned i = 0; i < TC_HASH_SIZE; i++) {
        missing[i] = (uint8_t)(0xa0 + i);
    }
    check(tc_entry_contains(&tc, missing, &hash_type, &flags) && hash_type == TC_HASH_SHA1 &&
              flags == 0,
          "entry lookup second");
    missing[0] ^= 0xff;
    check(!tc_entry_contains(&tc, missing, NULL, NULL), "entry lookup missing");

    check(tc_validate(image, ilen, tc_production_public_key, TC_KEY_ID, &tc) == TC_ERR_SIGNATURE,
          "test-signed image refused by production key");
    ed25519_sign(seed_b, image, blen, sig_b, pub_b);
    memcpy(image + blen, sig_b, TC_SIGNATURE_SIZE);
    check(tc_validate(image, ilen, pub, TC_KEY_ID, &tc) == TC_ERR_SIGNATURE,
          "image signed by unknown key refused");
    check(tc_validate(image, ilen, pub_b, TC_KEY_ID, &tc) == TC_OK,
          "other test key image accepted by its own key");
    memcpy(image, body, blen);
    ilen = sign_image(image, blen, seed_a, pub);
    check(tc_validate(image, ilen, pub, 2, &tc) == TC_ERR_KEY_ID, "unknown key id refused");

    memset(other, 0, sizeof(other));
    check(tc_validate(other, sizeof(other), tc_production_public_key, TC_KEY_ID, &tc) ==
              TC_ERR_MAGIC,
          "garbage refused");

    image[ilen - 1] ^= 0x20;
    check(tc_validate(image, ilen, pub, TC_KEY_ID, &tc) == TC_ERR_SIGNATURE,
          "tampered signature refused");
    memcpy(image, body, blen);
    ilen = sign_image(image, blen, seed_a, pub);
    image[TC_HEADER_SIZE] ^= 0x01;
    check(tc_validate(image, ilen, pub, TC_KEY_ID, &tc) == TC_ERR_SIGNATURE,
          "tampered entry refused");
    memcpy(image, body, blen);
    ilen = sign_image(image, blen, seed_a, pub);

    memset(image + blen, 0, TC_SIGNATURE_SIZE);
    check(tc_validate(image, ilen, pub, TC_KEY_ID, &tc) == TC_ERR_SIGNATURE,
          "unsigned image refused");
    memcpy(image, body, blen);
    ilen = sign_image(image, blen, seed_a, pub);

    image[ilen] = 0;
    check(tc_validate(image, ilen + 1, pub, TC_KEY_ID, &tc) == TC_ERR_TRAILING,
          "trailing bytes refused");
    check(tc_validate(image, ilen - 1, pub, TC_KEY_ID, &tc) == TC_ERR_TRUNCATED,
          "truncated image refused");
    check(tc_validate(image, 10, pub, TC_KEY_ID, &tc) == TC_ERR_TOO_SHORT, "short image refused");

    body[3] = 'X';
    memcpy(image, body, blen);
    ilen = sign_image(image, blen, seed_a, pub);
    check(tc_validate(image, ilen, pub, TC_KEY_ID, &tc) == TC_ERR_MAGIC, "bad magic refused");
    body[3] = 'E';

    blen = make_body(body, 'E', 2, TC_KEY_ID, 0, 2, entries, sizeof(entries));
    memcpy(image, body, blen);
    ilen = sign_image(image, blen, seed_a, pub);
    check(tc_validate(image, ilen, pub, TC_KEY_ID, &tc) == TC_ERR_VERSION,
          "unknown version refused");

    blen = make_body(body, 'E', TC_VERSION, TC_KEY_ID, 1, 2, entries, sizeof(entries));
    memcpy(image, body, blen);
    ilen = sign_image(image, blen, seed_a, pub);
    check(tc_validate(image, ilen, pub, TC_KEY_ID, &tc) == TC_ERR_LAYOUT,
          "unknown header flags refused");

    blen = make_body(body, 'E', TC_VERSION, TC_KEY_ID, 0, 2, entries, sizeof(entries));
    body[44] = 1;
    memcpy(image, body, blen);
    ilen = sign_image(image, blen, seed_a, pub);
    check(tc_validate(image, ilen, pub, TC_KEY_ID, &tc) == TC_ERR_LAYOUT,
          "nonzero header reserved byte refused");

    blen = make_body(body, 'E', TC_VERSION, TC_KEY_ID, 0, TC_MAX_ENTRIES + 1, NULL, 0);
    memcpy(image, body, TC_HEADER_SIZE);
    ilen = sign_image(image, TC_HEADER_SIZE, seed_a, pub);
    check(tc_validate(image, ilen, pub, TC_KEY_ID, &tc) == TC_ERR_LAYOUT,
          "too many entries refused");

    make_entry(entries + TC_ENTRY_SIZE, 0xa0, TC_HASH_SHA256, 0x80);
    blen = make_body(body, 'E', TC_VERSION, TC_KEY_ID, 0, 2, entries, sizeof(entries));
    memcpy(image, body, blen);
    ilen = sign_image(image, blen, seed_a, pub);
    check(tc_validate(image, ilen, pub, TC_KEY_ID, &tc) == TC_ERR_ENTRY,
          "unknown entry flag refused");

    make_entry(entries + TC_ENTRY_SIZE, 0xa0, 3, 0);
    blen = make_body(body, 'E', TC_VERSION, TC_KEY_ID, 0, 2, entries, sizeof(entries));
    memcpy(image, body, blen);
    ilen = sign_image(image, blen, seed_a, pub);
    check(tc_validate(image, ilen, pub, TC_KEY_ID, &tc) == TC_ERR_ENTRY,
          "unknown entry hash type refused");

    memset(entries + TC_ENTRY_SIZE, 0, TC_ENTRY_SIZE);
    entries[TC_ENTRY_SIZE + 20] = TC_HASH_SHA256;
    blen = make_body(body, 'E', TC_VERSION, TC_KEY_ID, 0, 2, entries, sizeof(entries));
    memcpy(image, body, blen);
    ilen = sign_image(image, blen, seed_a, pub);
    check(tc_validate(image, ilen, pub, TC_KEY_ID, &tc) == TC_ERR_ENTRY, "zero cdhash refused");
}

/* The key ring: the image's key id picks the key; an id not in the ring is refused. */
static void test_key_ring(void)
{
    static const uint8_t seed[32] = {0x9d, 0x61, 0xb1, 0x9d, 0xef, 0xfd, 0x5a, 0x60,
                                     0xba, 0x84, 0x4f, 0xa4, 0x92, 0xec, 0x2c, 0xc4,
                                     0x44, 0x49, 0xc5, 0x69, 0x7b, 0x32, 0x69, 0x19,
                                     0x70, 0x3b, 0xac, 0x03, 0x1c, 0xae, 0x7f, 0x60};
    uint8_t body[TC_HEADER_SIZE + TC_ENTRY_SIZE];
    uint8_t image[TC_HEADER_SIZE + TC_ENTRY_SIZE + TC_SIGNATURE_SIZE];
    uint8_t entries[TC_ENTRY_SIZE], pub[32];
    tc_key_t ring[2];
    tc_validated_t tc;
    size_t blen, ilen;

    make_entry(entries, 0x30, TC_HASH_SHA256, TC_FLAG_PLATFORM);
    blen = make_body(body, 'E', TC_VERSION, TC_BUILD_KEY_ID, 0, 1, entries, sizeof(entries));
    memcpy(image, body, blen);
    ilen = sign_image(image, blen, seed, pub);

    ring[0].key_id = TC_KEY_ID;
    memcpy(ring[0].public_key, tc_production_public_key, 32);
    ring[1].key_id = TC_BUILD_KEY_ID;
    memcpy(ring[1].public_key, pub, 32);
    check(tc_validate_keys(image, ilen, ring, 2, &tc) == TC_OK && tc.entry_count == 1,
          "build-key image accepted by a ring holding the build key");
    check(tc_validate_keys(image, ilen, ring, 1, &tc) == TC_ERR_KEY_ID,
          "build-key image refused by a production-only ring");
    image[TC_HEADER_SIZE] ^= 0x01;
    check(tc_validate_keys(image, ilen, ring, 2, &tc) == TC_ERR_SIGNATURE,
          "tampered build-key image refused by the ring");
    image[TC_HEADER_SIZE] ^= 0x01;
    memcpy(ring[1].public_key, tc_production_public_key, 32);
    check(tc_validate_keys(image, ilen, ring, 2, &tc) == TC_ERR_SIGNATURE,
          "build-key image refused under another key with its id");
    check(tc_validate_keys(image, ilen, NULL, 0, &tc) == TC_ERR_KEY_ID,
          "empty ring refuses everything");
}

/* Entitlements XML reader: a signed blob is untrusted input. */
static uint8_t ent_blob[65536];

static size_t ent_make(const char *xml)
{
    size_t n = strlen(xml);

    ent_blob[0] = 0xfa;
    ent_blob[1] = 0xde;
    ent_blob[2] = 0x71;
    ent_blob[3] = 0x71;
    ent_blob[4] = (uint8_t)((n + 8) >> 24);
    ent_blob[5] = (uint8_t)((n + 8) >> 16);
    ent_blob[6] = (uint8_t)((n + 8) >> 8);
    ent_blob[7] = (uint8_t)(n + 8);
    memcpy(ent_blob + 8, xml, n);
    return n + 8;
}

static int ent_valid(const char *xml)
{
    return entitlements_blob_parse(ent_blob, ent_make(xml)) == ENTITLEMENTS_OK;
}

static int ent_lookup_is(const char *xml, const char *name, int kind, const char *text)
{
    struct entitlement_value v;
    size_t n = ent_make(xml);

    memset(&v, 0, sizeof(v));
    if (entitlements_lookup(ent_blob, n, name, &v) != ENTITLEMENTS_OK || (int)v.kind != kind) {
        return 0;
    }
    if (kind == ENTITLEMENT_KIND_STRING) {
        return v.length == strlen(text) && memcmp(v.text, text, v.length) == 0;
    }
    return 1;
}

static uint64_t ent_now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static size_t ent_make_into(const char *xml, uint8_t *blob)
{
    size_t n = ent_make(xml);

    memcpy(blob, ent_blob, n);
    return n;
}

static uint64_t ent_time_parse(const uint8_t *blob, size_t length, int iterations)
{
    uint64_t best = UINT64_MAX;
    int round;

    for (round = 0; round < 5; round++) {
        uint64_t start = ent_now_ns();
        int i;

        for (i = 0; i < iterations; i++) {
            if (entitlements_blob_parse(blob, length) != ENTITLEMENTS_OK) {
                return 0;
            }
        }
        {
            uint64_t took = ent_now_ns() - start;

            if (took < best) {
                best = took;
            }
        }
    }
    return best;
}

static uint64_t ent_time_hash(const uint8_t *blob, size_t length, int iterations)
{
    uint64_t best = UINT64_MAX;
    int round;

    for (round = 0; round < 5; round++) {
        uint64_t start = ent_now_ns();
        int i;

        for (i = 0; i < iterations; i++) {
            sha512_ctx_t ctx;
            uint8_t hash[64];

            sha512_init(&ctx);
            sha512_update(&ctx, blob, length);
            sha512_final(&ctx, hash);
        }
        {
            uint64_t took = ent_now_ns() - start;

            if (took < best) {
                best = took;
            }
        }
    }
    return best;
}

static void test_entitlements(void)
{
    const char *doc = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                      "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                      "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                      "<plist version=\"1.0\"><!-- c --><dict>"
                      "<key>com.apple.private.true</key><true/>"
                      "<key>com.apple.private.false</key><false/>"
                      "<key>com.apple.private.string</key><string>com.example.id</string>"
                      "<key>com.apple.private.int</key><integer>-42</integer>"
                      "<key>com.apple.private.dict</key><dict><key>a</key><true/></dict>"
                      "<key>com.apple.private.array</key><array><string>x</string><false/></array>"
                      "</dict></plist>";
    const char *truth = "<plist><dict><key>k</key><true/></dict></plist>";
    size_t total;
    int all_bad = 1;

    check(ent_valid(doc), "entitlements: valid plist with prolog, comment and every value kind");
    check(ent_lookup_is(doc, "com.apple.private.true", ENTITLEMENT_KIND_TRUE, NULL),
          "entitlements: lookup true");
    check(ent_lookup_is(doc, "com.apple.private.false", ENTITLEMENT_KIND_FALSE, NULL),
          "entitlements: lookup false");
    check(ent_lookup_is(doc, "com.apple.private.string", ENTITLEMENT_KIND_STRING, "com.example.id"),
          "entitlements: lookup string");
    check(ent_lookup_is(doc, "com.apple.private.dict", ENTITLEMENT_KIND_OTHER, NULL),
          "entitlements: lookup nested dict");
    check(ent_lookup_is(doc, "com.apple.private.array", ENTITLEMENT_KIND_OTHER, NULL),
          "entitlements: lookup array");
    check(entitlements_lookup(ent_blob, ent_make(truth), "missing", NULL) == ENTITLEMENTS_ABSENT,
          "entitlements: missing key is absent");
    check(ent_valid("<dict></dict>"), "entitlements: bare empty dict");

    /* a program with no entitlements blob at all is denied */
    check(entitlements_blob_parse(NULL, 0) == ENTITLEMENTS_INVALID,
          "entitlements: no blob refused");
    check(entitlements_lookup(NULL, 0, "k", NULL) == ENTITLEMENTS_INVALID,
          "entitlements: no blob lookup refused");
    check(entitlements_lookup(ent_blob, 0, "k", NULL) == ENTITLEMENTS_INVALID,
          "entitlements: zero-length blob refused");
    check(entitlements_lookup(ent_blob, ent_make(truth), NULL, NULL) == ENTITLEMENTS_INVALID,
          "entitlements: null key refused");

    /* truncated blobs: every strict prefix is refused */
    total = ent_make(truth);
    for (size_t n = 0; n < total; n++) {
        if (entitlements_blob_parse(ent_blob, n) != ENTITLEMENTS_INVALID) {
            all_bad = 0;
        }
    }
    check(all_bad, "entitlements: every truncated prefix refused");
    check(ent_valid(truth), "entitlements: the whole blob is valid");
    {
        char tail[256];

        snprintf(tail, sizeof(tail), "%sX", truth);
        check(!ent_valid(tail), "entitlements: trailing garbage refused");
    }
    check(!ent_valid("<?xml version=\"1.0\""), "entitlements: unterminated declaration refused");
    check(!ent_valid("<!-- open <dict></dict>"), "entitlements: unterminated comment refused");
    check(!ent_valid("<!DOCTYPE plist [ <!ENTITY x \"y\"> ]><dict></dict>"),
          "entitlements: DOCTYPE internal subset refused");

    /* oversized blobs: header length and whole-blob limits */
    total = ent_make(truth);
    ent_blob[4] = 0;
    ent_blob[5] = 0;
    ent_blob[6] = 0x10;
    ent_blob[7] = 0;
    check(entitlements_blob_parse(ent_blob, total) == ENTITLEMENTS_INVALID,
          "entitlements: length beyond the buffer refused");
    ent_make(truth);
    ent_blob[4] = 0xff;
    ent_blob[5] = 0xff;
    ent_blob[6] = 0xff;
    ent_blob[7] = 0xff;
    check(entitlements_blob_parse(ent_blob, total) == ENTITLEMENTS_INVALID,
          "entitlements: 0xffffffff length refused");
    ent_make(truth);
    ent_blob[4] = 0;
    ent_blob[5] = 0;
    ent_blob[6] = 0;
    ent_blob[7] = 4;
    check(entitlements_blob_parse(ent_blob, total) == ENTITLEMENTS_INVALID,
          "entitlements: length below the header refused");
    {
        static char big[20000];
        size_t n = (size_t)snprintf(big, sizeof(big), "<dict><key>a</key><string>");

        memset(big + n, 'x', ENTITLEMENTS_MAX_TEXT + 1);
        n += ENTITLEMENTS_MAX_TEXT + 1;
        memcpy(big + n, "</string></dict>", 17);
        n += 17;
        big[n] = '\0';
        check(!ent_valid(big), "entitlements: text beyond the limit refused");
        memset(ent_blob, ' ', sizeof(ent_blob));
        memcpy(ent_blob + 8, "<dict></dict>", 13);
        memset(ent_blob + 21, ' ', sizeof(ent_blob) - 21);
        ent_blob[0] = 0xfa;
        ent_blob[1] = 0xde;
        ent_blob[2] = 0x71;
        ent_blob[3] = 0x71;
        ent_blob[4] = (uint8_t)(sizeof(ent_blob) >> 24);
        ent_blob[5] = (uint8_t)(sizeof(ent_blob) >> 16);
        ent_blob[6] = (uint8_t)(sizeof(ent_blob) >> 8);
        ent_blob[7] = (uint8_t)sizeof(ent_blob);
        check(entitlements_blob_parse(ent_blob, sizeof(ent_blob)) == ENTITLEMENTS_INVALID,
              "entitlements: oversized blob refused");
    }
    check(ent_valid("<dict><key>a</key><string>&amp;</string></dict>"),
          "entitlements: &amp; entity accepted");
    check(ent_lookup_is(
              "<dict><key>a</key><string>a&amp;b&lt;&gt;&quot;&apos;&#65;&#x42;</string></dict>",
              "a", ENTITLEMENT_KIND_STRING, "a&b<>\"'AB"),
          "entitlements: predefined and numeric entities decoded");
    check(!ent_valid("<dict><key>a</key><string>&nope;</string></dict>"),
          "entitlements: unknown entity refused");
    check(!ent_valid("<dict><key>a</key><string>&#0;</string></dict>"),
          "entitlements: NUL character reference refused");
    check(!ent_valid("<dict><key>a</key><string>x&amp</string></dict>"),
          "entitlements: unterminated entity refused");

    /* valid plists written by plutil: one element kind must not deny the file */
    {
        const char *whole = "<plist version=\"1.0\"><dict>"
                            "<key>ok</key><true/>"
                            "<key>arr</key><array/>"
                            "<key>dct</key><dict/>"
                            "<key>s</key><string/>"
                            "<key>lt</key><true></true>"
                            "<key>lf</key><false></false>"
                            "<key>d</key><data>AAEC+w==</data>"
                            "<key>r</key><real>-1.5e3</real>"
                            "<key>dt</key><date>2026-01-02T03:04:05Z</date>"
                            "<key>t</key><string>fish &amp; chips</string>"
                            "</dict></plist>";

        check(ent_valid(whole), "entitlements: every valid plist value kind accepted");
        check(ent_lookup_is(whole, "ok", ENTITLEMENT_KIND_TRUE, NULL),
              "entitlements: other kinds do not deny an entitlement");
        check(ent_lookup_is(whole, "s", ENTITLEMENT_KIND_STRING, ""),
              "entitlements: self-closing string is the empty string");
        check(ent_lookup_is(whole, "t", ENTITLEMENT_KIND_STRING, "fish & chips"),
              "entitlements: entity in a string value decoded");
        check(ent_lookup_is(whole, "d", ENTITLEMENT_KIND_OTHER, NULL) &&
                  ent_lookup_is(whole, "dt", ENTITLEMENT_KIND_OTHER, NULL),
              "entitlements: data and date look up as other");
        check(!ent_valid("<dict><key>a</key><data>***</data></dict>"),
              "entitlements: non-base64 data refused");
        check(!ent_valid("<dict><key>a</key><integer>x</integer></dict>"),
              "entitlements: non-numeric integer still refused");
    }

    /* truncated XML reaches the parser: the header length matches the cut text,
     * so the header check passes and parse_document must refuse each prefix */
    {
        const char *partial = "<dict><key>a</key><true/></dict>";
        size_t length = strlen(partial);
        int all_cut_bad = 1;

        for (size_t cut = 1; cut < length; cut++) {
            char piece[64];

            memcpy(piece, partial, cut);
            piece[cut] = '\0';
            if (ent_valid(piece)) {
                all_cut_bad = 0;
            }
        }
        check(all_cut_bad, "entitlements: truncated XML refused by the parser");
    }

    /* string query: equality is on the decoded value */
    {
        const char *xml = "<dict><key>s</key><string>a&amp;b</string>"
                          "<key>t</key><true/></dict>";
        size_t n = ent_make(xml);

        check(entitlements_string_equals(ent_blob, n, "s", "a&b") == ENTITLEMENTS_OK,
              "entitlements: string query matches the decoded value");
        check(entitlements_string_equals(ent_blob, n, "s", "a&amp;b") == ENTITLEMENTS_ABSENT,
              "entitlements: string query compares decoded bytes");
        check(entitlements_string_equals(ent_blob, n, "s", "other") == ENTITLEMENTS_ABSENT,
              "entitlements: string query refuses another value");
        check(entitlements_string_equals(ent_blob, n, "t", "true") == ENTITLEMENTS_ABSENT,
              "entitlements: string query refuses a boolean");
        check(entitlements_string_equals(ent_blob, n, "missing", "x") == ENTITLEMENTS_ABSENT,
              "entitlements: string query refuses a missing key");
        check(entitlements_string_equals(NULL, 0, "s", "a&b") == ENTITLEMENTS_INVALID,
              "entitlements: string query refuses a missing blob");
    }

    /* deeply nested blobs */
    {
        static char deep[20000];

        for (int containers = 14; containers <= 16; containers++) {
            size_t at = (size_t)snprintf(deep, sizeof(deep), "<dict><key>a</key>");

            for (int i = 0; i < containers; i++) {
                memcpy(deep + at, "<array>", 7);
                at += 7;
            }
            memcpy(deep + at, "<true/>", 7);
            at += 7;
            for (int i = 0; i < containers; i++) {
                memcpy(deep + at, "</array>", 8);
                at += 8;
            }
            memcpy(deep + at, "</dict>", 8);
            at += 8;
            deep[at] = '\0';
            int expect = (1 + containers) <= (int)ENTITLEMENTS_MAX_DEPTH;
            int got = ent_valid(deep);

            check(got == expect, containers == 14 ? "entitlements: nesting at the limit accepted"
                                 : containers == 15
                                     ? "entitlements: nesting within the limit accepted"
                                     : "entitlements: nesting beyond the limit refused");
        }
        size_t at = (size_t)snprintf(deep, sizeof(deep), "<dict><key>a</key>");

        for (int i = 0; i < 800; i++) {
            memcpy(deep + at, "<array>", 7);
            at += 7;
        }
        for (int i = 0; i < 800; i++) {
            memcpy(deep + at, "</array>", 8);
            at += 8;
        }
        memcpy(deep + at, "</dict>", 8);
        at += 8;
        deep[at] = '\0';
        check(!ent_valid(deep), "entitlements: 800-deep nesting refused");
    }

    /* duplicate keys and syntax */
    check(!ent_valid("<dict><key>a</key><true/><key>a</key><false/></dict>"),
          "entitlements: duplicate top-level key refused");
    check(
        !ent_valid("<dict><key>a</key><dict><key>b</key><true/><key>b</key><true/></dict></dict>"),
        "entitlements: duplicate nested key refused");
    check(
        !ent_valid("<dict><key>a</key><dict><key>b</key><true/></dict><key>a</key><true/></dict>"),
        "entitlements: duplicate after nested dict refused");
    check(ent_valid("<dict><key>a</key><true/><key>b</key><true/></dict>"),
          "entitlements: distinct keys accepted");
    check(!ent_valid("<dict><key></key><true/></dict>"), "entitlements: empty key refused");
    check(!ent_valid("<dict><key>a</key></dict>"), "entitlements: key without value refused");
    check(!ent_valid("<dict><key>a</key><true></dict>"), "entitlements: unclosed true tag refused");
    check(!ent_valid("<dict><key>a</key><true/></plist></dict>"),
          "entitlements: mismatched close tag refused");
    check(!ent_valid("<dict><key>a</key><bogus/></dict>"), "entitlements: unknown element refused");
    check(!ent_valid("<dict><key>a</key><integer/></dict>"),
          "entitlements: self-closing integer refused");
    check(!ent_valid("<dict><key>a</key><integer>x</integer></dict>"),
          "entitlements: non-numeric integer refused");
    check(!ent_valid("<dict><key>a</key><true/><true/></dict>"),
          "entitlements: value without key refused");
    check(!ent_valid("<dict><key>a</key><integer></integer></dict>"),
          "entitlements: empty integer refused");

    /* key count limit */
    {
        static char many[8192];
        size_t at = (size_t)snprintf(many, sizeof(many), "<dict>");

        for (unsigned i = 0; i < ENTITLEMENTS_MAX_KEYS; i++) {
            at += (size_t)snprintf(many + at, sizeof(many) - at, "<key>k%u</key><true/>", i);
        }
        memcpy(many + at, "</dict>", 8);
        at += 8;
        many[at] = '\0';
        check(ent_valid(many), "entitlements: key count at the limit accepted");
        at -= 8;
        snprintf(many + at, sizeof(many) - at, "<key>extra</key><true/></dict>");
        check(!ent_valid(many), "entitlements: one key over the limit refused");
    }

    /* Duplicate detection is linear: 256 keys must not scale like a quadratic
     * scan (which took 2.8 ms for 256 keys). The same run prints one query's
     * parse cost and one hash of the same blob for the caching decision. */
    {
        static const char *const typical =
            "<dict><key>com.apple.private.true</key><true/>"
            "<key>com.apple.private.string</key><string>com.example.id</string></dict>";
        static char small_doc[1024];
        static char large_doc[8192];
        static uint8_t small_blob[2048];
        static uint8_t large_blob[16384];
        static uint8_t typical_blob[256];
        size_t at;
        size_t small_len;
        size_t large_len;
        size_t typical_len;
        uint64_t small_ns;
        uint64_t large_ns;
        uint64_t typical_ns;
        uint64_t hash_ns;
        unsigned i;

        at = (size_t)snprintf(small_doc, sizeof(small_doc), "<dict>");
        for (i = 0; i < 16; i++) {
            at += (size_t)snprintf(small_doc + at, sizeof(small_doc) - at, "<key>k%u</key><true/>",
                                   i);
        }
        at += (size_t)snprintf(small_doc + at, sizeof(small_doc) - at, "</dict>");
        at = (size_t)snprintf(large_doc, sizeof(large_doc), "<dict>");
        for (i = 0; i < ENTITLEMENTS_MAX_KEYS; i++) {
            at += (size_t)snprintf(large_doc + at, sizeof(large_doc) - at, "<key>k%u</key><true/>",
                                   i);
        }
        at += (size_t)snprintf(large_doc + at, sizeof(large_doc) - at, "</dict>");
        small_len = ent_make_into(small_doc, small_blob);
        large_len = ent_make_into(large_doc, large_blob);
        typical_len = ent_make_into(typical, typical_blob);
        small_ns = ent_time_parse(small_blob, small_len, 200);
        large_ns = ent_time_parse(large_blob, large_len, 200);
        typical_ns = ent_time_parse(typical_blob, typical_len, 500);
        hash_ns = ent_time_hash(typical_blob, typical_len, 500);
        printf("entitlements: 200 parses of 16 keys %llu ns, of 256 keys %llu ns\n",
               (unsigned long long)small_ns, (unsigned long long)large_ns);
        printf("entitlements: 500 queries: parse %llu ns, sha512 of the blob %llu ns\n",
               (unsigned long long)typical_ns, (unsigned long long)hash_ns);
        check(small_ns > 0 && large_ns > 0 && large_ns <= small_ns * 64u,
              "entitlements: 256-key duplicate check is linear");
    }
}

/* Deterministic mutation fuzz, run under the sanitizers above. */
static void test_entitlements_fuzz(void)
{
    static const char seed_xml[] =
        "<plist version=\"1.0\"><dict>"
        "<key>com.apple.private.true</key><true/>"
        "<key>com.apple.private.string</key><string>com.example.id</string>"
        "<key>com.apple.private.array</key><array><integer>7</integer>"
        "<dict><key>a</key><false/></dict></array>"
        "</dict></plist>";
    uint8_t seed[sizeof(seed_xml) + 8];
    uint8_t buf[4096];
    size_t seed_len = strlen(seed_xml);
    uint32_t state = 0x12345678u;
    int iterations = 4000;
    int bad = 0;

    memcpy(seed,
           (const uint8_t[]){0xfa, 0xde, 0x71, 0x71, (uint8_t)((seed_len + 8) >> 24),
                             (uint8_t)((seed_len + 8) >> 16), (uint8_t)((seed_len + 8) >> 8),
                             (uint8_t)(seed_len + 8)},
           8);
    memcpy(seed + 8, seed_xml, seed_len);
    for (int i = 0; i < iterations; i++) {
        struct entitlement_value v;
        size_t size;
        int parsed, looked_up;

        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        size = sizeof(seed) + (state % 64u);
        if (size > sizeof(buf)) {
            size = sizeof(buf);
        }
        memcpy(buf, seed, sizeof(seed));
        for (size_t j = sizeof(seed); j < size; j++) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            buf[j] = (uint8_t)state;
        }
        for (unsigned flips = 0; flips < 1 + (state % 8u); flips++) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            buf[state % size] = (uint8_t)(state >> 8);
        }
        if (state % 3u == 0) {
            size = state % (size + 1u);
        }
        parsed = entitlements_blob_parse(buf, size);
        looked_up = entitlements_lookup(buf, size, "com.apple.private.true", &v);
        if ((parsed != ENTITLEMENTS_OK && parsed != ENTITLEMENTS_INVALID) ||
            (looked_up != ENTITLEMENTS_OK && looked_up != ENTITLEMENTS_ABSENT &&
             looked_up != ENTITLEMENTS_INVALID) ||
            (looked_up == ENTITLEMENTS_ABSENT && parsed != ENTITLEMENTS_OK) ||
            (looked_up == ENTITLEMENTS_OK &&
             (parsed != ENTITLEMENTS_OK || v.kind == 0 ||
              (v.kind == ENTITLEMENT_KIND_STRING && v.length > ENTITLEMENTS_MAX_TEXT)))) {
            bad++;
        }
    }
    check(bad == 0, "entitlements: 4000 fuzz iterations agree with the invariants");
}

/* The policy's copies of xnu's flags are xnu's. */
static void test_flag_values(void)
{
    check(
        SIGNATURE_CS_VALID == CS_VALID && SIGNATURE_CS_ADHOC == CS_ADHOC &&
            SIGNATURE_CS_GET_TASK_ALLOW == CS_GET_TASK_ALLOW &&
            SIGNATURE_CS_FORCED_LV == CS_FORCED_LV && SIGNATURE_CS_HARD == CS_HARD &&
            SIGNATURE_CS_KILL == CS_KILL && SIGNATURE_CS_CHECK_EXPIRATION == CS_CHECK_EXPIRATION &&
            SIGNATURE_CS_RESTRICT == CS_RESTRICT && SIGNATURE_CS_ENFORCEMENT == CS_ENFORCEMENT &&
            SIGNATURE_CS_REQUIRE_LV == CS_REQUIRE_LV && SIGNATURE_CS_RUNTIME == CS_RUNTIME &&
            SIGNATURE_CS_LINKER_SIGNED == CS_LINKER_SIGNED &&
            SIGNATURE_CS_PLATFORM_BINARY == CS_PLATFORM_BINARY && SIGNATURE_CS_SIGNED == CS_SIGNED,
        "policy: the code signing flag values are xnu's");
}

static uint32_t signature_flags(signature_trust_t trust, uint32_t signed_flags, int entitlements,
                                int disable_lv, int get_task_allow, int *accepted)
{
    struct signature_facts facts = {
        .trust = trust,
        .signed_flags = signed_flags,
        .entitlements = entitlements != 0,
        .disable_library_validation = disable_lv != 0,
        .get_task_allow = get_task_allow != 0,
    };
    uint32_t flags = 0xffffffffu;

    *accepted = signature_policy_flags(&facts, &flags);
    return flags;
}

/* Docs/design/CODESIGN-ENFORCEMENT.md section 2, row by row. */
static void test_signature_policy(void)
{
    const uint32_t enforced = CS_VALID | CS_SIGNED | CS_ENFORCEMENT | CS_KILL | CS_HARD;
    const uint32_t in = CS_VALID | CS_ADHOC;
    uint32_t flags;
    int ok;

    flags = signature_flags(SIGNATURE_TRUST_PLATFORM, in, 0, 0, 0, &ok);
    check(ok && flags == (enforced | CS_ADHOC | CS_REQUIRE_LV | CS_PLATFORM_BINARY),
          "signature: platform code is enforced, validates its libraries, is platform");
    flags = signature_flags(SIGNATURE_TRUST_PLATFORM, in, 1, 1, 1, &ok);
    check(ok && flags == (enforced | CS_ADHOC | CS_REQUIRE_LV | CS_PLATFORM_BINARY),
          "signature: no entitlement takes library validation from platform code or "
          "makes it debuggable");
    flags = signature_flags(SIGNATURE_TRUST_USER, in, 0, 0, 0, &ok);
    check(ok && flags == (enforced | CS_ADHOC),
          "signature: a trusted program is enforced and is not platform");
    flags = signature_flags(SIGNATURE_TRUST_USER, in, 1, 0, 0, &ok);
    check(ok && flags == (enforced | CS_ADHOC | CS_REQUIRE_LV),
          "signature: a program with entitlements validates its libraries");
    flags = signature_flags(SIGNATURE_TRUST_USER, in | CS_RUNTIME, 0, 0, 0, &ok);
    check(ok && flags == (enforced | CS_ADHOC | CS_RUNTIME | CS_REQUIRE_LV),
          "signature: the runtime flag validates libraries");
    flags = signature_flags(SIGNATURE_TRUST_USER, in | CS_RUNTIME, 1, 1, 0, &ok);
    check(ok && flags == (enforced | CS_ADHOC | CS_RUNTIME),
          "signature: disable-library-validation is honoured for a trusted program");
    flags = signature_flags(SIGNATURE_TRUST_USER, in, 1, 0, 1, &ok);
    check(ok && flags == (enforced | CS_ADHOC | CS_REQUIRE_LV | CS_GET_TASK_ALLOW),
          "signature: get-task-allow marks a trusted program debuggable");
    flags =
        signature_flags(SIGNATURE_TRUST_USER, in | CS_RESTRICT | CS_LINKER_SIGNED, 0, 0, 0, &ok);
    check(ok && flags == (enforced | CS_ADHOC | CS_RESTRICT | CS_LINKER_SIGNED),
          "signature: the signer's restricting flags are kept");
    /* A signer cannot ask for less, or for what only the policy gives. */
    flags = signature_flags(SIGNATURE_TRUST_USER,
                            CS_ADHOC | CS_PLATFORM_BINARY | CS_GET_TASK_ALLOW | CS_INSTALLER |
                                CS_DEBUGGED | CS_ENTITLEMENTS_VALIDATED | CS_DEV_CODE |
                                CS_EXEC_SET_HARD | CS_NVRAM_UNRESTRICTED | CS_DATAVAULT_CONTROLLER,
                            0, 0, 0, &ok);
    check(ok && flags == (enforced | CS_ADHOC),
          "signature: flags only the policy gives are not taken from the signer");
    flags = signature_flags(SIGNATURE_TRUST_USER, 0, 0, 0, 0, &ok);
    check(ok && flags == enforced,
          "signature: valid, signed, enforcement, kill and hard do not depend on the signer");

    flags = signature_flags(SIGNATURE_TRUST_NONE, in, 0, 0, 0, &ok);
    check(!ok, "signature: local code whose entitlements were not judged is refused");
    check(!signature_policy_flags(NULL, &flags), "signature: no facts, no answer");
}

static uint32_t local_flags(uint32_t signed_flags, int enforce, int disable_lv, int get_task_allow,
                            int *accepted)
{
    struct signature_facts facts = {
        .trust = SIGNATURE_TRUST_NONE,
        .signed_flags = signed_flags,
        .local_entitlements = true,
        .enforce_local = enforce != 0,
        .entitlements = true,
        .disable_library_validation = disable_lv != 0,
        .get_task_allow = get_task_allow != 0,
    };
    uint32_t flags = 0xffffffffu;

    *accepted = signature_policy_flags(&facts, &flags);
    return flags;
}

/* ADR-800: a signature that no trust cache names. */
static void test_local_signature(void)
{
    const uint32_t held = CS_VALID | CS_SIGNED | CS_KILL;
    const uint32_t enforced = held | CS_ENFORCEMENT | CS_HARD;
    struct signature_facts facts = {.trust = SIGNATURE_TRUST_NONE};
    uint32_t flags = 0;
    int ok;

    flags = local_flags(CS_ADHOC, 1, 0, 0, &ok);
    check(ok && flags == (enforced | CS_ADHOC), "local: arm64 enforces every signature");
    flags = local_flags(CS_ADHOC | CS_LINKER_SIGNED, 0, 0, 0, &ok);
    check(ok && flags == (held | CS_ADHOC | CS_LINKER_SIGNED),
          "local: x86_64 holds a program to the pages it signed, and no more");
    for (int enforce = 0; enforce < 2; enforce++) {
        flags = local_flags(CS_ADHOC | CS_RUNTIME, enforce, 0, 0, &ok);
        check(ok && flags == (enforced | CS_ADHOC | CS_RUNTIME | CS_REQUIRE_LV),
              "local: the runtime flag enforces and validates libraries on both");
        flags = local_flags(CS_ADHOC | CS_RUNTIME, enforce, 1, 0, &ok);
        check(ok && flags == (enforced | CS_ADHOC | CS_RUNTIME),
              "local: disable-library-validation is honoured");
    }
    flags = local_flags(CS_ADHOC, 1, 0, 1, &ok);
    check(ok && flags == (enforced | CS_ADHOC | CS_GET_TASK_ALLOW), "local: get-task-allow");
    flags = local_flags(0, 1, 0, 0, &ok);
    check(ok && flags == enforced, "local: a certificate signature is one of these");
    flags = local_flags(CS_ADHOC | CS_PLATFORM_BINARY | CS_INSTALLER | CS_DEBUGGED, 1, 0, 0, &ok);
    check(ok && flags == (enforced | CS_ADHOC),
          "local: the signer makes nothing part of the system");
    check(!signature_policy_flags(&facts, &flags),
          "local: entitlements that did not pass the gate refuse the signature");
}

static exec_answer_t exec_of(signature_trust_t trust, uint32_t blob_flags, uint32_t process_flags)
{
    struct exec_facts facts = {
        .names_signature = true,
        .has_signature = true,
        .own_slice = true,
        .trust = trust,
        .blob_flags = blob_flags,
        .process_flags = process_flags,
    };

    return signature_policy_exec(&facts);
}

static void test_exec_policy(void)
{
    const uint32_t held = CS_VALID | CS_SIGNED | CS_KILL;
    const uint32_t enforced = held | CS_ENFORCEMENT | CS_HARD;
    struct exec_facts facts = {.run_unsigned = true};

    check(exec_of(SIGNATURE_TRUST_PLATFORM, enforced, enforced) == EXEC_ALLOWED &&
              exec_of(SIGNATURE_TRUST_USER, enforced, enforced) == EXEC_ALLOWED,
          "exec: trusted code runs enforced");
    check(exec_of(SIGNATURE_TRUST_USER, held, held) == EXEC_NOT_LOADED,
          "exec: and not without enforcement");
    check(exec_of(SIGNATURE_TRUST_NONE, held, held) == EXEC_ALLOWED &&
              exec_of(SIGNATURE_TRUST_NONE, enforced, enforced) == EXEC_ALLOWED,
          "exec: local code runs with the flags of its signature");
    check(exec_of(SIGNATURE_TRUST_NONE, enforced, held) == EXEC_NOT_LOADED &&
              exec_of(SIGNATURE_TRUST_NONE, held, 0) == EXEC_NOT_LOADED,
          "exec: and not with fewer");
    check(exec_of(SIGNATURE_TRUST_NONE, held & ~(uint32_t)CS_VALID, held) == EXEC_NOT_LOADED,
          "exec: a signature that is no longer valid runs nothing");

    check(signature_policy_exec(&facts) == EXEC_ALLOWED, "exec: x86_64 runs an unsigned program");
    facts.run_unsigned = false;
    check(signature_policy_exec(&facts) == EXEC_UNSIGNED, "exec: arm64 does not");
    facts.run_unsigned = true;
    facts.names_signature = true;
    check(signature_policy_exec(&facts) == EXEC_REFUSED,
          "exec: a program whose signature was refused is not an unsigned one");
    facts.names_signature = false;
    facts.has_signature = true;
    check(signature_policy_exec(&facts) == EXEC_OTHER, "exec: the signature of another slice");
    check(signature_policy_exec(NULL) == EXEC_REFUSED, "exec: no facts, no answer");

    check(signature_policy_jit(enforced, SIGNATURE_TRUST_USER, true) &&
              !signature_policy_jit(enforced, SIGNATURE_TRUST_USER, false) &&
              !signature_policy_jit(enforced, SIGNATURE_TRUST_PLATFORM, false),
          "jit: trusted code needs the entitlement");
    check(signature_policy_jit(enforced, SIGNATURE_TRUST_NONE, false) &&
              !signature_policy_jit(enforced | CS_RUNTIME, SIGNATURE_TRUST_NONE, false) &&
              signature_policy_jit(enforced | CS_RUNTIME, SIGNATURE_TRUST_NONE, true),
          "jit: local code needs it with the runtime flag only");
    check(signature_policy_jit(0, SIGNATURE_TRUST_NONE, false), "jit: an unsigned program");
}

/* One DER element around the n bytes at body; returns its length. */
static size_t der_wrap(uint8_t *out, uint8_t tag, const uint8_t *body, size_t n)
{
    size_t at = 0;

    out[at++] = tag;
    if (n >= 0x100) {
        out[at++] = 0x82;
        out[at++] = (uint8_t)(n >> 8);
    }
    else if (n >= 0x80) {
        out[at++] = 0x81;
    }
    out[at++] = (uint8_t)n;
    memcpy(out + at, body, n);
    return at + n;
}

/* A DER blob with count pairs: keys[i] and the element values[i]. */
struct der_value {
    const char *key;
    const uint8_t *value;
    size_t length;
};

static size_t der_make(uint8_t *out, const struct der_value *values, size_t count)
{
    static uint8_t pairs[4096], pair[2048], text[1024], body[4200];
    size_t at = 0;
    size_t n;

    for (size_t i = 0; i < count; i++) {
        n = der_wrap(pair, 0x0c, (const uint8_t *)values[i].key, strlen(values[i].key));
        memcpy(pair + n, values[i].value, values[i].length);
        n = der_wrap(text, 0x30, pair, n + values[i].length);
        memcpy(pairs + at, text, n);
        at += n;
    }
    memcpy(body, "\x02\x01\x01", 3);
    n = 3 + der_wrap(body + 3, 0xb0, pairs, at);
    n = 8 + der_wrap(out + 8, 0x70, body, n);
    put32(out, 0x7271defau); /* fade7172 */
    out[4] = 0;
    out[5] = 0;
    out[6] = (uint8_t)(n >> 8);
    out[7] = (uint8_t)n;
    return n;
}

#define PLIST(body) "<plist version=\"1.0\"><dict>" body "</dict></plist>"
#define ALLOW_JIT "com.apple.security.cs.allow-jit"
#define GROUPS "com.apple.security.application-groups"
#define DER(key, bytes)                                                                            \
    {                                                                                              \
        key, (const uint8_t *)(bytes), sizeof(bytes) - 1                                           \
    }

static entitlements_gate_t gate_xml(const char *xml)
{
    return entitlements_gate(ent_blob, ent_make(xml), NULL, 0);
}

static entitlements_gate_t gate_both(const char *xml, const struct der_value *values, size_t count)
{
    static uint8_t der[8192];
    size_t n = der_make(der, values, count);

    return entitlements_gate(ent_blob, ent_make(xml), der, n);
}

static void test_gate_keys(void)
{
    static const char *const free_to_sign[] = {
        "com.apple.security.get-task-allow",
        "com.apple.security.cs.allow-jit",
        "com.apple.security.cs.allow-unsigned-executable-memory",
        "com.apple.security.cs.allow-dyld-environment-variables",
        "com.apple.security.cs.disable-library-validation",
        "com.apple.security.cs.disable-executable-page-protection",
        "com.apple.security.cs.debugger",
        "com.apple.security.app-sandbox",
        "com.apple.security.network.client",
    };
    static const char *const others[] = {
        "task_for_pid-allow",
        "com.apple.private.security.no-sandbox",
        "com.apple.private.cs.debugger",
        "com.apple.application-identifier",
        "com.apple.security.cs.allow-jit ",
        "com.apple.security.cs.allow-ji",
        "com.apple.security.cs.Allow-jit",
        "com.apple.security.",
        "com.apple.security.unknown",
        "com.apple.rootless.install",
        "platform-application",
        "org.example.key",
        "",
    };
    char xml[512];

    for (size_t i = 0; i < sizeof(free_to_sign) / sizeof(free_to_sign[0]); i++) {
        snprintf(xml, sizeof(xml), PLIST("<key>%s</key><true/>"), free_to_sign[i]);
        check(gate_xml(xml) == ENTITLEMENTS_GATE_PASSED, free_to_sign[i]);
    }
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        snprintf(xml, sizeof(xml), PLIST("<key>" ALLOW_JIT "</key><true/><key>%s</key><true/>"),
                 others[i]);
        check(gate_xml(xml) != ENTITLEMENTS_GATE_PASSED, others[i]);
        snprintf(xml, sizeof(xml), PLIST("<key>%s</key><false/>"), others[i]);
        check(gate_xml(xml) != ENTITLEMENTS_GATE_PASSED, others[i]);
    }
    check(!entitlements_key_free(NULL, 0) && !entitlements_key_free(ALLOW_JIT, 5),
          "gate: part of a key is not the key");
}

static void test_gate_form(void)
{
    static char big[20000];
    size_t n;

    check(entitlements_gate(NULL, 0, NULL, 0) == ENTITLEMENTS_GATE_PASSED, "gate: no entitlements");
    check(gate_xml(PLIST("")) == ENTITLEMENTS_GATE_PASSED, "gate: an empty dictionary");
    check(gate_xml(PLIST("<key>" ALLOW_JIT "</key><true/><key>" ALLOW_JIT "</key><true/>")) ==
              ENTITLEMENTS_GATE_MALFORMED,
          "gate: a key given twice");
    check(gate_xml(PLIST("<key>" ALLOW_JIT "</key><dict><key>a</key><true/></dict>")) ==
              ENTITLEMENTS_GATE_MALFORMED,
          "gate: a dictionary as a value");
    check(gate_xml(PLIST("<key>" GROUPS "</key><array><data>AAAA</data></array>")) ==
              ENTITLEMENTS_GATE_MALFORMED,
          "gate: data in an array");
    check(gate_xml(PLIST("<key>" ALLOW_JIT "</key>")) == ENTITLEMENTS_GATE_MALFORMED,
          "gate: a key without a value");
    check(gate_xml(PLIST("<string>" ALLOW_JIT "</string><true/>")) == ENTITLEMENTS_GATE_MALFORMED,
          "gate: a key that is not a key");
    check(gate_xml(PLIST("<key>" ALLOW_JIT "</key><true/>") "x") == ENTITLEMENTS_GATE_MALFORMED,
          "gate: bytes after the document");
    n = ent_make(PLIST("<key>" ALLOW_JIT "</key><true/>"));
    check(entitlements_gate(ent_blob, n - 1, NULL, 0) == ENTITLEMENTS_GATE_MALFORMED &&
              entitlements_gate(ent_blob, 0, NULL, 0) == ENTITLEMENTS_GATE_MALFORMED,
          "gate: a cut blob");
    memset(big, ' ', sizeof(big) - 1);
    memcpy(big, "<plist version=\"1.0\"><dict>", 27);
    memcpy(big + sizeof(big) - 16, "</dict></plist>", 16);
    check(gate_xml(big) == ENTITLEMENTS_GATE_MALFORMED, "gate: a blob over the limit");
}

static void test_gate_der(void)
{
    /* As codesign on macOS 26 wrote it, for get-task-allow. */
    static const char apple[] =
        "fade717200000037702d020101b02830260c21636f6d2e6170706c652e73656375726974792e6765742d"
        "7461736b2d616c6c6f770101ff";
    static const char xml[] = PLIST("<key>com.apple.security.get-task-allow</key><true/>");
    static const char jit[] = PLIST("<key>" ALLOW_JIT "</key><true/>");
    const struct der_value yes[] = {DER(ALLOW_JIT, "\x01\x01\xff")};
    const struct der_value no[] = {DER(ALLOW_JIT, "\x01\x01\x00")};
    const struct der_value one[] = {DER(ALLOW_JIT, "\x01\x01\x01")};
    const struct der_value text[] = {DER(ALLOW_JIT, "\x0c\x04true")};
    const struct der_value twice[] = {DER(ALLOW_JIT, "\x01\x01\xff"),
                                      DER(ALLOW_JIT, "\x01\x01\xff")};
    const struct der_value more[] = {DER(ALLOW_JIT, "\x01\x01\xff"),
                                     DER("task_for_pid-allow", "\x01\x01\xff")};
    const struct der_value groups[] = {DER(GROUPS, "\x30\x06\x0c\x01"
                                                   "a"
                                                   "\x0c\x01"
                                                   "b")};
    const struct der_value fewer[] = {DER(GROUPS, "\x30\x03\x0c\x01"
                                                  "a")};
    static const char list[] =
        PLIST("<key>" GROUPS "</key><array><string>a</string><string>b</string></array>");
    static const struct {
        const char *text;
        const char *der;
        size_t length;
        int same;
    } numbers[] = {
        {"0", "\x02\x01\x00", 3, 1},
        {"127", "\x02\x01\x7f", 3, 1},
        {"128", "\x02\x02\x00\x80", 4, 1},
        {"-1", "\x02\x01\xff", 3, 1},
        {"-128", "\x02\x01\x80", 3, 1},
        {"255", "\x02\x01\xff", 3, 0},
        {"1", "\x02\x02\x00\x01", 4, 0},
        {"1", "\x02\x01\x02", 3, 0},
        {"9223372036854775807", "\x02\x08\x7f\xff\xff\xff\xff\xff\xff\xff", 10, 1},
        {"9223372036854775808", "\x02\x08\x80\x00\x00\x00\x00\x00\x00\x00", 10, 0},
        {"-9223372036854775808", "\x02\x08\x80\x00\x00\x00\x00\x00\x00\x00", 10, 1},
    };
    static uint8_t der[8192];
    uint8_t was;
    size_t n = (sizeof(apple) - 1) / 2;
    size_t length;
    int refused = 1;

    hex2(apple, der, n);
    length = ent_make(xml);
    check(entitlements_gate(ent_blob, length, der, n) == ENTITLEMENTS_GATE_PASSED,
          "der: what codesign writes agrees");
    check(entitlements_gate(NULL, 0, der, n) == ENTITLEMENTS_GATE_DISAGREE, "der: DER alone");
    /* No cut and no changed byte of it says the same. */
    for (size_t i = 0; i < n; i++) {
        uint8_t *cut = malloc(i + 1);

        memcpy(cut, der, i);
        refused &= entitlements_gate(ent_blob, length, cut, i) != ENTITLEMENTS_GATE_PASSED;
        free(cut);
        was = der[i];
        for (unsigned v = 0; v < 256; v++) {
            if (v != was) {
                der[i] = (uint8_t)v;
                refused &= entitlements_gate(ent_blob, length, der, n) != ENTITLEMENTS_GATE_PASSED;
            }
        }
        der[i] = was;
    }
    check(refused, "der: every cut and every changed byte is refused");

    check(gate_both(jit, yes, 1) == ENTITLEMENTS_GATE_PASSED, "der: the same key and value");
    check(gate_both(jit, no, 1) == ENTITLEMENTS_GATE_DISAGREE, "der: another value");
    check(gate_both(jit, one, 1) == ENTITLEMENTS_GATE_DISAGREE, "der: a boolean that is not DER");
    check(gate_both(jit, text, 1) == ENTITLEMENTS_GATE_DISAGREE, "der: another type");
    check(gate_both(jit, twice, 2) == ENTITLEMENTS_GATE_DISAGREE, "der: a key twice");
    check(gate_both(jit, more, 2) == ENTITLEMENTS_GATE_DISAGREE, "der: a key the XML has not");
    check(gate_both(jit, more + 1, 1) == ENTITLEMENTS_GATE_DISAGREE, "der: another key");
    check(gate_both(PLIST(""), yes, 1) == ENTITLEMENTS_GATE_DISAGREE, "der: an empty XML form");
    check(gate_both(jit, yes, 0) == ENTITLEMENTS_GATE_DISAGREE, "der: an empty DER form");
    check(gate_both(list, groups, 1) == ENTITLEMENTS_GATE_PASSED, "der: an array");
    check(gate_both(list, fewer, 1) == ENTITLEMENTS_GATE_DISAGREE, "der: a shorter array");
    check(gate_both(PLIST("<key>" GROUPS "</key><array><string>a</string></array>"), groups, 1) ==
              ENTITLEMENTS_GATE_DISAGREE,
          "der: a longer array");
    for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++) {
        struct der_value value = {ALLOW_JIT, (const uint8_t *)numbers[i].der, numbers[i].length};
        char document[256];

        snprintf(document, sizeof(document), PLIST("<key>" ALLOW_JIT "</key><integer>%s</integer>"),
                 numbers[i].text);
        check((gate_both(document, &value, 1) == ENTITLEMENTS_GATE_PASSED) == numbers[i].same,
              numbers[i].text);
    }
}

/* Docs/design/CODESIGN-ENFORCEMENT.md section 3. */
static void test_library_policy(void)
{
    const uint32_t plain = CS_VALID | CS_SIGNED | CS_ENFORCEMENT | CS_KILL | CS_HARD;

    check(signature_policy_library(0, 0, 0, SIGNATURE_TRUST_NONE) == LIBRARY_ALLOWED,
          "library: the kernel's own process is not judged");
    check(signature_policy_library(plain, 0, 0, SIGNATURE_TRUST_NONE) == LIBRARY_UNSIGNED,
          "library: an unsigned file is not code under enforcement");
    check(signature_policy_library(CS_VALID | CS_SIGNED | CS_KILL, 0, 0, SIGNATURE_TRUST_NONE) ==
              LIBRARY_ALLOWED,
          "library: an unsigned file loads where pages are not enforced");
    check(signature_policy_library(CS_SIGNED | CS_REQUIRE_LV, 0, 0, SIGNATURE_TRUST_NONE) ==
                  LIBRARY_UNSIGNED &&
              signature_policy_library(CS_SIGNED, 1, 0, SIGNATURE_TRUST_NONE) == LIBRARY_UNSIGNED,
          "library: but not where libraries are validated");
    check(signature_policy_library(plain, 0, 1, SIGNATURE_TRUST_NONE) == LIBRARY_ALLOWED,
          "library: an ad hoc library loads without library validation");
    check(signature_policy_library(plain | CS_REQUIRE_LV, 0, 1, SIGNATURE_TRUST_NONE) ==
              LIBRARY_UNTRUSTED,
          "library: and not with it");
    check(signature_policy_library(plain | CS_FORCED_LV, 0, 1, SIGNATURE_TRUST_NONE) ==
              LIBRARY_UNTRUSTED,
          "library: nor when it is forced");
    check(signature_policy_library(plain | CS_REQUIRE_LV, 0, 0, SIGNATURE_TRUST_NONE) ==
              LIBRARY_UNSIGNED,
          "library: unsigned with library validation");
    check(signature_policy_library(plain | CS_REQUIRE_LV, 0, 1, SIGNATURE_TRUST_USER) ==
              LIBRARY_ALLOWED,
          "library: a trusted library passes library validation");
    check(signature_policy_library(plain | CS_REQUIRE_LV, 0, 1, SIGNATURE_TRUST_PLATFORM) ==
              LIBRARY_ALLOWED,
          "library: a platform library passes library validation");
    check(signature_policy_library(plain | CS_REQUIRE_LV, 1, 1, SIGNATURE_TRUST_USER) ==
              LIBRARY_NOT_PLATFORM,
          "library: a platform process loads platform code only");
    check(signature_policy_library(plain, 1, 1, SIGNATURE_TRUST_NONE) == LIBRARY_UNTRUSTED,
          "library: a platform process validates even if its flag was lost");
    check(signature_policy_library(plain | CS_REQUIRE_LV, 1, 1, SIGNATURE_TRUST_PLATFORM) ==
              LIBRARY_ALLOWED,
          "library: platform code loads into a platform process");
    check(strstr(signature_policy_library_message(LIBRARY_UNTRUSTED),
                 "library load disallowed by system policy") != NULL &&
              strstr(signature_policy_library_message(LIBRARY_NOT_PLATFORM),
                     "library load disallowed by system policy") != NULL &&
              strstr(signature_policy_library_message(LIBRARY_UNSIGNED), "no code signature") !=
                  NULL,
          "library: each refusal has its message");
}

/* Docs/design/CODESIGN-ENFORCEMENT.md section 6: exception messages. */
static void test_exception_policy(void)
{
    static const uint8_t one[EXCEPTION_PARTY_PROGRAM_BYTES] = {1, 2, 3, 4, 5, 6, 7, 0xff};
    static const uint8_t other[EXCEPTION_PARTY_PROGRAM_BYTES] = {1, 2, 3, 4, 5, 6, 8, 0xff};
    const uint64_t local = EXCEPTION_PARTY_LOCAL;
    const uint64_t runtime = EXCEPTION_PARTY_LOCAL | EXCEPTION_PARTY_RUNTIME;
    /* Who may throw and who may have set the port; every pair is checked. */
    const struct {
        const char *name;
        uint64_t party;
        int program;  /* 0: none known */
        int debugger; /* hears everything */
        int heard;    /* by everyone */
    } parties[] = {
        {"trusted", signature_policy_exception_party(one, 0), 1, 0, 0},
        {"another trusted", signature_policy_exception_party(other, 0), 2, 0, 0},
        {"trusted, runtime", signature_policy_exception_party(one, EXCEPTION_PARTY_RUNTIME), 1, 0,
         0},
        {"trusted, debuggable", signature_policy_exception_party(other, EXCEPTION_PARTY_DEBUGGABLE),
         2, 0, 1},
        {"a debugger", signature_policy_exception_party(other, EXCEPTION_PARTY_DEBUGGER), 2, 1, 0},
        {"the kernel", signature_policy_exception_party(NULL, EXCEPTION_PARTY_DEBUGGER), 0, 1, 0},
        {"local", signature_policy_exception_party(one, local), 1, 0, 1},
        {"local, runtime", signature_policy_exception_party(one, runtime), 1, 0, 0},
        {"another local, runtime", signature_policy_exception_party(other, runtime), 2, 0, 0},
        {"local, runtime, debuggable",
         signature_policy_exception_party(other, runtime | EXCEPTION_PARTY_DEBUGGABLE), 2, 0, 1},
        {"local that says it is a debugger",
         signature_policy_exception_party(one, runtime | EXCEPTION_PARTY_DEBUGGER), 1, 0, 0},
        {"unsigned", signature_policy_exception_party(NULL, local), 0, 0, 1},
        {"nothing known", 0, 0, 0, 0},
    };
    const size_t count = sizeof(parties) / sizeof(parties[0]);
    char name[128];

    for (size_t t = 0; t < count; t++) {
        for (size_t r = 0; r < count; r++) {
            int want = parties[t].heard || parties[r].debugger ||
                       (parties[t].program != 0 && parties[t].program == parties[r].program);

            snprintf(name, sizeof(name), "exception: of %s to %s", parties[t].name,
                     parties[r].name);
            check(signature_policy_exception(parties[t].party, parties[r].party) == want, name);
        }
    }
    check(
        (signature_policy_exception_party(one, ~(uint64_t)0) & ~(uint64_t)EXCEPTION_PARTY_FACTS) ==
            (signature_policy_exception_party(one, 0) & ~(uint64_t)EXCEPTION_PARTY_FACTS),
        "exception: the facts do not touch the program");
}

static uint64_t dyld_flags(uint32_t cs_flags, int valid, int setugid, int platform, int allow,
                           uint64_t input)
{
    struct dyld_policy_process process = {
        .cs_flags = cs_flags,
        .valid = valid != 0,
        .setugid = setugid != 0,
        .platform = platform != 0,
        .allow_environment = allow != 0,
    };

    return dyld_policy_flags(&process, input);
}

/* Docs/design/CODESIGN-ENFORCEMENT.md section 5: every flag, in every kind of process. */
static void test_dyld_policy(void)
{
    const uint32_t plain = CS_VALID | CS_SIGNED | CS_ENFORCEMENT | CS_KILL | CS_HARD;
    static const struct {
        uint64_t flag;
        const char *name;
        int development; /* an unrestricted program */
        int validated;   /* library validation or the runtime flag */
        int environment; /* the same with allow-dyld-environment-variables */
        int platform;
    } flags[] = {
        {DYLD_ALLOW_AT_PATH, "AT_PATH", 1, 1, 1, 1},
        {DYLD_ALLOW_PATH_VARS, "PATH_VARS", 1, 0, 1, 0},
        {DYLD_ALLOW_CUSTOM_SHARED_CACHE, "CUSTOM_SHARED_CACHE", 1, 0, 0, 0},
        {DYLD_ALLOW_FALLBACK_PATHS, "FALLBACK_PATHS", 1, 0, 1, 0},
        {DYLD_ALLOW_PRINT_VARS, "PRINT_VARS", 1, 0, 1, 0},
        {DYLD_ALLOW_FAILED_LIBRARY_INSERTION, "FAILED_LIBRARY_INSERTION", 1, 0, 0, 0},
        {DYLD_ALLOW_LIBRARY_INTERPOSING, "LIBRARY_INTERPOSING", 1, 0, 0, 0},
        {DYLD_ALLOW_EMBEDDED_VARS, "EMBEDDED_VARS", 1, 1, 1, 0},
        {DYLD_ALLOW_DEVELOPMENT_VARS, "DEVELOPMENT_VARS", 1, 0, 1, 0},
        {DYLD_ALLOW_LIBSYSTEM_OVERRIDE, "LIBSYSTEM_OVERRIDE", 1, 0, 0, 0},
    };
    static const uint32_t validated[] = {CS_REQUIRE_LV, CS_FORCED_LV, CS_RUNTIME};
    char name[128];
    uint64_t all = 0;

    for (size_t i = 0; i < sizeof(flags) / sizeof(flags[0]); i++) {
        uint64_t flag = flags[i].flag;

        all |= flag;
        snprintf(name, sizeof(name), "dyld: %s in an unrestricted program", flags[i].name);
        check(((dyld_flags(plain, 1, 0, 0, 0, 0) & flag) != 0) == flags[i].development, name);
        for (size_t j = 0; j < sizeof(validated) / sizeof(validated[0]); j++) {
            snprintf(name, sizeof(name), "dyld: %s with validated libraries (%#x)", flags[i].name,
                     validated[j]);
            check(((dyld_flags(plain | validated[j], 1, 0, 0, 0, 0) & flag) != 0) ==
                      flags[i].validated,
                  name);
            snprintf(name, sizeof(name), "dyld: %s with the environment entitlement (%#x)",
                     flags[i].name, validated[j]);
            check(((dyld_flags(plain | validated[j], 1, 0, 0, 1, 0) & flag) != 0) ==
                      flags[i].environment,
                  name);
        }
        snprintf(name, sizeof(name), "dyld: %s in a platform binary", flags[i].name);
        check(((dyld_flags(plain | CS_REQUIRE_LV, 1, 0, 1, 1, 0) & flag) != 0) == flags[i].platform,
              name);
        snprintf(name, sizeof(name), "dyld: %s in a restricted process", flags[i].name);
        check((dyld_flags(plain, 1, 1, 0, 1, 0) & flag) == 0 &&
                  (dyld_flags(plain | CS_RESTRICT, 1, 0, 0, 1, 0) & flag) == 0 &&
                  (dyld_flags(plain, 1, 0, 0, 1, DYLD_INPUT_HAS_RESTRICT_SEGMENT) & flag) == 0 &&
                  (dyld_flags(plain, 0, 0, 0, 1, 0) & flag) == 0,
              name);
    }
    check(all == DYLD_ALLOW_ALL && dyld_flags(plain, 1, 0, 0, 0, 0) == DYLD_ALLOW_ALL,
          "dyld: the ten flags are all there is");
    check(dyld_flags(plain, 1, 0, 0, 1, DYLD_INPUT_IN_SIMULATOR | DYLD_INPUT_IS_ENCRYPTED) ==
              DYLD_ALLOW_ALL,
          "dyld: the other inputs restrict nothing");
    check(dyld_policy_flags(NULL, 0) == 0, "dyld: no process, no flag");
    /* dyld prunes DYLD_* only without these three (DyldProcessConfig.cpp). */
    check((dyld_flags(plain | CS_RUNTIME, 1, 0, 0, 0, 0) &
           (DYLD_ALLOW_PRINT_VARS | DYLD_ALLOW_PATH_VARS | DYLD_ALLOW_CUSTOM_SHARED_CACHE)) == 0 &&
              (dyld_flags(plain | CS_REQUIRE_LV, 1, 0, 1, 0, 0) &
               (DYLD_ALLOW_PRINT_VARS | DYLD_ALLOW_PATH_VARS | DYLD_ALLOW_CUSTOM_SHARED_CACHE)) ==
                  0,
          "dyld: validated and platform processes have DYLD_* pruned");
}

int main(void)
{
    test_crypto();
    test_trustcache();
    test_key_ring();
    test_entitlements();
    test_entitlements_fuzz();
    test_flag_values();
    test_signature_policy();
    test_local_signature();
    test_exec_policy();
    test_gate_keys();
    test_gate_form();
    test_gate_der();
    test_library_policy();
    test_exception_policy();
    test_dyld_policy();
    printf("image4: %d passed, %d failed\n", checks - failures, failures);
    return failures == 0 ? 0 : 1;
}
