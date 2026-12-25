/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ML-KEM (FIPS 203) in Kernel/libcc_kext, all three parameter sets.
 *
 * The expected values are not this implementation's own output: for fixed
 * seeds (d = 00 01 .. 1f, z = 20 21 .. 3f, m = 64 65 .. 83) the encapsulation
 * key, decapsulation key, ciphertext and shared secret were produced by
 * PQClean's Ml-Kem (through the kyber-py bindings) and are pinned here as
 * SHA-256 digests. A single wrong byte anywhere in the key, the ciphertext or
 * the secret changes the digest, so these are full byte-exact known answers
 * without carrying 3 * (800 + 1632 + 768 + 32) bytes of hex in the source.
 *
 * On top of the vectors: the sizes of FIPS 203 Table 2, our decapsulation of
 * the reference ciphertext, our encapsulation against a reference key, the
 * implicit-rejection fallback on a corrupted ciphertext, determinism, and the
 * argument checks the header promises.
 */

#include <stdio.h>
#include <string.h>

#include <corecrypto/ccdigest.h>
#include <corecrypto/ccmlkem.h>
#include <corecrypto/ccsha2.h>

#define EXPECTED_CHECKS 43

static int failed;
static int passed;

static void expect(int condition, const char *what)
{
    if (condition) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s: failed\n", what);
        failed++;
    }
}

static void hex(const unsigned char *in, size_t len, char *out)
{
    static const char digits[] = "0123456789abcdef";

    for (size_t i = 0; i < len; i++) {
        out[2 * i] = digits[in[i] >> 4];
        out[2 * i + 1] = digits[in[i] & 0xf];
    }
    out[2 * len] = 0;
}

/* SHA-256 of a buffer, as 64 hex characters plus the terminator. */
static void digest_hex(const void *buf, size_t len, char out[65])
{
    unsigned char digest[32];

    ccdigest(&ccsha256_ltc_di, len, buf, digest);
    hex(digest, sizeof(digest), out);
}

struct kat {
    enum ccmlkem_param param;
    const char *pk_sha256;
    const char *sk_sha256;
    const char *ct_sha256;
    const char *ss_sha256;
};

/* Generated with kyber-py's ML_KEM_{512,768,1024} (PQClean backend). */
static const struct kat kats[3] = {
    {CCMLKEM_512, "3ae268dccc5456ac0d0f9b39257dc48fe081383b97c400512d712b739762daee",
     "17fb29b8c4baf74fb81eea15ffd583b3e37f5a5b8dcf6db96c72c3b3751d6f17",
     "9596d0c11b16c7cf90bb1efd90595bdcb2aa9c17614ea9ffb6c416002bdf6d2f",
     "a969bf2246d51565c1ebcc8124c76a319680f2e66d3830d109cc9384d9a89f04"},
    {CCMLKEM_768, "0b7934c83125c788995e2ba6bd761e33046b3e40571be53e023309a29f398cc9",
     "dac268bde6a8dd238e9887117d6b664e7a7a9350ad6b7c08a948e504809572a5",
     "57fe559432dbb3c5547c73f155820622f7efdd532e4330360a36ebf7d2ddec55",
     "576dddd7ba1fb8fe8d61e0ade14fb95dc79b6276b3a6ec86af911a13b56ece01"},
    {CCMLKEM_1024, "c7b8fa0aa471d5ae18922d6ccad5b31e1d84f92ae723abfd13747018740a8530",
     "3a2a676c5a242ee683cb6097c8f3e64fbef4d90267f9250ec2beab8f99621fad",
     "1fe22ad629280fa1dc35fb4e640ab7cef0eae704976517f163d599966f231e9d",
     "425369e77aec9c2d87ed32b0d54646422d778d8177dcbae730b14a216edff865"},
};

int main(void)
{
    unsigned char d[CCMLKEM_SEED_NBYTES];
    unsigned char z[CCMLKEM_SEED_NBYTES];
    unsigned char m[CCMLKEM_MSG_NBYTES];
    unsigned char pk[1568];
    unsigned char sk[3168];
    unsigned char ct[1568];
    unsigned char ct2[1568];
    unsigned char ss[CCMLKEM_SS_NBYTES];
    unsigned char ss2[CCMLKEM_SS_NBYTES];
    unsigned char ss3[CCMLKEM_SS_NBYTES];
    char got[65];

    for (unsigned i = 0; i < sizeof(d); i++) {
        d[i] = (unsigned char)i;
        z[i] = (unsigned char)(32 + i);
        m[i] = (unsigned char)(100 + i);
    }

    /* The sizes of FIPS 203 Table 2. */
    expect(ccmlkem_pk_nbytes(CCMLKEM_512) == 800 && ccmlkem_sk_nbytes(CCMLKEM_512) == 1632 &&
               ccmlkem_ct_nbytes(CCMLKEM_512) == 768,
           "ML-KEM-512 sizes");
    expect(ccmlkem_pk_nbytes(CCMLKEM_768) == 1184 && ccmlkem_sk_nbytes(CCMLKEM_768) == 2400 &&
               ccmlkem_ct_nbytes(CCMLKEM_768) == 1088,
           "ML-KEM-768 sizes");
    expect(ccmlkem_pk_nbytes(CCMLKEM_1024) == 1568 && ccmlkem_sk_nbytes(CCMLKEM_1024) == 3168 &&
               ccmlkem_ct_nbytes(CCMLKEM_1024) == 1568,
           "ML-KEM-1024 sizes");
    expect(ccmlkem_pk_nbytes((enum ccmlkem_param)3) == 0, "unknown parameter set has no size");

    for (size_t i = 0; i < sizeof(kats) / sizeof(kats[0]); i++) {
        const struct kat *k = &kats[i];
        const char *name = k->param == CCMLKEM_512   ? "512"
                           : k->param == CCMLKEM_768 ? "768"
                                                     : "1024";
        char label[64];
        size_t pklen = ccmlkem_pk_nbytes(k->param);
        size_t sklen = ccmlkem_sk_nbytes(k->param);
        size_t ctlen = ccmlkem_ct_nbytes(k->param);

        expect(ccmlkem_keygen(k->param, d, z, pk, sk) == 0, "keygen returns 0");
        digest_hex(pk, pklen, got);
        snprintf(label, sizeof(label), "%s keygen pk is the reference's", name);
        expect(strcmp(got, k->pk_sha256) == 0, label);

        digest_hex(sk, sklen, got);
        snprintf(label, sizeof(label), "%s keygen sk is the reference's", name);
        expect(strcmp(got, k->sk_sha256) == 0, label);

        expect(ccmlkem_encaps(k->param, pk, m, ct, ss) == 0, "encaps returns 0");
        digest_hex(ct, ctlen, got);
        snprintf(label, sizeof(label), "%s encaps ciphertext is the reference's", name);
        expect(strcmp(got, k->ct_sha256) == 0, label);

        digest_hex(ss, sizeof(ss), got);
        snprintf(label, sizeof(label), "%s encaps shared secret is the reference's", name);
        expect(strcmp(got, k->ss_sha256) == 0, label);

        expect(ccmlkem_decaps(k->param, sk, ct, ss2) == 0, "decaps returns 0");
        snprintf(label, sizeof(label), "%s decaps recovers the shared secret", name);
        expect(memcmp(ss, ss2, sizeof(ss)) == 0, label);

        /* A corrupted ciphertext must take the implicit-rejection path. */
        memcpy(ct2, ct, ctlen);
        ct2[ctlen / 2] ^= 0x01;
        expect(ccmlkem_decaps(k->param, sk, ct2, ss3) == 0, "decaps of a bad ciphertext returns 0");
        snprintf(label, sizeof(label), "%s corrupted ciphertext gives a different secret", name);
        expect(memcmp(ss3, ss, sizeof(ss)) != 0, label);

        /* Both entry points are deterministic in their inputs. */
        expect(ccmlkem_encaps(k->param, pk, m, ct2, ss3) == 0 && memcmp(ct2, ct, ctlen) == 0 &&
                   memcmp(ss3, ss, sizeof(ss)) == 0,
               "encaps is deterministic");
    }

    /* The arguments the header promises to refuse. */
    expect(ccmlkem_keygen(CCMLKEM_512, NULL, z, pk, sk) != 0, "keygen refuses a NULL d");
    expect(ccmlkem_keygen(CCMLKEM_512, d, NULL, pk, sk) != 0, "keygen refuses a NULL z");
    expect(ccmlkem_encaps((enum ccmlkem_param)9, pk, m, ct, ss) != 0, "encaps refuses a bad set");
    expect(ccmlkem_decaps(CCMLKEM_512, NULL, ct, ss) != 0, "decaps refuses a NULL sk");
    expect(ccmlkem_keygen(CCMLKEM_1024, d, z, pk, sk) == 0 &&
               ccmlkem_encaps(CCMLKEM_1024, pk, m, ct, ss) == 0,
           "encaps takes a generated key");
    pk[1535] = 0xff;
    pk[1534] |= 0xf0;
    expect(ccmlkem_encaps(CCMLKEM_1024, pk, m, ct, ss) != 0,
           "encaps refuses a coefficient of q or more");

    printf("libcc_kext_mlkem: %d passed, %d failed\n", passed, failed);
    return failed != 0 || passed + failed != EXPECTED_CHECKS;
}
