/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ML-DSA (FIPS 204) host checks.
 *
 * The expected digests below come from dilithium-py, an independent FIPS 204
 * implementation: key generation from the seed 00 01 .. 1f, and a signature
 * over "hello" with the all-zero hedging value (the deterministic variant).
 * This library reproduces those bytes exactly for all three parameter sets, so
 * the digests pin the whole path - sampling, the NTT, rounding, packing and the
 * challenge - against something this repository did not produce.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <corecrypto/ccdigest.h>
#include <corecrypto/ccmldsa.h>
#include <corecrypto/ccsha2.h>

static unsigned passed;
static unsigned failed;

static void expect(int ok, const char *what)
{
    if (ok) {
        passed++;
    }
    else {
        failed++;
        printf("FAIL %s\n", what);
    }
}

static void digest_hex(const void *buf, size_t len, char out[65])
{
    static const char digits[] = "0123456789abcdef";
    unsigned char digest[32];
    size_t i;

    ccdigest(&ccsha256_ltc_di, len, buf, digest);
    for (i = 0; i < sizeof(digest); i++) {
        out[2 * i] = digits[digest[i] >> 4];
        out[2 * i + 1] = digits[digest[i] & 0xf];
    }
    out[64] = 0;
}

struct kat {
    enum ccmldsa_param param;
    size_t pk_nbytes;
    size_t sk_nbytes;
    size_t sig_nbytes;
    const char *pk_sha256;
    const char *sk_sha256;
    const char *sig_sha256;
};

static const struct kat kats[3] = {
    {CCMLDSA_44, 1312, 2560, 2420,
     "9f107644c1084526af3bc8098680b05499a2325a644e388fb4f970e058d19d46",
     "04bf6b9f579166a627961dfc5c3bf9717df868db88863856356c4668c8b56b0b",
     "4d9736a262364bfe30a6d3d94dc5761f3f60316fafedd7c78156c3641f7a662a"},
    {CCMLDSA_65, 1952, 4032, 3309,
     "d666806e11cee19a7c989f7445f90dd419cf4d2d51db8c0fdb4c0f0a542238c9",
     "9f1e24f47795fe50040384e3d6183988047170fa2d866406b70fe0a3f8216063",
     "1494cfed0b3c18c0b8534b86460e06cec9ae1b8f0ced906dc8b140241a1ac738"},
    {CCMLDSA_87, 2592, 4896, 4627,
     "91dc389cfaa01470b7f66eee45a4ae9026d154817c754dfe22298b3fa241ffcd",
     "764d3e223ed90c07bc91a0ab6ecd170e5c66ffe39f7039298596039a36005435",
     "8f03e353d5c3d3d1f8d7348a1c56008fba78a7b73c10b95a583d53b27a863cb2"},
};

int main(void)
{
    static const uint8_t msg[] = {'h', 'e', 'l', 'l', 'o'};
    static const uint8_t other[] = {'h', 'e', 'l', 'l', 'p'};
    uint8_t xi[CCMLDSA_SEED_NBYTES];
    uint8_t rnd[CCMLDSA_RND_NBYTES];
    uint8_t pk[2592];
    uint8_t sk[4896];
    uint8_t sig[4627];
    uint8_t sig2[4627];
    unsigned i;

    for (i = 0; i < sizeof(xi); i++) {
        xi[i] = (uint8_t)i;
    }
    memset(rnd, 0, sizeof(rnd));

    expect(ccmldsa_pk_nbytes(CCMLDSA_44) == 1312 && ccmldsa_sk_nbytes(CCMLDSA_44) == 2560 &&
               ccmldsa_sig_nbytes(CCMLDSA_44) == 2420,
           "44 sizes");
    expect(ccmldsa_pk_nbytes(CCMLDSA_65) == 1952 && ccmldsa_sk_nbytes(CCMLDSA_65) == 4032 &&
               ccmldsa_sig_nbytes(CCMLDSA_65) == 3309,
           "65 sizes");
    expect(ccmldsa_pk_nbytes(CCMLDSA_87) == 2592 && ccmldsa_sk_nbytes(CCMLDSA_87) == 4896 &&
               ccmldsa_sig_nbytes(CCMLDSA_87) == 4627,
           "87 sizes");

    for (i = 0; i < 3; i++) {
        const struct kat *k = &kats[i];
        char got[65];

        expect(ccmldsa_keygen(k->param, xi, pk, sk) == 0, "keygen returns 0");
        digest_hex(pk, k->pk_nbytes, got);
        expect(strcmp(got, k->pk_sha256) == 0, "public key digest");
        digest_hex(sk, k->sk_nbytes, got);
        expect(strcmp(got, k->sk_sha256) == 0, "secret key digest");

        expect(ccmldsa_sign(k->param, sk, rnd, msg, sizeof(msg), sig) == 0, "sign returns 0");
        digest_hex(sig, k->sig_nbytes, got);
        expect(strcmp(got, k->sig_sha256) == 0, "signature digest");

        expect(ccmldsa_verify(k->param, pk, msg, sizeof(msg), sig) == 0, "verifies");

        expect(ccmldsa_sign(k->param, sk, rnd, msg, sizeof(msg), sig2) == 0 &&
                   memcmp(sig, sig2, k->sig_nbytes) == 0,
               "deterministic for the zero hedging value");

        sig[0] ^= 0x01;
        expect(ccmldsa_verify(k->param, pk, msg, sizeof(msg), sig) != 0, "rejects a tampered c~");
        sig[0] ^= 0x01;

        expect(ccmldsa_verify(k->param, pk, other, sizeof(other), sig) != 0,
               "rejects another message");

        pk[0] ^= 0x01;
        expect(ccmldsa_verify(k->param, pk, msg, sizeof(msg), sig) != 0, "rejects a tampered key");
        pk[0] ^= 0x01;
    }

    expect(ccmldsa_keygen((enum ccmldsa_param)7, xi, pk, sk) == -1, "bad parameter set");
    expect(ccmldsa_sign(CCMLDSA_44, NULL, rnd, msg, sizeof(msg), sig) == -1, "NULL secret key");
    expect(ccmldsa_sign((enum ccmldsa_param)7, sk, rnd, msg, sizeof(msg), sig) == -1,
           "sign refuses a bad parameter set");
    expect(ccmldsa_keygen(CCMLDSA_44, xi, pk, sk) == 0 &&
               ccmldsa_sign(CCMLDSA_44, sk, rnd, msg, sizeof(msg), sig) == 0 &&
               ccmldsa_sign(CCMLDSA_44, sk, NULL, msg, sizeof(msg), sig2) == 0 &&
               memcmp(sig, sig2, ccmldsa_sig_nbytes(CCMLDSA_44)) == 0,
           "no rnd is the deterministic variant");
    expect(ccmldsa_verify(CCMLDSA_44, NULL, msg, sizeof(msg), sig) == -1, "NULL public key");

    printf("libcc_kext_mldsa: %u passed, %u failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
