/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * X25519 against RFC 7748:
 *  - section 5.2's two scalar-multiplication examples (the scalar, the u
 *    coordinate and the resulting u coordinate are all public);
 *  - section 6.1's Alice/Bob private and public keys and both directions of
 *    the shared secret;
 *  - the iterated test of section 5.2 after 1 and after 1000 iterations (the
 *    1,000,000-iteration step is skipped: it takes minutes, not a second);
 *  - the all-zero output from a low-order point, and its detection;
 *  - the scalar clamp, by changing exactly the bits clamping discards and
 *    expecting the same public key;
 *  - the masking of the point's top bit, by setting it and expecting the same
 *    shared secret.
 */

#include <corecrypto/cccurve25519.h>

#include <stdio.h>
#include <string.h>

#define EXPECTED_CHECKS 21

static int failed;
static int passed;

static unsigned char nibble(char c)
{
    return (c <= '9') ? (unsigned char)(c - '0') : (unsigned char)(c - 'a' + 10);
}

static void unhex(const char *text, unsigned char out[32])
{
    for (size_t i = 0; i < 32; i++) {
        out[i] = (unsigned char)(nibble(text[2 * i]) << 4 | nibble(text[2 * i + 1]));
    }
}

static void tohex(const unsigned char in[32], char out[65])
{
    static const char digits[] = "0123456789abcdef";

    for (size_t i = 0; i < 32; i++) {
        out[2 * i] = digits[in[i] >> 4];
        out[2 * i + 1] = digits[in[i] & 0xf];
    }
    out[64] = 0;
}

static void expect_hex(const char *what, const char *want, const unsigned char got[32])
{
    char text[65];

    tohex(got, text);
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

/* RFC 7748 section 5.2: two X25519(scalar, u) examples. */
static void test_mul_vectors(void)
{
    unsigned char k[32], u[32], out[32];

    unhex("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4", k);
    unhex("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c", u);
    expect_true("5.2 case 1: returns 0", ccx25519(out, k, u) == 0);
    expect_hex("5.2 case 1: output",
               "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552", out);

    unhex("4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d", k);
    unhex("e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493", u);
    expect_true("5.2 case 2: returns 0", ccx25519(out, k, u) == 0);
    expect_hex("5.2 case 2: output",
               "95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957", out);
}

/* RFC 7748 section 6.1: Alice and Bob's keys and their shared secret. */
static void test_dh(void)
{
    unsigned char alice_priv[32], alice_pub[32], bob_priv[32], bob_pub[32];
    unsigned char out[32], pub[32];

    unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", alice_priv);
    unhex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", bob_priv);
    unhex("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", alice_pub);
    unhex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", bob_pub);

    expect_true("6.1 Alice: returns 0", ccx25519_base(pub, alice_priv) == 0);
    expect_hex("6.1 Alice public key",
               "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", pub);

    expect_true("6.1 Bob: returns 0", ccx25519_base(pub, bob_priv) == 0);
    expect_hex("6.1 Bob public key",
               "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", pub);

    expect_true("6.1 Alice side: returns 0", ccx25519(out, alice_priv, bob_pub) == 0);
    expect_hex("6.1 shared secret (Alice)",
               "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", out);

    expect_true("6.1 Bob side: returns 0", ccx25519(out, bob_priv, alice_pub) == 0);
    expect_hex("6.1 shared secret (Bob)",
               "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", out);
}

/* RFC 7748 section 5.2: k, u = X25519(k, u), k with k = u = base point. */
static void iterated(unsigned count, unsigned char k[32])
{
    unsigned char u[32], out[32];

    memset(k, 0, 32);
    k[0] = 9;
    memcpy(u, k, 32);
    for (unsigned i = 0; i < count; i++) {
        ccx25519(out, k, u);
        memcpy(u, k, 32);
        memcpy(k, out, 32);
    }
}

static void test_iterated(void)
{
    unsigned char k[32];

    iterated(1, k);
    expect_hex("5.2 iterated 1: output",
               "422c8e7a6227d7bca1350b3e2bb7279f7897b87bb6854b783c60e80311ae3079", k);

    iterated(1000, k);
    expect_hex("5.2 iterated 1000: output",
               "684cf59ba83309552800ef566f2f4d3c1c3887c49360e3875f2eb94d99532c51", k);
}

/* A low-order point collapses to the all-zero output; that must be detectable. */
static void test_low_order(void)
{
    unsigned char priv[32], zero[32], one[32], out[32];

    unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", priv);
    memset(zero, 0, sizeof(zero));
    memset(one, 0, sizeof(one));
    one[0] = 1;

    expect_true("low order: zero point returns 0", ccx25519(out, priv, zero) == 0);
    expect_hex("low order: zero point gives all-zero output",
               "0000000000000000000000000000000000000000000000000000000000000000", out);
    expect_true("low order: all-zero output is detected", ccx25519_verify_zero(out) == 1);

    ccx25519(out, priv, one);
    expect_true("low order: u = 1 also gives all-zero", ccx25519_verify_zero(out) == 1);

    {
        unsigned char bob_pub[32], alice_priv[32];

        unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", alice_priv);
        unhex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", bob_pub);
        ccx25519(out, alice_priv, bob_pub);
        expect_true("low order: a real shared secret is not flagged zero",
                    ccx25519_verify_zero(out) == 0);
    }
}

/* Changing exactly the clamped-away bits must not change the public key. */
static void test_clamp_and_mask(void)
{
    unsigned char alice_priv[32], alice_pub[32], bob_pub[32], variant[32], out[32];

    unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", alice_priv);
    unhex("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", alice_pub);
    unhex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", bob_pub);

    memcpy(variant, alice_priv, 32);
    variant[0] |= 0x07;  /* the low three bits the clamp clears */
    variant[31] |= 0x80; /* the top bit the clamp clears */
    ccx25519_base(out, variant);
    expect_hex("clamp: first and last byte bits ignored",
               "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", out);

    memcpy(variant, bob_pub, 32);
    variant[31] |= 0x80; /* section 5: the point's top bit is masked */
    ccx25519(out, alice_priv, variant);
    expect_hex("point top bit: masked before the ladder",
               "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", out);
}

int main(void)
{
    test_mul_vectors();
    test_dh();
    test_iterated();
    test_low_order();
    test_clamp_and_mask();

    if (passed + failed != EXPECTED_CHECKS) {
        fprintf(stderr, "  expected %d checks, ran %d\n", EXPECTED_CHECKS, passed + failed);
        failed++;
    }
    printf("libcc_kext_x25519: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
