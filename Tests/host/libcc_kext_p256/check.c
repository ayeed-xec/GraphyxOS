/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NIST P-256 (secp256r1) in Kernel/libcc_kext against published vectors:
 *
 *   RFC 6979 A.2.5, P-256 with SHA-256   - the deterministic r and s for the
 *                                          messages "sample" and "test"
 *   SEC 2 / FIPS 186-5                   - the generator and [2]G
 *
 * plus the properties the header promises: key derivation from random bytes and
 * its zero-scalar rule, an ECDH agreement both directions, a signature made by
 * OpenSSL verifying here, and every rejection ccec.h documents (a scalar out of
 * range, a public key off the curve or with a coordinate >= p, r or s zero or
 * >= n, a tampered hash, a tampered signature, the wrong key).
 */

#include <corecrypto/ccp256.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int passed;
static int failed;

static void check(int ok, const char *what)
{
    if (ok) {
        passed++;
    }
    else {
        failed++;
        printf("FAIL %s\n", what);
    }
}

static int unhex(const char *hex, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        int hi, lo;

        if (hex[2 * i] == '\0' || hex[2 * i + 1] == '\0') {
            return -1;
        }
        hi = hex[2 * i] >= 'a' ? hex[2 * i] - 'a' + 10 : hex[2 * i] - '0';
        lo = hex[2 * i + 1] >= 'a' ? hex[2 * i + 1] - 'a' + 10 : hex[2 * i + 1] - '0';
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

/* The curve constants, as bytes, so the test states them itself. */
static const char *const P_HEX = "ffffffff00000001000000000000000000000000ffffffffffffffffffffffff";
static const char *const N_HEX = "ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551";
static const char *const GX_HEX =
    "6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296";
static const char *const GY_HEX =
    "4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5";
static const char *const G2X_HEX =
    "7cf27b188d034f7e8a52380304b51ac3c08969e277f21b35a60b48fc47669978";
static const char *const G2Y_HEX =
    "07775510db8ed040293d9ac69f7430dbba7dade63ce982299e04b79d227873d1";

/* RFC 6979 A.2.5: the P-256 key, and the SHA-256 nonce, r and s per message. */
static const char *const RFC_KEY_HEX =
    "c9afa9d845ba75166b5c215767b1d6934e50c3db36e89b127b8a622b120f6721";
static const char *const RFC_PUB_X =
    "60fed4ba255a9d31c961eb74c6356d68c049b8923b61fa6ce669622e60f29fb6";
static const char *const RFC_PUB_Y =
    "7903fe1008b8bc99a41ae9e95628bc64f2f1b20c2d7e9f5177a3c294d4462299";
static const char *const RFC_SAMPLE_HASH =
    "af2bdbe1aa9b6ec1e2ade1d694f41fc71a831d0268e9891562113d8a62add1bf";
static const char *const RFC_SAMPLE_R =
    "efd48b2aacb6a8fd1140dd9cd45e81d69d2c877b56aaf991c34d0ea84eaf3716";
static const char *const RFC_SAMPLE_S =
    "f7cb1c942d657c41d436c7a1b6e29f65f3e900dbb9aff4064dc4ab2f843acda8";
static const char *const RFC_TEST_HASH =
    "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08";
static const char *const RFC_TEST_R =
    "f1abb023518351cd71d881567b1ea663ed3efcf6c5132b354f28d3b0b7d38367";
static const char *const RFC_TEST_S =
    "019f4113742a2b14bd25926b49c649155f267e60d3814b4c0cc84250e46f0083";

/* A fixed ECDH pair, both sides generated with OpenSSL 3.5.5. */
static const char *const ECDH_A_HEX =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
static const char *const ECDH_A_PUB_X =
    "d8cd12ea5c67f2f8a00c1124893edcfa6754c4d6cede6be13bdf2295c810a97f";
static const char *const ECDH_A_PUB_Y =
    "a5a89d2d2a360c0ca9a4d6c7c9ed4b28d3e199d6627f2e696d689c310a5b0f48";
static const char *const ECDH_B_HEX =
    "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";
static const char *const ECDH_B_PUB_X =
    "557b119063cf7ca9f131b4c4e36917e9b2c53f9799a2007e7bfec044be1ed541";
static const char *const ECDH_B_PUB_Y =
    "04197a1dc8a7f1430b8778c2904d448c7654b9dbb19d7190e49fe271537ca49e";
static const char *const ECDH_SHARED =
    "ea02474f30463aec881615af76abb4d32f982066fc37576a15e7bfc395921ff2";

/* A signature over the RFC key and hash made by OpenSSL (random k). */
static const char *const OPENSSL_HASH =
    "b93be5967d086a2a0bef5778ec69022584e213c2dc32e7ccc89c93c5dd672916";
static const char *const OPENSSL_R =
    "c9b3adb0e9df344fe2fe9205a7fb34ad1ba2f4511240170d6d32c18fee695e48";
static const char *const OPENSSL_S =
    "f6f8d03f62a15c50c634606208802e7fe6c46ee3d9c0e84de7beb08145054313";

static uint32_t rng_state = 0x243f6a88u;

static uint32_t rng_next(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

static void rng_bytes(uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (i % 4 == 0) {
            rng_state ^= 0x9e3779b9u;
        }
        out[i] = (uint8_t)(rng_next() >> 24);
    }
}

static int eq_hex(const uint8_t *got, const char *hex, size_t n)
{
    uint8_t want[64];

    if (unhex(hex, want, n) != 0) {
        return 0;
    }
    return memcmp(got, want, n) == 0;
}

int main(void)
{
    uint8_t pub[CCEC_P256_PUBKEY_NBYTES];
    uint8_t priv[CCEC_P256_PRIVKEY_NBYTES];
    uint8_t random32[CCEC_P256_PRIVKEY_NBYTES];
    uint8_t r[32], s[32], r2[32], s2[32];
    uint8_t hash[32], tampered[32], nonce[32];
    uint8_t shared1[32], shared2[32];
    uint8_t pub_a[64], pub_b[64];
    uint8_t priv_a[32], priv_b[32];
    uint8_t bad[64];

    check(ccec_p256_pubkey_nbytes() == 64, "pubkey nbytes is 64");
    check(ccec_p256_privkey_nbytes() == 32, "privkey nbytes is 32");

    /* [1]G and [2]G: the ladder agrees with the published points. */
    memset(random32, 0, 32);
    random32[31] = 1;
    check(ccp256_keygen(pub, priv, random32) == 0, "keygen scalar 1");
    check(eq_hex(pub, GX_HEX, 32) && eq_hex(pub + 32, GY_HEX, 32), "keygen scalar 1 is G");
    check(eq_hex(priv, "0000000000000000000000000000000000000000000000000000000000000001", 32),
          "keygen scalar 1 privkey");

    memset(random32, 0, 32);
    random32[31] = 2;
    check(ccp256_keygen(pub, priv, random32) == 0, "keygen scalar 2");
    check(eq_hex(pub, G2X_HEX, 32) && eq_hex(pub + 32, G2Y_HEX, 32), "keygen scalar 2 is 2G");

    /* A random value equal to n reduces to zero and is replaced by one. */
    check(unhex(N_HEX, random32, 32) == 0, "n decodes");
    check(ccp256_keygen(pub, priv, random32) == 0, "keygen scalar n");
    check(eq_hex(priv, "0000000000000000000000000000000000000000000000000000000000000001", 32),
          "keygen n reduces to one");
    check(eq_hex(pub, GX_HEX, 32), "keygen n yields G");

    /* ECDH against the fixed pair, both directions. */
    check(unhex(ECDH_A_HEX, priv_a, 32) == 0, "ecdh priv a decodes");
    check(unhex(ECDH_B_HEX, priv_b, 32) == 0, "ecdh priv b decodes");
    check(unhex(ECDH_A_PUB_X, pub_a, 32) == 0 && unhex(ECDH_A_PUB_Y, pub_a + 32, 32) == 0,
          "ecdh pub a decodes");
    check(unhex(ECDH_B_PUB_X, pub_b, 32) == 0 && unhex(ECDH_B_PUB_Y, pub_b + 32, 32) == 0,
          "ecdh pub b decodes");

    check(ccp256_ecdh(shared1, pub_b, priv_a) == 0, "ecdh a with pub b");
    check(eq_hex(shared1, ECDH_SHARED, 32), "ecdh shared secret");
    check(ccp256_ecdh(shared2, pub_a, priv_b) == 0, "ecdh b with pub a");
    check(memcmp(shared1, shared2, 32) == 0, "ecdh agrees both ways");

    /* ECDH rejections. */
    memset(priv, 0, 32);
    check(ccp256_ecdh(shared1, pub_b, priv) != 0, "ecdh rejects zero scalar");
    check(unhex(N_HEX, priv, 32) == 0, "n decodes again");
    check(ccp256_ecdh(shared1, pub_b, priv) != 0, "ecdh rejects the scalar n");
    memset(priv, 0xff, 32);
    check(ccp256_ecdh(shared1, pub_b, priv) != 0, "ecdh rejects a scalar above n");

    memset(bad, 0, 64);
    check(ccp256_ecdh(shared1, bad, priv_a) != 0, "ecdh rejects (0,0)");
    check(unhex(P_HEX, bad, 32) == 0, "p decodes");
    memset(bad + 32, 0, 32);
    check(ccp256_ecdh(shared1, bad, priv_a) != 0, "ecdh rejects x = p");
    check(unhex(ECDH_B_PUB_X, bad, 32) == 0 && unhex(ECDH_B_PUB_Y, bad + 32, 32) == 0,
          "ecdh pub decodes");
    bad[63] ^= 0x01;
    check(ccp256_ecdh(shared1, bad, priv_a) != 0, "ecdh rejects an off-curve point");

    /* RFC 6979 A.2.5 with SHA-256: the deterministic signature, byte for byte. */
    check(unhex(RFC_KEY_HEX, priv, 32) == 0, "rfc key decodes");
    check(unhex(RFC_SAMPLE_HASH, hash, 32) == 0, "sample hash decodes");
    check(ccp256_ecdsa_sign(r, s, hash, priv, NULL) == 0, "sign sample");
    check(eq_hex(r, RFC_SAMPLE_R, 32), "rfc6979 sample r");
    check(eq_hex(s, RFC_SAMPLE_S, 32), "rfc6979 sample s");

    check(unhex(RFC_TEST_HASH, hash, 32) == 0, "test hash decodes");
    check(ccp256_ecdsa_sign(r2, s2, hash, priv, NULL) == 0, "sign test");
    check(eq_hex(r2, RFC_TEST_R, 32), "rfc6979 test r");
    check(eq_hex(s2, RFC_TEST_S, 32), "rfc6979 test s");

    /* Signing twice is the same signature: the nonce is deterministic. */
    check(ccp256_ecdsa_sign(r, s, hash, priv, NULL) == 0, "sign test again");
    check(memcmp(r, r2, 32) == 0 && memcmp(s, s2, 32) == 0, "signing is deterministic");

    /* Verification of the RFC signatures under the RFC public key. */
    check(unhex(RFC_PUB_X, pub, 32) == 0 && unhex(RFC_PUB_Y, pub + 32, 32) == 0,
          "rfc pubkey decodes");
    check(ccp256_ecdsa_verify(r2, s2, hash, pub) == 0, "verify rfc test signature");
    check(unhex(RFC_SAMPLE_HASH, hash, 32) == 0, "sample hash decodes again");
    check(ccp256_ecdsa_verify(r, s, hash, pub) != 0, "reject sig under the wrong hash");

    check(unhex(RFC_SAMPLE_R, r, 32) == 0 && unhex(RFC_SAMPLE_S, s, 32) == 0,
          "sample r and s decode");
    check(ccp256_ecdsa_verify(r, s, hash, pub) == 0, "verify rfc sample signature");

    memcpy(tampered, hash, 32);
    tampered[0] ^= 0x80;
    check(ccp256_ecdsa_verify(r, s, tampered, pub) != 0, "reject a tampered hash");
    memcpy(tampered, r, 32);
    tampered[31] ^= 0x01;
    check(ccp256_ecdsa_verify(tampered, s, hash, pub) != 0, "reject a tampered r");
    memcpy(tampered, s, 32);
    tampered[31] ^= 0x01;
    check(ccp256_ecdsa_verify(r, tampered, hash, pub) != 0, "reject a tampered s");

    /* A signature OpenSSL made with a random nonce must verify here. */
    check(unhex(OPENSSL_HASH, hash, 32) == 0, "openssl hash decodes");
    check(unhex(OPENSSL_R, r, 32) == 0 && unhex(OPENSSL_S, s, 32) == 0, "openssl sig decodes");
    check(ccp256_ecdsa_verify(r, s, hash, pub) == 0, "verify an openssl signature");

    /* r and s must be in [1, n-1]. */
    check(unhex(RFC_SAMPLE_S, s, 32) == 0, "sample s decodes");
    memset(r, 0, 32);
    check(ccp256_ecdsa_verify(r, s, hash, pub) != 0, "reject r = 0");
    check(unhex(N_HEX, r, 32) == 0, "n decodes for r");
    check(ccp256_ecdsa_verify(r, s, hash, pub) != 0, "reject r = n");
    check(unhex(RFC_SAMPLE_R, r, 32) == 0, "sample r decodes");
    memset(s, 0, 32);
    check(ccp256_ecdsa_verify(r, s, hash, pub) != 0, "reject s = 0");
    check(unhex(N_HEX, s, 32) == 0, "n decodes for s");
    check(ccp256_ecdsa_verify(r, s, hash, pub) != 0, "reject s = n");

    /* An off-curve public key is refused rather than used. */
    memcpy(bad, pub, 64);
    bad[63] ^= 0x01;
    check(ccp256_ecdsa_verify(r, s, hash, bad) != 0, "reject an off-curve pubkey");

    /* RFC 6979 section 3.6: extra data changes the nonce, and still verifies. */
    check(unhex(RFC_TEST_HASH, hash, 32) == 0, "test hash decodes again");
    check(ccp256_ecdsa_sign(r2, s2, hash, priv, NULL) == 0, "sign without extra data");
    rng_bytes(nonce, 32);
    check(ccp256_ecdsa_sign(r, s, hash, priv, nonce) == 0, "sign with extra data");
    check(memcmp(r, r2, 32) != 0 || memcmp(s, s2, 32) != 0, "extra data changes the nonce");
    check(ccp256_ecdsa_verify(r, s, hash, pub) == 0, "the extra-data signature verifies");

    /* Signing rejects a private key outside [1, n-1]. */
    memset(priv, 0, 32);
    check(ccp256_ecdsa_sign(r, s, hash, priv, NULL) != 0, "sign rejects zero scalar");
    check(unhex(N_HEX, priv, 32) == 0, "n decodes for the private key");
    check(ccp256_ecdsa_sign(r, s, hash, priv, NULL) != 0, "sign rejects the scalar n");

    /*
     * Round trips over random key pairs: the public key derives from the
     * private one, a signature under one key verifies only under that key, and
     * two parties agree on the same ECDH secret.
     */
    for (int i = 0; i < 8; i++) {
        uint8_t pa[64], pb[64], ka[32], kb[32], ra[32], sa[32];

        rng_bytes(ka, 32);
        rng_bytes(kb, 32);
        rng_bytes(hash, 32);
        check(ccp256_keygen(pa, ka, ka) == 0, "keygen a");
        check(ccp256_keygen(pb, kb, kb) == 0, "keygen b");
        check(ccp256_ecdh(shared1, pb, ka) == 0, "ecdh a");
        check(ccp256_ecdh(shared2, pa, kb) == 0, "ecdh b");
        check(memcmp(shared1, shared2, 32) == 0, "ecdh round trip agrees");
        check(ccp256_ecdsa_sign(ra, sa, hash, ka, NULL) == 0, "sign under key a");
        check(ccp256_ecdsa_verify(ra, sa, hash, pa) == 0, "verify under key a");
        check(ccp256_ecdsa_verify(ra, sa, hash, pb) != 0, "reject under key b");
    }

    /*
     * The full-point and scalar-field operations the PAKEs build on: [2]G by
     * addition is the same as [2]G by multiplication, negation is an
     * involution, P + (-P) is infinity and so refused, a scalar times the
     * generator agrees with the base multiplication, and the scalar field is
     * a field (a + b - b = a, a * a^-1 = 1, n reduces to zero).
     */
    {
        uint8_t g[65], g2[65], twice[65], neg[65], back[65], inf[65];
        uint8_t a[32], b[32], c[32], d[32], one[32], zero[32], two[32];

        memset(g, 0, sizeof(g));
        g[0] = 0x04;
        check(unhex(GX_HEX, g + 1, 32) == 0 && unhex(GY_HEX, g + 33, 32) == 0, "G decodes");
        check(ccp256_point_valid(g) == 0, "G is on the curve");
        memset(two, 0, sizeof(two));
        two[31] = 2;
        check(ccp256_point_add(twice, g, g) == 0 && ccp256_point_mul_base(g2, two) == 0 &&
                  memcmp(twice, g2, 65) == 0,
              "G + G is [2]G");
        check(ccp256_point_neg(neg, g) == 0 && ccp256_point_neg(back, neg) == 0 &&
                  memcmp(back, g, 65) == 0,
              "negation is an involution");
        check(ccp256_point_add(inf, g, neg) != 0, "G + (-G) is infinity and is refused");
        check(ccp256_point_mul(g2, two, g) == 0 && memcmp(g2, twice, 65) == 0,
              "[2]G by multiplication agrees");

        /* The point with G's X and G's Y parity is G itself. */
        check(ccp256_point_from_x(back, g + 1, (int)(g[64] & 1)) == 0, "point_from_x finds G");
        check(memcmp(back, g, 65) == 0, "point_from_x recovers G from its X and parity");
        check(ccp256_point_from_x(back, g + 1, (int)((g[64] & 1) ^ 1)) == 0 &&
                  memcmp(back, neg, 65) == 0,
              "the other parity gives -G");

        memset(a, 0, sizeof(a));
        memset(b, 0, sizeof(b));
        a[31] = 7;
        b[31] = 5;
        check(ccp256_scalar_add(c, a, b) == 0 && ccp256_scalar_sub(d, c, b) == 0 &&
                  memcmp(d, a, 32) == 0,
              "scalar add and subtract round trip");
        check(ccp256_scalar_inv(d, b) == 0 && ccp256_scalar_mul(c, b, d) == 0 &&
                  (memset(one, 0, sizeof(one)), one[31] = 1, memcmp(c, one, 32) == 0),
              "a scalar times its inverse is one");
        check(ccp256_scalar_inv(d, (const uint8_t[32]){0}) != 0, "zero has no inverse");
        memset(zero, 0, sizeof(zero));
        check(unhex(N_HEX, a, 32) == 0, "n decodes for the reduction");
        ccp256_scalar_reduce(c, a);
        check(memcmp(c, zero, 32) == 0, "n reduces to zero");
        g2[0] = 0x02;
        check(ccp256_point_valid(g2) != 0, "a compressed point is refused");
        g2[0] = 0x04;
        g2[64] ^= 1;
        check(ccp256_point_valid(g2) != 0, "a point off the curve is refused");
    }

    printf("libcc_kext_p256: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
