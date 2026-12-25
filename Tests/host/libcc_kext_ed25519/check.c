/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Ed25519 against RFC 8032 section 7.1: TEST 1, 2, 3, 1024 and SHA(abc).
 * Each vector checks the derived public key, the deterministic signature,
 * plain and strict verification, and four rejections: a flipped byte in R, a
 * flipped byte in S, a flipped message byte, and S + L (the same value modulo
 * L but not its canonical representative). Six further checks cover a public
 * key encoded as p, a y coordinate that is not on the curve, a tampered key,
 * an all-zero signature, and the identity public key, whose plain verification
 * accepts a forged signature that verify_strict refuses.
 */

#include <corecrypto/cced25519.h>

#include <stdio.h>
#include <string.h>

#define EXPECTED_CHECKS 46
#define MAXBYTES 1024

struct vector {
    const char *name;
    const char *seed;
    const char *pub;
    const char *msg;
    const char *sig;
    size_t msg_len;
};

static const struct vector vec0 = {
    "TEST 1",
    "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
    "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
    "",
    "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
    "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b",
    0};

static const struct vector vec1 = {
    "TEST 2",
    "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
    "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c",
    "72",
    "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
    "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00",
    1};

static const struct vector vec2 = {
    "TEST 3",
    "c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
    "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025",
    "af82",
    "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
    "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a",
    2};

static const struct vector vec3 = {
    "TEST 1024",
    "f5e5767cf153319517630f226876b86c8160cc583bc013744c6bf255f5cc0ee5",
    "278117fc144c72340f67d0f2316e8386ceffbf2b2428c9c51fef7c597f1d426e",
    "08b8b2b733424243760fe426a4b54908632110a66c2f6591eabd3345e3e4eb98"
    "fa6e264bf09efe12ee50f8f54e9f77b1e355f6c50544e23fb1433ddf73be84d8"
    "79de7c0046dc4996d9e773f4bc9efe5738829adb26c81b37c93a1b270b20329d"
    "658675fc6ea534e0810a4432826bf58c941efb65d57a338bbd2e26640f89ffbc"
    "1a858efcb8550ee3a5e1998bd177e93a7363c344fe6b199ee5d02e82d522c4fe"
    "ba15452f80288a821a579116ec6dad2b3b310da903401aa62100ab5d1a36553e"
    "06203b33890cc9b832f79ef80560ccb9a39ce767967ed628c6ad573cb116dbef"
    "efd75499da96bd68a8a97b928a8bbc103b6621fcde2beca1231d206be6cd9ec7"
    "aff6f6c94fcd7204ed3455c68c83f4a41da4af2b74ef5c53f1d8ac70bdcb7ed1"
    "85ce81bd84359d44254d95629e9855a94a7c1958d1f8ada5d0532ed8a5aa3fb2"
    "d17ba70eb6248e594e1a2297acbbb39d502f1a8c6eb6f1ce22b3de1a1f40cc24"
    "554119a831a9aad6079cad88425de6bde1a9187ebb6092cf67bf2b13fd65f270"
    "88d78b7e883c8759d2c4f5c65adb7553878ad575f9fad878e80a0c9ba63bcbcc"
    "2732e69485bbc9c90bfbd62481d9089beccf80cfe2df16a2cf65bd92dd597b07"
    "07e0917af48bbb75fed413d238f5555a7a569d80c3414a8d0859dc65a46128ba"
    "b27af87a71314f318c782b23ebfe808b82b0ce26401d2e22f04d83d1255dc51a"
    "ddd3b75a2b1ae0784504df543af8969be3ea7082ff7fc9888c144da2af58429e"
    "c96031dbcad3dad9af0dcbaaaf268cb8fcffead94f3c7ca495e056a9b47acdb7"
    "51fb73e666c6c655ade8297297d07ad1ba5e43f1bca32301651339e22904cc8c"
    "42f58c30c04aafdb038dda0847dd988dcda6f3bfd15c4b4c4525004aa06eeff8"
    "ca61783aacec57fb3d1f92b0fe2fd1a85f6724517b65e614ad6808d6f6ee34df"
    "f7310fdc82aebfd904b01e1dc54b2927094b2db68d6f903b68401adebf5a7e08"
    "d78ff4ef5d63653a65040cf9bfd4aca7984a74d37145986780fc0b16ac451649"
    "de6188a7dbdf191f64b5fc5e2ab47b57f7f7276cd419c17a3ca8e1b939ae49e4"
    "88acba6b965610b5480109c8b17b80e1b7b750dfc7598d5d5011fd2dcc5600a3"
    "2ef5b52a1ecc820e308aa342721aac0943bf6686b64b2579376504ccc493d97e"
    "6aed3fb0f9cd71a43dd497f01f17c0e2cb3797aa2a2f256656168e6c496afc5f"
    "b93246f6b1116398a346f1a641f3b041e989f7914f90cc2c7fff357876e506b5"
    "0d334ba77c225bc307ba537152f3f1610e4eafe595f6d9d90d11faa933a15ef1"
    "369546868a7f3a45a96768d40fd9d03412c091c6315cf4fde7cb68606937380d"
    "b2eaaa707b4c4185c32eddcdd306705e4dc1ffc872eeee475a64dfac86aba41c"
    "0618983f8741c5ef68d3a101e8a3b8cac60c905c15fc910840b94c00a0b9d0",
    "0aab4c900501b3e24d7cdf4663326a3a87df5e4843b2cbdb67cbf6e460fec350"
    "aa5371b1508f9f4528ecea23c436d94b5e8fcd4f681e30a6ac00a9704a188a03",
    1023};

static const struct vector vec4 = {
    "TEST SHA(abc)",
    "833fe62409237b9d62ec77587520911e9a759cec1d19755b7da901b96dca3d42",
    "ec172b93ad5e563bf4932c70e1245034c35467ef2efd4d64ebf819683467e2bf",
    "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
    "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f",
    "dc2a4459e7369633a52b1bf277839a00201009a3efbf3ecb69bea2186c26b589"
    "09351fc9ac90b3ecfdfbc7c66431e0303dca179c138ac17ad9bef1177331a704",
    64};

static int passed;
static int failed;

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

    hex(got, len, text);
    if (strcmp(text, want) == 0) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s\n    want %s\n    got  %s\n", what, want, text);
        failed++;
    }
}

static void expect_verify(const char *what, int rc, int want)
{
    if (rc == want) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s: got %d, want %d\n", what, rc, want);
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

/* s += L, the group order, little-endian. S < L, so this cannot overflow. */
static void add_order(unsigned char s[32])
{
    static const unsigned char order[32] = {
        0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
        0xa2, 0xde, 0xf9, 0xde, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10,
    };
    unsigned int carry = 0;

    for (size_t i = 0; i < 32; i++) {
        unsigned int t = (unsigned int)s[i] + (unsigned int)order[i] + carry;

        s[i] = (unsigned char)t;
        carry = t >> 8;
    }
}

static void test_vector(const struct vector *v)
{
    unsigned char seed[32], pub[32], msg[MAXBYTES], sig[64], got[64];
    size_t seed_len = unhex(v->seed, seed);
    size_t pub_len = unhex(v->pub, pub);
    size_t msg_len = unhex(v->msg, msg);
    size_t sig_len = unhex(v->sig, sig);
    char what[96];

    if (seed_len != 32 || pub_len != 32 || sig_len != 64 || msg_len != v->msg_len) {
        fprintf(stderr, "  %s: vector lengths are inconsistent\n", v->name);
        failed++;
        return;
    }

    cced25519_public_key(got, seed);
    snprintf(what, sizeof(what), "%s: public key", v->name);
    expect(what, v->pub, got, sizeof(pub));

    cced25519_sign(got, msg, msg_len, seed);
    snprintf(what, sizeof(what), "%s: signature", v->name);
    expect(what, v->sig, got, sizeof(got));
    memcpy(sig, got, sizeof(sig));

    snprintf(what, sizeof(what), "%s: verify", v->name);
    expect_verify(what, cced25519_verify(pub, sig, msg, msg_len), 0);
    snprintf(what, sizeof(what), "%s: verify_strict", v->name);
    expect_verify(what, cced25519_verify_strict(pub, sig, msg, msg_len), 0);

    sig[0] ^= 0x01;
    snprintf(what, sizeof(what), "%s: flipped R byte", v->name);
    expect_verify(what, cced25519_verify(pub, sig, msg, msg_len), -1);
    sig[0] ^= 0x01;

    sig[63] ^= 0x80;
    snprintf(what, sizeof(what), "%s: flipped S byte", v->name);
    expect_verify(what, cced25519_verify(pub, sig, msg, msg_len), -1);
    sig[63] ^= 0x80;

    if (msg_len != 0) {
        msg[0] ^= 0x01;
        snprintf(what, sizeof(what), "%s: flipped message byte", v->name);
        expect_verify(what, cced25519_verify(pub, sig, msg, msg_len), -1);
        msg[0] ^= 0x01;
    }
    else {
        unsigned char other = 0x00;

        snprintf(what, sizeof(what), "%s: non-empty message", v->name);
        expect_verify(what, cced25519_verify(pub, sig, &other, 1), -1);
    }

    add_order(sig + 32);
    snprintf(what, sizeof(what), "%s: non-canonical S", v->name);
    expect_verify(what, cced25519_verify(pub, sig, msg, msg_len), -1);
}

int main(void)
{
    static const struct vector vectors[] = {
        vec0, vec1, vec2, vec3, vec4,
    };
    unsigned char vec0_pub[32], vec0_sig[64];
    unsigned char bad[32], sig[64];
    unsigned char identity_pub[32] = {1};
    unsigned char forged[64] = {1}; /* R = identity, S = 0 */
    static const unsigned char message[3] = {1, 2, 3};

    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); i++) {
        test_vector(&vectors[i]);
    }

    unhex(vec0.pub, vec0_pub);
    unhex(vec0.sig, vec0_sig);

    /* A public key encoding y = p is not canonical. */
    memset(bad, 0xff, sizeof(bad));
    bad[0] = 0xed;
    bad[31] = 0x7f;
    expect_verify("non-canonical public key", cced25519_verify(bad, vec0_sig, message, 0), -1);

    /* y = 2 has no square root of (y^2 - 1)/(d y^2 + 1): not a point. */
    memset(bad, 0, sizeof(bad));
    bad[0] = 0x02;
    expect_verify("public key not on the curve", cced25519_verify(bad, vec0_sig, message, 0), -1);

    memcpy(bad, vec0_pub, sizeof(bad));
    bad[7] ^= 0x01;
    expect_verify("tampered public key", cced25519_verify(bad, vec0_sig, message, 0), -1);

    memset(sig, 0, sizeof(sig));
    expect_verify("all-zero signature", cced25519_verify(vec0_pub, sig, message, 0), -1);

    /*
     * The identity key turns any message into a valid signature under the
     * plain equation; the strict variant must still reject it.
     */
    expect_verify("identity key, plain", cced25519_verify(identity_pub, forged, message, 3), 0);
    expect_verify("identity key, strict", cced25519_verify_strict(identity_pub, forged, message, 3),
                  -1);

    printf("libcc_kext_ed25519: %d passed, %d failed\n", passed, failed);
    if (failed != 0) {
        return 1;
    }
    return passed == EXPECTED_CHECKS ? 0 : 1;
}
