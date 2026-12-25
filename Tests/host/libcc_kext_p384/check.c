/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NIST P-384 (secp384r1) and P-521 (secp521r1) in Kernel/libcc_kext against
 * published vectors:
 *
 *   RFC 6979 A.2.6 / A.2.7 - the private key, public key, and the deterministic
 *                            nonce k, r and s for "sample" and "test", with
 *                            SHA-384 for P-384 and SHA-512 for P-521
 *   RFC 5903 section 8.2 / 8.3 - the ECDH key agreement pairs and shared x
 *   FIPS 186-5 / SEC 2  - the generators, and the moduli this file states so
 *                         the tests do not take them from the module
 *
 * plus the properties <corecrypto/ccp384.h> promises: key derivation from
 * random bytes and its zero rule, ECDH both directions, deterministic
 * signatures byte for byte, and every rejection (NULL arguments, a scalar or
 * signature value outside [1, n-1], a coordinate >= p, an off-curve point, and
 * a tampered hash, r or s).
 */

#include <corecrypto/ccp384.h>
#include <corecrypto/ccsha.h>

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
        int hi = hex[2 * i];
        int lo = hex[2 * i + 1];

        if (hi == '\0' || lo == '\0') {
            return -1;
        }
        hi = (hi >= '0' && hi <= '9') ? hi - '0' : (hi | 0x20) - 'a' + 10;
        lo = (lo >= '0' && lo <= '9') ? lo - '0' : (lo | 0x20) - 'a' + 10;
        if (hi < 0 || hi > 15 || lo < 0 || lo > 15) {
            return -1;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

static int eq_hex(const uint8_t *got, const char *hex, size_t n)
{
    uint8_t want[66];

    if (n > sizeof(want) || unhex(hex, want, n) != 0) {
        return 0;
    }
    return memcmp(got, want, n) == 0;
}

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

static void digest384(const void *msg, size_t len, uint8_t *out)
{
    ccdigest(ccsha384_di(), len, msg, out);
}

static void digest512(const void *msg, size_t len, uint8_t *out)
{
    ccdigest(ccsha512_di(), len, msg, out);
}

/* RFC 6979 A.2.6 / RFC 5903 8.2 vectors, hex as published. */

static const char *const V384_N_HEX = "FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFC7634D81F437"
                                      "2DDF581A0DB248B0A77AECEC196ACCC52973";

static const char *const V384_N1_HEX = "FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFC7634D81F43"
                                       "72DDF581A0DB248B0A77AECEC196ACCC52974";

static const char *const V384_RFC_KEY_HEX = "6B9D3DAD2E1B8C1C05B19875B6659F4DE23C3B667BF297BA9AA477"
                                            "40787137D896D5724E4C70A825F872C9EA60D2EDF5";

static const char *const V384_RFC_PUB_X = "EC3A4E415B4E19A4568618029F427FA5DA9A8BC4AE92E02E06AAE528"
                                          "6B300C64DEF8F0EA9055866064A254515480BC13";

static const char *const V384_RFC_PUB_Y = "8015D9B72D7D57244EA8EF9AC0C621896708A59367F9DFB9F54CA84B"
                                          "3F1C9DB1288B231C3AE0D4FE7344FD2533264720";

static const char *const V384_RFC_SAMPLE_R = "94EDBB92A5ECB8AAD4736E56C691916B3F88140666CE9FA73D64C"
                                             "4EA95AD133C81A648152E44ACF96E36DD1E80FABE46";

static const char *const V384_RFC_SAMPLE_S = "99EF4AEB15F178CEA1FE40DB2603138F130E740A19624526203B6"
                                             "351D0A3A94FA329C145786E679E7B82C71A38628AC8";

static const char *const V384_RFC_TEST_R = "8203B63D3C853E8D77227FB377BCF7B7B772E97892A80F36AB775D5"
                                           "09D7A5FEB0542A7F0812998DA8F1DD3CA3CF023DB";

static const char *const V384_RFC_TEST_S = "DDD0760448D42D8A43AF45AF836FCE4DE8BE06B485E9B61B827C2F1"
                                           "3173923E06A739F040649A667BF3B828246BAA5A5";

static const char *const V384_ECDH_I_HEX = "099F3C7034D4A2C699884D73A375A67F7624EF7C6B3C0F160647B67"
                                           "414DCE655E35B538041E649EE3FAEF896783AB194";

static const char *const V384_ECDH_R_HEX = "41CB0779B4BDB85D47846725FBEC3C9430FAB46CC8DC5060855CC9B"
                                           "DA0AA2942E0308312916B8ED2960E4BD55A7448FC";

static const char *const V384_ECDH_GIX = "667842D7D180AC2CDE6F74F37551F55755C7645C20EF73E31634FE72B"
                                         "4C55EE6DE3AC808ACB4BDB4C88732AEE95F41AA";

static const char *const V384_ECDH_GIY = "9482ED1FC0EEB9CAFC4984625CCFC23F65032149E0E144ADA02418153"
                                         "5A0F38EEB9FCFF3C2C947DAE69B4C634573A81C";

static const char *const V384_ECDH_GRX = "E558DBEF53EECDE3D3FCCFC1AEA08A89A987475D12FD950D83CFA4173"
                                         "2BC509D0D1AC43A0336DEF96FDA41D0774A3571";

static const char *const V384_ECDH_GRY = "DCFBEC7AACF3196472169E838430367F66EEBE3C6E70C416DD5F0C687"
                                         "59DD1FFF83FA40142209DFF5EAAD96DB9E6386C";

static const char *const V384_ECDH_SHARED = "11187331C279962D93D604243FD592CB9D0A926F422E4718752128"
                                            "7E7156C5C4D603135569B9E9D09CF5D4A270F59746";

static const char *const V384_P_HEX = "FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF"
                                      "FFFEFFFFFFFF0000000000000000FFFFFFFF";

static const char *const V384_GX = "AA87CA22BE8B05378EB1C71EF320AD746E1D3B628BA79B9859F741E082542A3"
                                   "85502F25DBF55296C3A545E3872760AB7";

static const char *const V384_GY = "3617DE4A96262C6F5D9E98BF9292DC29F8F41DBD289A147CE9DA3113B5F0B8C"
                                   "00A60B1CE1D7E819D7A431D7C90EA0E5F";

static void test_p384(void)
{
    uint8_t pub[CCP384_PUBKEY_BYTES], priv[CCP384_KEY_BYTES];
    uint8_t random[CCP384_KEY_BYTES], one[CCP384_KEY_BYTES] = {0};
    uint8_t r[CCP384_SCALAR_BYTES], s[CCP384_SCALAR_BYTES];
    uint8_t r2[CCP384_SCALAR_BYTES], s2[CCP384_SCALAR_BYTES];
    uint8_t hash[CCP384_HASH_BYTES];
    uint8_t shared1[CCP384_COORD_BYTES], shared2[CCP384_COORD_BYTES];
    uint8_t pub_a[CCP384_PUBKEY_BYTES], pub_b[CCP384_PUBKEY_BYTES];
    uint8_t priv_a[CCP384_KEY_BYTES], priv_b[CCP384_KEY_BYTES];
    uint8_t bad[CCP384_PUBKEY_BYTES];

    one[CCP384_KEY_BYTES - 1] = 1;

    /* Sizes. */
    check(CCP384_KEY_BYTES == 48, "key bytes");
    check(CCP384_COORD_BYTES == 48, "coordinate bytes");
    check(CCP384_SCALAR_BYTES == 48, "scalar bytes");
    check(CCP384_HASH_BYTES == 48, "hash bytes");
    check(CCP384_PUBKEY_BYTES == 2 * 48, "public key bytes");

    /* [1]G is the published generator; zero and n both reduce to one. */
    check(ccp384_keygen(pub, priv, one) == 0, "keygen scalar 1");
    check(eq_hex(pub, V384_GX, 48) && eq_hex(pub + 48, V384_GY, 48), "keygen scalar 1 is G");
    check(memcmp(priv, one, 48) == 0, "keygen scalar 1 privkey");

    memset(random, 0, 48);
    check(ccp384_keygen(pub, priv, random) == 0, "keygen zero random");
    check(memcmp(priv, one, 48) == 0 && eq_hex(pub, V384_GX, 48), "zero random becomes one");

    check(unhex(V384_N_HEX, random, 48) == 0, "n decodes");
    check(ccp384_keygen(pub, priv, random) == 0, "keygen scalar n");
    check(memcmp(priv, one, 48) == 0, "keygen n reduces to one");
    check(eq_hex(pub, V384_GX, 48), "keygen n yields G");

    check(unhex(V384_N1_HEX, random, 48) == 0, "n+1 decodes");
    check(ccp384_keygen(pub, priv, random) == 0, "keygen scalar n+1");
    check(memcmp(priv, one, 48) == 0, "keygen n+1 reduces to one");
    check(eq_hex(pub, V384_GX, 48), "keygen n+1 yields G");

    /* RFC 6979 A.2.6: the private key derives the published public key. */
    check(unhex(V384_RFC_KEY_HEX, random, 48) == 0, "rfc private key decodes");
    check(ccp384_keygen(pub, priv, random) == 0, "keygen rfc private key");
    check(memcmp(priv, random, 48) == 0, "keygen keeps the rfc private key");
    check(eq_hex(pub, V384_RFC_PUB_X, 48) && eq_hex(pub + 48, V384_RFC_PUB_Y, 48),
          "rfc public key from private key");

    /* RFC 5903 8.2: both key pairs, and the shared x both directions. */
    check(unhex(V384_ECDH_I_HEX, priv_a, 48) == 0, "ecdh i decodes");
    check(unhex(V384_ECDH_R_HEX, priv_b, 48) == 0, "ecdh r decodes");
    check(ccp384_keygen(pub_a, priv, priv_a) == 0, "ecdh i keygen");
    check(memcmp(priv, priv_a, 48) == 0, "ecdh i private key");
    check(eq_hex(pub_a, V384_ECDH_GIX, 48) && eq_hex(pub_a + 48, V384_ECDH_GIY, 48),
          "ecdh i public key");
    check(ccp384_keygen(pub_b, priv, priv_b) == 0, "ecdh r keygen");
    check(memcmp(priv, priv_b, 48) == 0, "ecdh r private key");
    check(eq_hex(pub_b, V384_ECDH_GRX, 48) && eq_hex(pub_b + 48, V384_ECDH_GRY, 48),
          "ecdh r public key");

    check(ccp384_ecdh(shared1, pub_b, priv_a) == 0, "ecdh i with r public");
    check(eq_hex(shared1, V384_ECDH_SHARED, 48), "ecdh shared x from i");
    check(ccp384_ecdh(shared2, pub_a, priv_b) == 0, "ecdh r with i public");
    check(eq_hex(shared2, V384_ECDH_SHARED, 48), "ecdh shared x from r");

    /* ECDH rejections. */
    memset(priv, 0, 48);
    check(ccp384_ecdh(shared1, pub_b, priv) != 0, "ecdh rejects zero scalar");
    check(unhex(V384_N_HEX, priv, 48) == 0, "n decodes for ecdh");
    check(ccp384_ecdh(shared1, pub_b, priv) != 0, "ecdh rejects the scalar n");
    memset(priv, 0xff, 48);
    check(ccp384_ecdh(shared1, pub_b, priv) != 0, "ecdh rejects a scalar above n");

    memset(bad, 0, sizeof(bad));
    check(ccp384_ecdh(shared1, bad, priv_a) != 0, "ecdh rejects (0,0)");
    check(unhex(V384_P_HEX, bad, 48) == 0, "p decodes");
    check(ccp384_ecdh(shared1, bad, priv_a) != 0, "ecdh rejects x = p");
    check(unhex(V384_ECDH_GIX, bad, 48) == 0 && unhex(V384_ECDH_GIY, bad + 48, 48) == 0,
          "ecdh public key decodes again");
    bad[sizeof(bad) - 1] ^= 0x01;
    check(ccp384_ecdh(shared1, bad, priv_a) != 0, "ecdh rejects an off-curve point");

    /* RFC 6979 A.2.6 with SHA-384: r and s byte for byte. */
    check(unhex(V384_RFC_KEY_HEX, priv, 48) == 0, "rfc key decodes again");
    digest384("sample", 6, hash);
    check(ccp384_ecdsa_sign(r, s, hash, priv) == 0, "sign sample");
    check(eq_hex(r, V384_RFC_SAMPLE_R, 48), "rfc6979 sample r");
    check(eq_hex(s, V384_RFC_SAMPLE_S, 48), "rfc6979 sample s");
    check(ccp384_ecdsa_verify(r, s, hash, pub) == 0, "verify rfc sample signature");

    digest384("test", 4, hash);
    check(ccp384_ecdsa_sign(r2, s2, hash, priv) == 0, "sign test");
    check(eq_hex(r2, V384_RFC_TEST_R, 48), "rfc6979 test r");
    check(eq_hex(s2, V384_RFC_TEST_S, 48), "rfc6979 test s");
    check(ccp384_ecdsa_verify(r2, s2, hash, pub) == 0, "verify rfc test signature");

    check(ccp384_ecdsa_sign(r, s, hash, priv) == 0, "sign test again");
    check(memcmp(r, r2, 48) == 0 && memcmp(s, s2, 48) == 0, "signing is deterministic");

    /* Tampering with the hash, r or s is rejected. */
    memcpy(bad, hash, 48);
    bad[0] ^= 0x80;
    check(ccp384_ecdsa_verify(r2, s2, bad, pub) != 0, "reject a tampered hash");
    check(unhex(V384_RFC_TEST_R, r, 48) == 0 && unhex(V384_RFC_TEST_S, s, 48) == 0,
          "test r and s decode");
    memcpy(bad, r, 48);
    bad[48 - 1] ^= 0x01;
    check(ccp384_ecdsa_verify(bad, s, hash, pub) != 0, "reject a tampered r");
    memcpy(bad, s, 48);
    bad[48 - 1] ^= 0x01;
    check(ccp384_ecdsa_verify(r, bad, hash, pub) != 0, "reject a tampered s");

    /* r and s must be in [1, n-1]. */
    memset(r, 0, 48);
    check(ccp384_ecdsa_verify(r, s, hash, pub) != 0, "reject r = 0");
    check(unhex(V384_N_HEX, r, 48) == 0, "n decodes for r");
    check(ccp384_ecdsa_verify(r, s, hash, pub) != 0, "reject r = n");
    memset(s, 0, 48);
    check(ccp384_ecdsa_verify(r, s, hash, pub) != 0, "reject s = 0");
    check(unhex(V384_N_HEX, s, 48) == 0, "n decodes for s");
    check(ccp384_ecdsa_verify(r, s, hash, pub) != 0, "reject s = n");

    /* An off-curve public key is refused rather than used. */
    memcpy(bad, pub, sizeof(bad));
    bad[sizeof(bad) - 1] ^= 0x01;
    check(ccp384_ecdsa_verify(r2, s2, hash, bad) != 0, "reject an off-curve pubkey");

    /* Signing rejects a private key outside [1, n-1]. */
    memset(priv, 0, 48);
    check(ccp384_ecdsa_sign(r, s, hash, priv) != 0, "sign rejects zero scalar");
    check(unhex(V384_N_HEX, priv, 48) == 0, "n decodes for the private key");
    check(ccp384_ecdsa_sign(r, s, hash, priv) != 0, "sign rejects the scalar n");
    memset(priv, 0xff, 48);
    check(ccp384_ecdsa_sign(r, s, hash, priv) != 0, "sign rejects a scalar above n");

    /* A NULL argument is refused by every entry point. */
    check(ccp384_keygen(NULL, priv, random) != 0, "keygen rejects a NULL pub");
    check(ccp384_keygen(pub, NULL, random) != 0, "keygen rejects a NULL priv");
    check(ccp384_keygen(pub, priv, NULL) != 0, "keygen rejects NULL random");
    check(ccp384_ecdh(NULL, pub_b, priv_a) != 0, "ecdh rejects a NULL out");
    check(ccp384_ecdh(shared1, NULL, priv_a) != 0, "ecdh rejects a NULL pub");
    check(ccp384_ecdh(shared1, pub_b, NULL) != 0, "ecdh rejects a NULL priv");
    check(ccp384_ecdsa_sign(NULL, s, hash, priv) != 0, "sign rejects a NULL r");
    check(ccp384_ecdsa_sign(r, NULL, hash, priv) != 0, "sign rejects a NULL s");
    check(ccp384_ecdsa_sign(r, s, NULL, priv) != 0, "sign rejects a NULL hash");
    check(ccp384_ecdsa_sign(r, s, hash, NULL) != 0, "sign rejects a NULL priv");
    check(ccp384_ecdsa_verify(NULL, s, hash, pub) != 0, "verify rejects a NULL r");
    check(ccp384_ecdsa_verify(r, NULL, hash, pub) != 0, "verify rejects a NULL s");
    check(ccp384_ecdsa_verify(r, s, NULL, pub) != 0, "verify rejects a NULL hash");
    check(ccp384_ecdsa_verify(r, s, hash, NULL) != 0, "verify rejects a NULL pub");

    /*
     * Random round trips: the public key derives from the private one, a
     * signature under one key verifies only under that key, and two parties
     * agree on one ECDH secret.
     */
    for (int i = 0; i < 4; i++) {
        uint8_t pa[CCP384_PUBKEY_BYTES], pb[CCP384_PUBKEY_BYTES];
        uint8_t ka[CCP384_KEY_BYTES], kb[CCP384_KEY_BYTES];
        uint8_t ra[CCP384_SCALAR_BYTES], sa[CCP384_SCALAR_BYTES];

        rng_bytes(ka, 48);
        rng_bytes(kb, 48);
        rng_bytes(hash, 48);
        check(ccp384_keygen(pa, ka, ka) == 0, "round trip keygen a");
        check(ccp384_keygen(pb, kb, kb) == 0, "round trip keygen b");
        check(ccp384_ecdh(shared1, pb, ka) == 0, "round trip ecdh a");
        check(ccp384_ecdh(shared2, pa, kb) == 0, "round trip ecdh b");
        check(memcmp(shared1, shared2, 48) == 0, "round trip ecdh agrees");
        check(ccp384_ecdsa_sign(ra, sa, hash, ka) == 0, "round trip sign a");
        check(ccp384_ecdsa_verify(ra, sa, hash, pa) == 0, "round trip verify a");
        check(ccp384_ecdsa_verify(ra, sa, hash, pb) != 0, "round trip rejects key b");
    }
}

/* RFC 6979 A.2.7 / RFC 5903 8.3 vectors, hex as published. */

static const char *const V521_N_HEX =
    "01FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFA51868783BF2F966B7FCC0148F7"
    "09A5D03BB5C9B8899C47AEBB6FB71E91386409";

static const char *const V521_N1_HEX =
    "01FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFA51868783BF2F966B7FCC0148F7"
    "09A5D03BB5C9B8899C47AEBB6FB71E9138640A";

static const char *const V521_RFC_KEY_HEX =
    "00FAD06DAA62BA3B25D2FB40133DA757205DE67F5BB0018FEE8C86E1B68C7E75CAA896EB32F1F47C70855836A6D16F"
    "CC1466F6D8FBEC67DB89EC0C08B0E996B83538";

static const char *const V521_RFC_PUB_X =
    "01894550D0785932E00EAA23B694F213F8C3121F86DC97A04E5A7167DB4E5BCD371123D46E45DB6B5D5370A7F20FB6"
    "33155D38FFA16D2BD761DCAC474B9A2F5023A4";

static const char *const V521_RFC_PUB_Y =
    "00493101C962CD4D2FDDF782285E64584139C2F91B47F87FF82354D6630F746A28A0DB25741B5B34A828008B22ACC2"
    "3F924FAAFBD4D33F81EA66956DFEAA2BFDFCF5";

static const char *const V521_RFC_SAMPLE_R =
    "00C328FAFCBD79DD77850370C46325D987CB525569FB63C5D3BC53950E6D4C5F174E25A1EE9017B5D450606ADD152B"
    "534931D7D4E8455CC91F9B15BF05EC36E377FA";

static const char *const V521_RFC_SAMPLE_S =
    "00617CCE7CF5064806C467F678D3B4080D6F1CC50AF26CA209417308281B68AF282623EAA63E5B5C0723D8B8C37FF0"
    "777B1A20F8CCB1DCCC43997F1EE0E44DA4A67A";

static const char *const V521_RFC_TEST_R =
    "013E99020ABF5CEE7525D16B69B229652AB6BDF2AFFCAEF38773B4B7D08725F10CDB93482FDCC54EDCEE91ECA4166B"
    "2A7C6265EF0CE2BD7051B7CEF945BABD47EE6D";

static const char *const V521_RFC_TEST_S =
    "01FBD0013C674AA79CB39849527916CE301C66EA7CE8B80682786AD60F98F7E78A19CA69EFF5C57400E3B3A0AD66CE"
    "0978214D13BAF4E9AC60752F7B155E2DE4DCE3";

static const char *const V521_ECDH_I_HEX =
    "0037ADE9319A89F4DABDB3EF411AACCCA5123C61ACAB57B5393DCE47608172A095AA85A30FE1C2952C6771D937BA97"
    "77F5957B2639BAB072462F68C27A57382D4A52";

static const char *const V521_ECDH_R_HEX =
    "0145BA99A847AF43793FDD0E872E7CDFA16BE30FDC780F97BCCC3F078380201E9C677D600B343757A3BDBF2A3163E4"
    "C2F869CCA7458AA4A4EFFC311F5CB151685EB9";

static const char *const V521_ECDH_GIX =
    "0015417E84DBF28C0AD3C278713349DC7DF153C897A1891BD98BAB4357C9ECBEE1E3BF42E00B8E380AEAE57C2D1075"
    "64941885942AF5A7F4601723C4195D176CED3E";

static const char *const V521_ECDH_GIY =
    "017CAE20B6641D2EEB695786D8C946146239D099E18E1D5A514C739D7CB4A10AD8A788015AC405D7799DC75E7B7D5B"
    "6CF2261A6A7F1507438BF01BEB6CA3926F9582";

static const char *const V521_ECDH_GRX =
    "00D0B3975AC4B799F5BEA16D5E13E9AF971D5E9B984C9F39728B5E5739735A219B97C356436ADC6E95BB0352F6BE64"
    "A6C2912D4EF2D0433CED2B6171640012D9460F";

static const char *const V521_ECDH_GRY =
    "015C68226383956E3BD066E797B623C27CE0EAC2F551A10C2C724D9852077B87220B6536C5C408A1D2AEBB8E86D678"
    "AE49CB57091F4732296579AB44FCD17F0FC56A";

static const char *const V521_ECDH_SHARED =
    "01144C7D79AE6956BC8EDB8E7C787C4521CB086FA64407F97894E5E6B2D79B04D1427E73CA4BAA240A34786859810C"
    "06B3C715A3A8CC3151F2BEE417996D19F3DDEA";

static const char *const V521_P_HEX =
    "01FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF"
    "FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF";

static const char *const V521_GX =
    "00C6858E06B70404E9CD9E3ECB662395B4429C648139053FB521F828AF606B4D3DBAA14B5E77EFE75928FE1DC127A2"
    "FFA8DE3348B3C1856A429BF97E7E31C2E5BD66";

static const char *const V521_GY =
    "011839296A789A3BC0045C8A5FB42C7D1BD998F54449579B446817AFBD17273E662C97EE72995EF42640C550B9013F"
    "AD0761353C7086A272C24088BE94769FD16650";

static void test_p521(void)
{
    uint8_t pub[CCP521_PUBKEY_BYTES], priv[CCP521_KEY_BYTES];
    uint8_t random[CCP521_KEY_BYTES], one[CCP521_KEY_BYTES] = {0};
    uint8_t r[CCP521_SCALAR_BYTES], s[CCP521_SCALAR_BYTES];
    uint8_t r2[CCP521_SCALAR_BYTES], s2[CCP521_SCALAR_BYTES];
    uint8_t hash[CCP521_HASH_BYTES];
    uint8_t shared1[CCP521_COORD_BYTES], shared2[CCP521_COORD_BYTES];
    uint8_t pub_a[CCP521_PUBKEY_BYTES], pub_b[CCP521_PUBKEY_BYTES];
    uint8_t priv_a[CCP521_KEY_BYTES], priv_b[CCP521_KEY_BYTES];
    uint8_t bad[CCP521_PUBKEY_BYTES];

    one[CCP521_KEY_BYTES - 1] = 1;

    /* Sizes. */
    check(CCP521_KEY_BYTES == 66, "key bytes");
    check(CCP521_COORD_BYTES == 66, "coordinate bytes");
    check(CCP521_SCALAR_BYTES == 66, "scalar bytes");
    check(CCP521_HASH_BYTES == 64, "hash bytes");
    check(CCP521_PUBKEY_BYTES == 2 * 66, "public key bytes");

    /* [1]G is the published generator; zero and n both reduce to one. */
    check(ccp521_keygen(pub, priv, one) == 0, "keygen scalar 1");
    check(eq_hex(pub, V521_GX, 66) && eq_hex(pub + 66, V521_GY, 66), "keygen scalar 1 is G");
    check(memcmp(priv, one, 66) == 0, "keygen scalar 1 privkey");

    memset(random, 0, 66);
    check(ccp521_keygen(pub, priv, random) == 0, "keygen zero random");
    check(memcmp(priv, one, 66) == 0 && eq_hex(pub, V521_GX, 66), "zero random becomes one");

    check(unhex(V521_N_HEX, random, 66) == 0, "n decodes");
    check(ccp521_keygen(pub, priv, random) == 0, "keygen scalar n");
    check(memcmp(priv, one, 66) == 0, "keygen n reduces to one");
    check(eq_hex(pub, V521_GX, 66), "keygen n yields G");

    check(unhex(V521_N1_HEX, random, 66) == 0, "n+1 decodes");
    check(ccp521_keygen(pub, priv, random) == 0, "keygen scalar n+1");
    check(memcmp(priv, one, 66) == 0, "keygen n+1 reduces to one");
    check(eq_hex(pub, V521_GX, 66), "keygen n+1 yields G");

    /* RFC 6979 A.2.7: the private key derives the published public key. */
    check(unhex(V521_RFC_KEY_HEX, random, 66) == 0, "rfc private key decodes");
    check(ccp521_keygen(pub, priv, random) == 0, "keygen rfc private key");
    check(memcmp(priv, random, 66) == 0, "keygen keeps the rfc private key");
    check(eq_hex(pub, V521_RFC_PUB_X, 66) && eq_hex(pub + 66, V521_RFC_PUB_Y, 66),
          "rfc public key from private key");

    /* RFC 5903 8.3: both key pairs, and the shared x both directions. */
    check(unhex(V521_ECDH_I_HEX, priv_a, 66) == 0, "ecdh i decodes");
    check(unhex(V521_ECDH_R_HEX, priv_b, 66) == 0, "ecdh r decodes");
    check(ccp521_keygen(pub_a, priv, priv_a) == 0, "ecdh i keygen");
    check(memcmp(priv, priv_a, 66) == 0, "ecdh i private key");
    check(eq_hex(pub_a, V521_ECDH_GIX, 66) && eq_hex(pub_a + 66, V521_ECDH_GIY, 66),
          "ecdh i public key");
    check(ccp521_keygen(pub_b, priv, priv_b) == 0, "ecdh r keygen");
    check(memcmp(priv, priv_b, 66) == 0, "ecdh r private key");
    check(eq_hex(pub_b, V521_ECDH_GRX, 66) && eq_hex(pub_b + 66, V521_ECDH_GRY, 66),
          "ecdh r public key");

    check(ccp521_ecdh(shared1, pub_b, priv_a) == 0, "ecdh i with r public");
    check(eq_hex(shared1, V521_ECDH_SHARED, 66), "ecdh shared x from i");
    check(ccp521_ecdh(shared2, pub_a, priv_b) == 0, "ecdh r with i public");
    check(eq_hex(shared2, V521_ECDH_SHARED, 66), "ecdh shared x from r");

    /* ECDH rejections. */
    memset(priv, 0, 66);
    check(ccp521_ecdh(shared1, pub_b, priv) != 0, "ecdh rejects zero scalar");
    check(unhex(V521_N_HEX, priv, 66) == 0, "n decodes for ecdh");
    check(ccp521_ecdh(shared1, pub_b, priv) != 0, "ecdh rejects the scalar n");
    memset(priv, 0xff, 66);
    check(ccp521_ecdh(shared1, pub_b, priv) != 0, "ecdh rejects a scalar above n");

    memset(bad, 0, sizeof(bad));
    check(ccp521_ecdh(shared1, bad, priv_a) != 0, "ecdh rejects (0,0)");
    check(unhex(V521_P_HEX, bad, 66) == 0, "p decodes");
    check(ccp521_ecdh(shared1, bad, priv_a) != 0, "ecdh rejects x = p");
    check(unhex(V521_ECDH_GIX, bad, 66) == 0 && unhex(V521_ECDH_GIY, bad + 66, 66) == 0,
          "ecdh public key decodes again");
    bad[sizeof(bad) - 1] ^= 0x01;
    check(ccp521_ecdh(shared1, bad, priv_a) != 0, "ecdh rejects an off-curve point");

    /* RFC 6979 A.2.7 with SHA-512: r and s byte for byte. */
    check(unhex(V521_RFC_KEY_HEX, priv, 66) == 0, "rfc key decodes again");
    digest512("sample", 6, hash);
    check(ccp521_ecdsa_sign(r, s, hash, priv) == 0, "sign sample");
    check(eq_hex(r, V521_RFC_SAMPLE_R, 66), "rfc6979 sample r");
    check(eq_hex(s, V521_RFC_SAMPLE_S, 66), "rfc6979 sample s");
    check(ccp521_ecdsa_verify(r, s, hash, pub) == 0, "verify rfc sample signature");

    digest512("test", 4, hash);
    check(ccp521_ecdsa_sign(r2, s2, hash, priv) == 0, "sign test");
    check(eq_hex(r2, V521_RFC_TEST_R, 66), "rfc6979 test r");
    check(eq_hex(s2, V521_RFC_TEST_S, 66), "rfc6979 test s");
    check(ccp521_ecdsa_verify(r2, s2, hash, pub) == 0, "verify rfc test signature");

    check(ccp521_ecdsa_sign(r, s, hash, priv) == 0, "sign test again");
    check(memcmp(r, r2, 66) == 0 && memcmp(s, s2, 66) == 0, "signing is deterministic");

    /* Tampering with the hash, r or s is rejected. */
    memcpy(bad, hash, 64);
    bad[0] ^= 0x80;
    check(ccp521_ecdsa_verify(r2, s2, bad, pub) != 0, "reject a tampered hash");
    check(unhex(V521_RFC_TEST_R, r, 66) == 0 && unhex(V521_RFC_TEST_S, s, 66) == 0,
          "test r and s decode");
    memcpy(bad, r, 66);
    bad[66 - 1] ^= 0x01;
    check(ccp521_ecdsa_verify(bad, s, hash, pub) != 0, "reject a tampered r");
    memcpy(bad, s, 66);
    bad[66 - 1] ^= 0x01;
    check(ccp521_ecdsa_verify(r, bad, hash, pub) != 0, "reject a tampered s");

    /* r and s must be in [1, n-1]. */
    memset(r, 0, 66);
    check(ccp521_ecdsa_verify(r, s, hash, pub) != 0, "reject r = 0");
    check(unhex(V521_N_HEX, r, 66) == 0, "n decodes for r");
    check(ccp521_ecdsa_verify(r, s, hash, pub) != 0, "reject r = n");
    memset(s, 0, 66);
    check(ccp521_ecdsa_verify(r, s, hash, pub) != 0, "reject s = 0");
    check(unhex(V521_N_HEX, s, 66) == 0, "n decodes for s");
    check(ccp521_ecdsa_verify(r, s, hash, pub) != 0, "reject s = n");

    /* An off-curve public key is refused rather than used. */
    memcpy(bad, pub, sizeof(bad));
    bad[sizeof(bad) - 1] ^= 0x01;
    check(ccp521_ecdsa_verify(r2, s2, hash, bad) != 0, "reject an off-curve pubkey");

    /* Signing rejects a private key outside [1, n-1]. */
    memset(priv, 0, 66);
    check(ccp521_ecdsa_sign(r, s, hash, priv) != 0, "sign rejects zero scalar");
    check(unhex(V521_N_HEX, priv, 66) == 0, "n decodes for the private key");
    check(ccp521_ecdsa_sign(r, s, hash, priv) != 0, "sign rejects the scalar n");
    memset(priv, 0xff, 66);
    check(ccp521_ecdsa_sign(r, s, hash, priv) != 0, "sign rejects a scalar above n");

    /* A NULL argument is refused by every entry point. */
    check(ccp521_keygen(NULL, priv, random) != 0, "keygen rejects a NULL pub");
    check(ccp521_keygen(pub, NULL, random) != 0, "keygen rejects a NULL priv");
    check(ccp521_keygen(pub, priv, NULL) != 0, "keygen rejects NULL random");
    check(ccp521_ecdh(NULL, pub_b, priv_a) != 0, "ecdh rejects a NULL out");
    check(ccp521_ecdh(shared1, NULL, priv_a) != 0, "ecdh rejects a NULL pub");
    check(ccp521_ecdh(shared1, pub_b, NULL) != 0, "ecdh rejects a NULL priv");
    check(ccp521_ecdsa_sign(NULL, s, hash, priv) != 0, "sign rejects a NULL r");
    check(ccp521_ecdsa_sign(r, NULL, hash, priv) != 0, "sign rejects a NULL s");
    check(ccp521_ecdsa_sign(r, s, NULL, priv) != 0, "sign rejects a NULL hash");
    check(ccp521_ecdsa_sign(r, s, hash, NULL) != 0, "sign rejects a NULL priv");
    check(ccp521_ecdsa_verify(NULL, s, hash, pub) != 0, "verify rejects a NULL r");
    check(ccp521_ecdsa_verify(r, NULL, hash, pub) != 0, "verify rejects a NULL s");
    check(ccp521_ecdsa_verify(r, s, NULL, pub) != 0, "verify rejects a NULL hash");
    check(ccp521_ecdsa_verify(r, s, hash, NULL) != 0, "verify rejects a NULL pub");

    /*
     * Random round trips: the public key derives from the private one, a
     * signature under one key verifies only under that key, and two parties
     * agree on one ECDH secret.
     */
    for (int i = 0; i < 4; i++) {
        uint8_t pa[CCP521_PUBKEY_BYTES], pb[CCP521_PUBKEY_BYTES];
        uint8_t ka[CCP521_KEY_BYTES], kb[CCP521_KEY_BYTES];
        uint8_t ra[CCP521_SCALAR_BYTES], sa[CCP521_SCALAR_BYTES];

        rng_bytes(ka, 66);
        rng_bytes(kb, 66);
        rng_bytes(hash, 64);
        check(ccp521_keygen(pa, ka, ka) == 0, "round trip keygen a");
        check(ccp521_keygen(pb, kb, kb) == 0, "round trip keygen b");
        check(ccp521_ecdh(shared1, pb, ka) == 0, "round trip ecdh a");
        check(ccp521_ecdh(shared2, pa, kb) == 0, "round trip ecdh b");
        check(memcmp(shared1, shared2, 66) == 0, "round trip ecdh agrees");
        check(ccp521_ecdsa_sign(ra, sa, hash, ka) == 0, "round trip sign a");
        check(ccp521_ecdsa_verify(ra, sa, hash, pa) == 0, "round trip verify a");
        check(ccp521_ecdsa_verify(ra, sa, hash, pb) != 0, "round trip rejects key b");
    }
}

int main(void)
{
    test_p384();
    test_p521();

    printf("libcc_kext_p384: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
