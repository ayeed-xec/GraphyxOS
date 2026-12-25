/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * X-Wing (draft-connolly-cfrg-xwing-kem-11) in Kernel/libcc_kext.
 *
 * The expected values are the draft's own: Appendix C carries three test
 * vectors, each a seed, an encapsulation seed, a 1216-byte public key, a
 * 1120-byte ciphertext and a 32-byte shared secret. The public key and the
 * ciphertext are pinned as SHA-256 digests (a single wrong byte changes the
 * digest) so the source does not have to carry 3 * 2336 bytes of hex; the
 * shared secret is compared byte for byte.
 *
 * On top of the vectors: decapsulation of the draft's ciphertext, generation
 * from the draft's seed, the FIPS 203 section 7.2 encapsulation-key check that
 * the header promises, the implicit-rejection fallback on a corrupted
 * ciphertext, and every NULL argument.
 */

#include <stdio.h>
#include <string.h>

#include <corecrypto/ccdigest.h>
#include <corecrypto/ccsha2.h>
#include <corecrypto/ccxwing.h>

#define EXPECTED_CHECKS 33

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

static int unhex(const char *in, unsigned char *out, size_t len)
{
    static const char digits[] = "0123456789abcdef";

    if (strlen(in) != 2 * len) {
        return -1;
    }
    for (size_t i = 0; i < len; i++) {
        const char *high = strchr(digits, in[2 * i]);
        const char *low = strchr(digits, in[2 * i + 1]);

        if (high == NULL || low == NULL) {
            return -1;
        }
        out[i] = (unsigned char)(((size_t)(high - digits) << 4) | (size_t)(low - digits));
    }
    return 0;
}

struct kat {
    const char *seed;
    const char *eseed;
    const char *ss;
    const char *pk_sha256;
    const char *ct_sha256;
};

static const struct kat kats[3] = {
    {
        .seed = "7f9c2ba4e88f827d616045507605853ed73b8093f6efbc88eb1a6eacfa66ef26",
        .eseed = "3cb1eea988004b93103cfb0aeefd2a686e01fa4a58e8a3639ca8a1e3f9ae57e"
                 "235b8cc873c23dc62b8d260169afa2f75ab916a58d974918835d25e6a435085b2",
        .ss = "d2df0522128f09dd8e2c92b1e905c793d8f57a54c3da25861f10bf4ca613e384",
        .pk_sha256 = "2e816deebcd76c5c80d0cd2d174478871658e8e2ff42bc9d4a6e486372e856bb",
        .ct_sha256 = "17cd532d657e44c897ca6583e548a5424fc70bf54f99515a4d2bcf99e3469f33",
    },
    {
        .seed = "badfd6dfaac359a5efbb7bcc4b59d538df9a04302e10c8bc1cbf1a0b3a5120ea",
        .eseed = "17cda7cfad765f5623474d368ccca8af0007cd9f5e4c849f167a580b14aabdef"
                 "aee7eef47cb0fca9767be1fda69419dfb927e9df07348b196691abaeb580b32d",
        .ss = "f2e86241c64d60f6649fbc6c5b7d17180b780a3f34355e64a85749949c45f150",
        .pk_sha256 = "c42ba5f8430d7d2c83739338203819f090e8303ce9c8b02107c272bfa5376916",
        .ct_sha256 = "1661ea86d608a1924ba30840cb0a65f13ae051e3aec9cf0f064efc0bc92f2154",
    },
    {
        .seed = "ef58538b8d23f87732ea63b02b4fa0f4873360e2841928cd60dd4cee8cc0d4c9",
        .eseed = "22a96188d032675c8ac850933c7aff1533b94c834adbb69c6115bad4692d8619"
                 "f90b0cdf8a7b9c264029ac185b70b83f2801f2f4b3f70c593ea3aeeb613a7f1b",
        .ss = "953f7f4e8c5b5049bdc771d1dffada0dd961477d1a2ae0988baa7ea6898d893f",
        .pk_sha256 = "6b080d6b84f095342092fa7a22423e58bd681397ad0ef00eac92bd254db4fa95",
        .ct_sha256 = "d3ca5578500344b5896cffc4fd740c9311946b82951df155e6fd86a7966b43c6",
    },
};

int main(void)
{
    unsigned char seed[CCXWING_SEED_NBYTES];
    unsigned char eseed[CCXWING_ESEED_NBYTES];
    unsigned char pk[CCXWING_PK_NBYTES];
    unsigned char ct[CCXWING_CT_NBYTES];
    unsigned char ss[CCXWING_SS_NBYTES];
    unsigned char got[CCXWING_SS_NBYTES];
    unsigned char ct_bad[CCXWING_CT_NBYTES];
    unsigned char pk_bad[CCXWING_PK_NBYTES];
    /* Vector 1, kept for the argument and corruption checks below. */
    unsigned char pk1[CCXWING_PK_NBYTES];
    unsigned char ct1[CCXWING_CT_NBYTES];
    unsigned char seed1[CCXWING_SEED_NBYTES];
    unsigned char ss1[CCXWING_SS_NBYTES];
    char h[65];
    char label[96];

    for (size_t i = 0; i < sizeof(kats) / sizeof(kats[0]); i++) {
        const struct kat *k = &kats[i];

        if (unhex(k->seed, seed, sizeof(seed)) != 0 || unhex(k->eseed, eseed, sizeof(eseed)) != 0 ||
            unhex(k->ss, ss, sizeof(ss)) != 0) {
            fprintf(stderr, "  vector %zu: malformed hex\n", i + 1);
            failed++;
            continue;
        }

        snprintf(label, sizeof(label), "vector %zu: keygen accepts the seed", i + 1);
        expect(ccxwing_keygen(seed, pk) == 0, label);
        digest_hex(pk, sizeof(pk), h);
        snprintf(label, sizeof(label), "vector %zu: encapsulation key matches the draft", i + 1);
        expect(strcmp(h, k->pk_sha256) == 0, label);

        snprintf(label, sizeof(label), "vector %zu: encaps accepts the key", i + 1);
        expect(ccxwing_encaps(pk, eseed, ct, got) == 0, label);
        digest_hex(ct, sizeof(ct), h);
        snprintf(label, sizeof(label), "vector %zu: ciphertext matches the draft", i + 1);
        expect(strcmp(h, k->ct_sha256) == 0, label);
        snprintf(label, sizeof(label), "vector %zu: encapsulated secret matches the draft", i + 1);
        expect(memcmp(got, ss, sizeof(ss)) == 0, label);

        snprintf(label, sizeof(label), "vector %zu: decaps accepts the ciphertext", i + 1);
        expect(ccxwing_decaps(seed, ct, got) == 0, label);
        snprintf(label, sizeof(label), "vector %zu: decapsulated secret matches the draft", i + 1);
        expect(memcmp(got, ss, sizeof(ss)) == 0, label);

        if (i == 0) {
            memcpy(pk1, pk, sizeof(pk1));
            memcpy(ct1, ct, sizeof(ct1));
            memcpy(seed1, seed, sizeof(seed1));
            memcpy(ss1, ss, sizeof(ss1));
        }
    }

    /* The arguments the header promises to refuse. */
    expect(ccxwing_keygen(NULL, pk) != 0, "keygen refuses a NULL seed");
    expect(ccxwing_keygen(seed1, NULL) != 0, "keygen refuses a NULL key");
    expect(ccxwing_encaps(NULL, eseed, ct, got) != 0, "encaps refuses a NULL key");
    expect(ccxwing_encaps(pk1, NULL, ct, got) != 0, "encaps refuses a NULL seed");
    expect(ccxwing_encaps(pk1, eseed, NULL, got) != 0, "encaps refuses a NULL ciphertext");
    expect(ccxwing_encaps(pk1, eseed, ct, NULL) != 0, "encaps refuses a NULL secret");
    expect(ccxwing_decaps(NULL, ct1, got) != 0, "decaps refuses a NULL seed");
    expect(ccxwing_decaps(seed1, NULL, got) != 0, "decaps refuses a NULL ciphertext");
    expect(ccxwing_decaps(seed1, ct1, NULL) != 0, "decaps refuses a NULL secret");

    /*
     * FIPS 203 section 7.2: a public key whose first coefficients are
     * 0xfff (4095) is above q = 3329 and must be refused.
     */
    memcpy(pk_bad, pk1, sizeof(pk_bad));
    pk_bad[0] = 0xff;
    pk_bad[1] = 0xff;
    pk_bad[2] = 0xff;
    expect(ccxwing_encaps(pk_bad, eseed, ct, got) != 0,
           "encaps refuses a key with coefficients above q");

    /* A corrupted ciphertext is not an error: the combiner hides it. */
    memcpy(ct_bad, ct1, sizeof(ct_bad));
    ct_bad[0] ^= 0x01;
    expect(ccxwing_decaps(seed1, ct_bad, got) == 0 && memcmp(got, ss1, sizeof(ss1)) != 0,
           "a corrupted ML-KEM ciphertext gives a different secret");
    memcpy(ct_bad, ct1, sizeof(ct_bad));
    ct_bad[CCXWING_CT_NBYTES - 1] ^= 0x01;
    expect(ccxwing_decaps(seed1, ct_bad, got) == 0 && memcmp(got, ss1, sizeof(ss1)) != 0,
           "a corrupted X25519 ciphertext gives a different secret");

    printf("libcc_kext_xwing: %d passed, %d failed\n", passed, failed);
    return failed != 0 || passed + failed != EXPECTED_CHECKS;
}
