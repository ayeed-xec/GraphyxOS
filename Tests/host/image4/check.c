/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host checks for the GRAPHYX trust cache format and Ed25519 verification.
 * RFC 8032 vectors come from the RFC; SHA-512("abc") is the FIPS 180-4 example.
 * The test signs with its own seed through the test-only signer.
 */
#include <stdint.h>
#include <stdio.h>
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

/* Of this process only: on a busy machine the clock also counts what others do. */
static uint64_t ent_now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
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

static uint32_t signature_flags(signature_trust_t trust, uint32_t signed_flags, int library,
                                int entitlements, int disable_lv, int get_task_allow, int *accepted)
{
    struct signature_facts facts = {
        .trust = trust,
        .signed_flags = signed_flags,
        .for_library = library != 0,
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

    flags = signature_flags(SIGNATURE_TRUST_PLATFORM, in, 0, 0, 0, 0, &ok);
    check(ok && flags == (enforced | CS_ADHOC | CS_REQUIRE_LV | CS_PLATFORM_BINARY),
          "signature: platform code is enforced, validates its libraries, is platform");
    flags = signature_flags(SIGNATURE_TRUST_PLATFORM, in, 0, 1, 1, 1, &ok);
    check(ok && flags == (enforced | CS_ADHOC | CS_REQUIRE_LV | CS_PLATFORM_BINARY),
          "signature: no entitlement takes library validation from platform code or "
          "makes it debuggable");
    flags = signature_flags(SIGNATURE_TRUST_USER, in, 0, 0, 0, 0, &ok);
    check(ok && flags == (enforced | CS_ADHOC),
          "signature: a trusted program is enforced and is not platform");
    flags = signature_flags(SIGNATURE_TRUST_USER, in, 0, 1, 0, 0, &ok);
    check(ok && flags == (enforced | CS_ADHOC | CS_REQUIRE_LV),
          "signature: a program with entitlements validates its libraries");
    flags = signature_flags(SIGNATURE_TRUST_USER, in | CS_RUNTIME, 0, 0, 0, 0, &ok);
    check(ok && flags == (enforced | CS_ADHOC | CS_RUNTIME | CS_REQUIRE_LV),
          "signature: the runtime flag validates libraries");
    flags = signature_flags(SIGNATURE_TRUST_USER, in | CS_RUNTIME, 0, 1, 1, 0, &ok);
    check(ok && flags == (enforced | CS_ADHOC | CS_RUNTIME),
          "signature: disable-library-validation is honoured for a trusted program");
    flags = signature_flags(SIGNATURE_TRUST_USER, in, 0, 1, 0, 1, &ok);
    check(ok && flags == (enforced | CS_ADHOC | CS_REQUIRE_LV | CS_GET_TASK_ALLOW),
          "signature: get-task-allow marks a trusted program debuggable");
    flags =
        signature_flags(SIGNATURE_TRUST_USER, in | CS_RESTRICT | CS_LINKER_SIGNED, 0, 0, 0, 0, &ok);
    check(ok && flags == (enforced | CS_ADHOC | CS_RESTRICT | CS_LINKER_SIGNED),
          "signature: the signer's restricting flags are kept");
    /* A signer cannot ask for less, or for what only the policy gives. */
    flags = signature_flags(SIGNATURE_TRUST_USER,
                            CS_ADHOC | CS_PLATFORM_BINARY | CS_GET_TASK_ALLOW | CS_INSTALLER |
                                CS_DEBUGGED | CS_ENTITLEMENTS_VALIDATED | CS_DEV_CODE |
                                CS_EXEC_SET_HARD | CS_NVRAM_UNRESTRICTED | CS_DATAVAULT_CONTROLLER,
                            0, 0, 0, 0, &ok);
    check(ok && flags == (enforced | CS_ADHOC),
          "signature: flags only the policy gives are not taken from the signer");
    flags = signature_flags(SIGNATURE_TRUST_USER, 0, 0, 0, 0, 0, &ok);
    check(ok && flags == enforced,
          "signature: valid, signed, enforcement, kill and hard do not depend on the signer");

    flags = signature_flags(SIGNATURE_TRUST_NONE, in, 0, 0, 0, 0, &ok);
    check(!ok, "signature: exec of code in no trust cache is refused");
    flags = signature_flags(SIGNATURE_TRUST_NONE, in, 0, 1, 1, 1, &ok);
    check(!ok, "signature: entitlements do not make unknown code acceptable");
    flags = signature_flags(SIGNATURE_TRUST_NONE, CS_VALID, 1, 0, 0, 0, &ok);
    check(!ok,
          "signature: a library signature that is not ad hoc and in no trust cache is refused");
    flags = signature_flags(SIGNATURE_TRUST_NONE, in | CS_RUNTIME | CS_KILL, 1, 1, 0, 1, &ok);
    check(ok && flags == (CS_VALID | CS_SIGNED | CS_ADHOC),
          "signature: an ad hoc library in no trust cache is attached with no accepted flag");
    check((flags & (CS_ENFORCEMENT | CS_KILL | CS_HARD)) == 0,
          "signature: so exec, which requires them, cannot run it");
    check(!signature_policy_flags(NULL, &flags), "signature: no facts, no answer");
}

/* Docs/design/CODESIGN-ENFORCEMENT.md section 3. */
static void test_library_policy(void)
{
    const uint32_t plain = CS_VALID | CS_SIGNED | CS_ENFORCEMENT | CS_KILL | CS_HARD;

    check(signature_policy_library(0, 0, 0, SIGNATURE_TRUST_NONE) == LIBRARY_ALLOWED,
          "library: the kernel's own process is not judged");
    check(signature_policy_library(plain, 0, 0, SIGNATURE_TRUST_NONE) == LIBRARY_UNSIGNED,
          "library: an unsigned file is not code in any process");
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
    static const uint8_t one[EXCEPTION_PARTY_CDHASH_BYTES] = {1, 2, 3, 4, 5, 6, 7, 0xff};
    static const uint8_t other[EXCEPTION_PARTY_CDHASH_BYTES] = {1, 2, 3, 4, 5, 6, 8, 0xff};
    const uint64_t plain = signature_policy_exception_party(one, false, false);
    const uint64_t else_plain = signature_policy_exception_party(other, false, false);
    const uint64_t debuggable = signature_policy_exception_party(other, true, false);
    const uint64_t debugger = signature_policy_exception_party(other, false, true);
    const uint64_t kernel = signature_policy_exception_party(NULL, false, true);

    check((plain & EXCEPTION_PARTY_FACTS) == 0 && plain != 0 && plain != else_plain,
          "exception: a party is its program, and the facts have bits of their own");
    check((debuggable & EXCEPTION_PARTY_FACTS) == EXCEPTION_PARTY_DEBUGGABLE &&
              (debugger & EXCEPTION_PARTY_FACTS) == EXCEPTION_PARTY_DEBUGGER,
          "exception: each fact is its bit");
    check(signature_policy_exception(plain, plain), "exception: a program hears its own");
    check(!signature_policy_exception(plain, else_plain),
          "exception: one program does not hear another");
    check(!signature_policy_exception(else_plain, plain), "exception: nor the other way");
    check(signature_policy_exception(debuggable, plain),
          "exception: a program that may be debugged is heard by any");
    check(!signature_policy_exception(plain, debuggable),
          "exception: which gives it nothing over others");
    check(signature_policy_exception(plain, debugger), "exception: a debugger hears any program");
    check(signature_policy_exception(plain, kernel), "exception: the kernel's ports hear any");
    check(!signature_policy_exception(plain, 0) && !signature_policy_exception(0, plain) &&
              !signature_policy_exception(0, 0),
          "exception: nothing known, nothing sent");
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
    test_library_policy();
    test_exception_policy();
    test_dyld_policy();
    printf("image4: %d passed, %d failed\n", checks - failures, failures);
    return failures == 0 ? 0 : 1;
}
