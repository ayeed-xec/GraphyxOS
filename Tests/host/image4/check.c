/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host checks for the GRAPHYX trust cache format and Ed25519 verification.
 * RFC 8032 vectors come from the RFC; SHA-512("abc") is the FIPS 180-4 example.
 * The test signs with its own seed through the test-only signer.
 */
#include <stdio.h>
#include <string.h>

#include "ed25519.h"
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

int main(void)
{
    test_crypto();
    test_trustcache();
    test_key_ring();
    printf("image4: %d passed, %d failed\n", checks - failures, failures);
    return failures == 0 ? 0 : 1;
}
