/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ccvrf: ECVRF-EDWARDS25519-SHA512-TAI of RFC 9381.
 *
 * The expected values are the standard's, not this implementation's:
 * Appendix B.3, Examples 16-18, pin the public key, the 80-byte proof
 * and the 64-byte beta for three seeds and three messages. Example 16
 * has the empty message, Example 17's alpha needs a second
 * try-and-increment attempt, so the retry loop and the empty-message
 * hashing are both covered by a standard vector.
 *
 * Around those vectors: a round-trip over deterministic messages of
 * eight lengths, determinism of the proof, distinct outputs for
 * distinct messages, and refusal of every tampered field (Gamma, c, s),
 * a tampered message, a wrong key, a non-canonical s, a small-order or
 * malformed Gamma or key, and malformed arguments. The refusals are
 * error returns, never a crash.
 */

#include <corecrypto/cced25519.h>
#include <corecrypto/ccvrf.h>
#include <stdio.h>
#include <string.h>

static int failures;
static int checks;

static int check(int condition, const char *what)
{
    checks++;
    if (condition == 0) {
        failures++;
        printf("libcc_kext_vrf: FAIL: %s\n", what);
    }

    return condition;
}

struct vrf_vector {
    const char *name;
    unsigned char sk[32];
    unsigned char pk[32];
    const unsigned char *alpha;
    size_t alpha_nbytes;
    unsigned char pi[80];
    unsigned char beta[64];
};

static const struct vrf_vector vectors[] = {
    /* RFC 9381 Appendix B.3, Example 16. */
    {"example 16",
     {
         0x9d, 0x61, 0xb1, 0x9d, 0xef, 0xfd, 0x5a, 0x60, 0xba, 0x84, 0x4a,
         0xf4, 0x92, 0xec, 0x2c, 0xc4, 0x44, 0x49, 0xc5, 0x69, 0x7b, 0x32,
         0x69, 0x19, 0x70, 0x3b, 0xac, 0x03, 0x1c, 0xae, 0x7f, 0x60,
     },
     {
         0xd7, 0x5a, 0x98, 0x01, 0x82, 0xb1, 0x0a, 0xb7, 0xd5, 0x4b, 0xfe,
         0xd3, 0xc9, 0x64, 0x07, 0x3a, 0x0e, 0xe1, 0x72, 0xf3, 0xda, 0xa6,
         0x23, 0x25, 0xaf, 0x02, 0x1a, 0x68, 0xf7, 0x07, 0x51, 0x1a,
     },
     NULL,
     0,
     {
         0x86, 0x57, 0x10, 0x66, 0x90, 0xb5, 0x52, 0x62, 0x45, 0xa9, 0x2b, 0x00, 0x3b, 0xb0,
         0x79, 0xcc, 0xd1, 0xa9, 0x21, 0x30, 0x47, 0x76, 0x71, 0xf6, 0xfc, 0x01, 0xad, 0x16,
         0xf2, 0x6f, 0x72, 0x3f, 0x26, 0xf8, 0xa5, 0x7c, 0xca, 0xed, 0x74, 0xee, 0x1b, 0x19,
         0x0b, 0xed, 0x1f, 0x47, 0x9d, 0x97, 0x27, 0xd2, 0xd0, 0xf9, 0xb0, 0x05, 0xa6, 0xe4,
         0x56, 0xa3, 0x5d, 0x4f, 0xb0, 0xda, 0xab, 0x12, 0x68, 0xa1, 0xb0, 0xdb, 0x10, 0x83,
         0x6d, 0x98, 0x26, 0xa5, 0x28, 0xca, 0x76, 0x56, 0x78, 0x05,
     },
     {
         0x90, 0xcf, 0x1d, 0xf3, 0xb7, 0x03, 0xcc, 0xe5, 0x9e, 0x2a, 0x35, 0xb9, 0x25,
         0xd4, 0x11, 0x16, 0x40, 0x68, 0x26, 0x9d, 0x7b, 0x2d, 0x29, 0xf3, 0x30, 0x1c,
         0x03, 0xdd, 0x75, 0x78, 0x76, 0xff, 0x66, 0xb7, 0x1d, 0xda, 0x49, 0xd2, 0xde,
         0x59, 0xd0, 0x34, 0x50, 0x45, 0x1a, 0xf0, 0x26, 0x79, 0x8e, 0x8f, 0x81, 0xcd,
         0x2e, 0x33, 0x3d, 0xe5, 0xcd, 0xf4, 0xf3, 0xe1, 0x40, 0xfd, 0xd8, 0xae,
     }},

    /* RFC 9381 Appendix B.3, Example 17. */
    {"example 17",
     {
         0x4c, 0xcd, 0x08, 0x9b, 0x28, 0xff, 0x96, 0xda, 0x9d, 0xb6, 0xc3,
         0x46, 0xec, 0x11, 0x4e, 0x0f, 0x5b, 0x8a, 0x31, 0x9f, 0x35, 0xab,
         0xa6, 0x24, 0xda, 0x8c, 0xf6, 0xed, 0x4f, 0xb8, 0xa6, 0xfb,
     },
     {
         0x3d, 0x40, 0x17, 0xc3, 0xe8, 0x43, 0x89, 0x5a, 0x92, 0xb7, 0x0a,
         0xa7, 0x4d, 0x1b, 0x7e, 0xbc, 0x9c, 0x98, 0x2c, 0xcf, 0x2e, 0xc4,
         0x96, 0x8c, 0xc0, 0xcd, 0x55, 0xf1, 0x2a, 0xf4, 0x66, 0x0c,
     },
     (const unsigned char[]){
         0x72,
     },
     1,
     {
         0xf3, 0x14, 0x1c, 0xd3, 0x82, 0xdc, 0x42, 0x90, 0x9d, 0x19, 0xec, 0x51, 0x10, 0x46,
         0x9e, 0x4f, 0xea, 0xe1, 0x83, 0x00, 0xe9, 0x4f, 0x30, 0x45, 0x90, 0xab, 0xdc, 0xed,
         0x48, 0xae, 0xd5, 0x93, 0x3b, 0xf0, 0x86, 0x4a, 0x62, 0x55, 0x8b, 0x3e, 0xd7, 0xf2,
         0xfe, 0xa4, 0x5c, 0x92, 0xa4, 0x65, 0x30, 0x1b, 0x3b, 0xbf, 0x5e, 0x3e, 0x54, 0xdd,
         0xf2, 0xd9, 0x35, 0xbe, 0x3b, 0x67, 0x92, 0x6d, 0xa3, 0xef, 0x39, 0x22, 0x6b, 0xbc,
         0x35, 0x5b, 0xdc, 0x98, 0x50, 0x11, 0x2c, 0x8f, 0x4b, 0x02,
     },
     {
         0xeb, 0x44, 0x40, 0x66, 0x5d, 0x38, 0x91, 0xd6, 0x68, 0xe7, 0xe0, 0xfc, 0xaf,
         0x58, 0x7f, 0x1b, 0x4b, 0xd7, 0xfb, 0xfe, 0x99, 0xd0, 0xeb, 0x22, 0x11, 0xcc,
         0xec, 0x90, 0x49, 0x63, 0x10, 0xeb, 0x5e, 0x33, 0x82, 0x1b, 0xc6, 0x13, 0xef,
         0xb9, 0x4d, 0xb5, 0xe5, 0xb5, 0x4c, 0x70, 0xa8, 0x48, 0xa0, 0xbe, 0xf4, 0x55,
         0x3a, 0x41, 0xbe, 0xfc, 0x57, 0x66, 0x3b, 0x56, 0x37, 0x3a, 0x50, 0x31,
     }},

    /* RFC 9381 Appendix B.3, Example 18. */
    {"example 18",
     {
         0xc5, 0xaa, 0x8d, 0xf4, 0x3f, 0x9f, 0x83, 0x7b, 0xed, 0xb7, 0x44,
         0x2f, 0x31, 0xdc, 0xb7, 0xb1, 0x66, 0xd3, 0x85, 0x35, 0x07, 0x6f,
         0x09, 0x4b, 0x85, 0xce, 0x3a, 0x2e, 0x0b, 0x44, 0x58, 0xf7,
     },
     {
         0xfc, 0x51, 0xcd, 0x8e, 0x62, 0x18, 0xa1, 0xa3, 0x8d, 0xa4, 0x7e,
         0xd0, 0x02, 0x30, 0xf0, 0x58, 0x08, 0x16, 0xed, 0x13, 0xba, 0x33,
         0x03, 0xac, 0x5d, 0xeb, 0x91, 0x15, 0x48, 0x90, 0x80, 0x25,
     },
     (const unsigned char[]){
         0xaf,
         0x82,
     },
     2,
     {
         0x9b, 0xc0, 0xf7, 0x91, 0x19, 0xcc, 0x56, 0x04, 0xbf, 0x02, 0xd2, 0x3b, 0x4c, 0xae,
         0xde, 0x71, 0x39, 0x3c, 0xed, 0xfb, 0xb1, 0x91, 0x43, 0x4d, 0xd0, 0x16, 0xd3, 0x01,
         0x77, 0xcc, 0xbf, 0x80, 0x96, 0xbb, 0x47, 0x4e, 0x53, 0x89, 0x5c, 0x36, 0x2d, 0x86,
         0x28, 0xee, 0x9f, 0x9e, 0xa3, 0xc0, 0xe5, 0x2c, 0x7a, 0x5c, 0x69, 0x1b, 0x6c, 0x18,
         0xc9, 0x97, 0x98, 0x66, 0x56, 0x8a, 0xdd, 0x7a, 0x2d, 0x41, 0xb0, 0x0b, 0x05, 0x08,
         0x1e, 0xd0, 0xf5, 0x8e, 0xe5, 0xe3, 0x1b, 0x3a, 0x97, 0x0e,
     },
     {
         0x64, 0x54, 0x27, 0xe5, 0xd0, 0x0c, 0x62, 0xa2, 0x3f, 0xb7, 0x03, 0x73, 0x2f,
         0xa5, 0xd8, 0x92, 0x94, 0x09, 0x35, 0x94, 0x21, 0x01, 0xe4, 0x56, 0xec, 0xca,
         0x7b, 0xb2, 0x17, 0xc6, 0x1c, 0x45, 0x21, 0x18, 0xfe, 0xc1, 0x21, 0x92, 0x02,
         0xa0, 0xed, 0xcf, 0x03, 0x8b, 0xb6, 0x37, 0x32, 0x41, 0x57, 0x8b, 0xe7, 0x21,
         0x7b, 0xa8, 0x5a, 0x26, 0x87, 0xf7, 0xa0, 0x31, 0x0b, 0x2d, 0xf1, 0x9f,
     }},
};

/* The 32-byte group order L as a non-canonical s: s >= q must be refused.
 * L = 2^252 + 27742317777372353535851937790883648493, little-endian; the
 * scalar checks below tie this constant to the library's own arithmetic. */
static const unsigned char order_l[32] = {
    0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10,
};

/* A fixed linear congruential sequence: the messages are deterministic, so a
 * failure reproduces. */
static void fill(unsigned char *buf, size_t nbytes, unsigned int seed)
{
    unsigned int state = seed * 2654435761u + 1u;
    size_t i;

    for (i = 0; i < nbytes; i++) {
        state = state * 1103515245u + 12345u;
        buf[i] = (unsigned char)(state >> 16);
    }
}

static void scalar_order(void)
{
    unsigned char l_minus_one[32];
    unsigned char one[32] = {1};
    unsigned char zero[32] = {0};
    unsigned char product[32];

    memcpy(l_minus_one, order_l, sizeof order_l);
    l_minus_one[0] -= 1;

    /* (L - 1) * 1 + 1 == 0 mod L, and only the byte below L is canonical:
     * the constant above is the library's L, not a transcription of it. */
    cced25519_sc_muladd(product, l_minus_one, one, one);
    check(memcmp(product, zero, sizeof product) == 0,
          "(L-1)*1+1 reduces to zero, so the suite's L is the library's");
    check(cced25519_sc_is_canonical(l_minus_one) != 0, "L-1 is a canonical scalar");
    check(cced25519_sc_is_canonical(order_l) == 0, "L itself is not a canonical scalar");
}

static void standard_vectors(void)
{
    const struct ccvrf_info *info = ccvrf_factory_irtfdraft03();
    size_t v;

    check(info != NULL && info->suite_string[0] == 0x03,
          "the factory's suite string is RFC 9381's TAI octet");

    for (v = 0; v < sizeof vectors / sizeof vectors[0]; v++) {
        const struct vrf_vector *vec = &vectors[v];
        unsigned char pub[32];
        unsigned char proof[80];
        unsigned char output[64];
        char what[128];

        snprintf(what, sizeof what, "%s: derive_public_key", vec->name);
        check(ccvrf_derive_public_key(pub, 32, vec->sk) == 0 && memcmp(pub, vec->pk, 32) == 0,
              what);

        memset(proof, 0, sizeof proof);
        memset(output, 0, sizeof output);
        snprintf(what, sizeof what, "%s: prove yields the RFC's proof", vec->name);
        check(ccvrf_prove(info, vec->sk, 32, vec->alpha, vec->alpha_nbytes, output, proof) == 0 &&
                  memcmp(proof, vec->pi, sizeof proof) == 0,
              what);

        snprintf(what, sizeof what, "%s: prove yields the RFC's beta", vec->name);
        check(memcmp(output, vec->beta, sizeof output) == 0, what);

        memset(output, 0, sizeof output);
        snprintf(what, sizeof what, "%s: verify accepts and returns beta", vec->name);
        check(ccvrf_verify(info, vec->pk, 32, vec->alpha, vec->alpha_nbytes, vec->pi,
                           sizeof vec->pi, output) == 0 &&
                  memcmp(output, vec->beta, sizeof output) == 0,
              what);

        memset(output, 0, sizeof output);
        snprintf(what, sizeof what, "%s: proof_to_hash matches beta", vec->name);
        check(ccvrf_proof_to_hash(info, vec->pi, sizeof vec->pi, output) == 0 &&
                  memcmp(output, vec->beta, sizeof output) == 0,
              what);
    }
}

static void tampered_proofs(void)
{
    const struct ccvrf_info *info = ccvrf_factory_irtfdraft03();
    const struct vrf_vector *vec = &vectors[0];
    unsigned char proof[80];
    unsigned char output[64];
    unsigned char alpha = 0x72;
    size_t field;

    /* The three fields of the proof, each with one bit flipped. */
    for (field = 0; field < 3; field++) {
        static const size_t offsets[3] = {0, 32, 48};
        const char *names[3] = {"flipped-Gamma", "flipped-c", "flipped-s"};
        char what[96];

        memcpy(proof, vec->pi, sizeof proof);
        proof[offsets[field]] ^= 0x01;
        snprintf(what, sizeof what, "a %s proof is refused", names[field]);
        check(ccvrf_verify(info, vec->pk, 32, vec->alpha, vec->alpha_nbytes, proof, sizeof proof,
                           output) != 0,
              what);
    }

    check(ccvrf_verify(info, vec->pk, 32, &alpha, 1, vec->pi, sizeof vec->pi, output) != 0,
          "a proof for one message is refused for another");
    check(ccvrf_verify(info, vectors[2].pk, 32, vec->alpha, vec->alpha_nbytes, vec->pi,
                       sizeof vec->pi, output) != 0,
          "a proof is refused under another public key");

    /* s >= q: non-canonical, refused by both entry points. */
    memcpy(proof, vec->pi, sizeof proof);
    memcpy(proof + 48, order_l, sizeof order_l);
    check(ccvrf_verify(info, vec->pk, 32, vec->alpha, vec->alpha_nbytes, proof, sizeof proof,
                       output) != 0,
          "a non-canonical s is refused");
    check(ccvrf_proof_to_hash(info, proof, sizeof proof, output) != 0,
          "proof_to_hash refuses a non-canonical s");

    /* Gamma that is not a point: every byte 0xff. */
    memcpy(proof, vec->pi, sizeof proof);
    memset(proof, 0xff, 32);
    check(ccvrf_verify(info, vec->pk, 32, vec->alpha, vec->alpha_nbytes, proof, sizeof proof,
                       output) != 0,
          "a Gamma that is not a curve point is refused");
    check(ccvrf_proof_to_hash(info, proof, sizeof proof, output) != 0,
          "proof_to_hash refuses a Gamma that is not a curve point");

    /* Gamma with the identity's encoding: the map never returns it, so a
     * proof carrying it is not one this suite issues. */
    memcpy(proof, vec->pi, sizeof proof);
    memset(proof, 0, 32);
    proof[0] = 0x01;
    check(ccvrf_verify(info, vec->pk, 32, vec->alpha, vec->alpha_nbytes, proof, sizeof proof,
                       output) != 0,
          "a proof with the identity as Gamma is refused");
}

static void malformed_keys(void)
{
    const struct ccvrf_info *info = ccvrf_factory_irtfdraft03();
    const struct vrf_vector *vec = &vectors[0];
    unsigned char pub[32];
    unsigned char output[64];

    memset(pub, 0, sizeof pub);
    pub[0] = 0x01;
    check(ccvrf_verify(info, pub, 32, vec->alpha, vec->alpha_nbytes, vec->pi, sizeof vec->pi,
                       output) != 0,
          "a small-order public key is refused");

    memset(pub, 0xff, sizeof pub);
    check(ccvrf_verify(info, pub, 32, vec->alpha, vec->alpha_nbytes, vec->pi, sizeof vec->pi,
                       output) != 0,
          "a public key that is not a curve point is refused");
}

static void argument_refusals(void)
{
    const struct ccvrf_info *info = ccvrf_factory_irtfdraft03();
    const struct vrf_vector *vec = &vectors[0];
    unsigned char pub[32];
    unsigned char proof[80];
    unsigned char output[64];

    check(ccvrf_derive_public_key(NULL, 32, vec->sk) != 0,
          "derive_public_key refuses a NULL output");
    check(ccvrf_derive_public_key(pub, 32, NULL) != 0, "derive_public_key refuses a NULL secret");
    check(ccvrf_derive_public_key(pub, 31, vec->sk) != 0,
          "derive_public_key refuses 31 secret bytes");

    check(ccvrf_prove(NULL, vec->sk, 32, NULL, 0, output, proof) != 0,
          "prove refuses a NULL factory");
    check(ccvrf_prove(info, NULL, 32, NULL, 0, output, proof) != 0, "prove refuses a NULL secret");
    check(ccvrf_prove(info, vec->sk, 33, NULL, 0, output, proof) != 0,
          "prove refuses 33 secret bytes");
    check(ccvrf_prove(info, vec->sk, 32, NULL, 3, output, proof) != 0,
          "prove refuses a NULL message of non-zero length");
    check(ccvrf_prove(info, vec->sk, 32, NULL, 0, NULL, proof) != 0, "prove refuses a NULL output");
    check(ccvrf_prove(info, vec->sk, 32, NULL, 0, output, NULL) != 0, "prove refuses a NULL proof");

    check(ccvrf_verify(info, NULL, 32, NULL, 0, vec->pi, sizeof vec->pi, output) != 0,
          "verify refuses a NULL public key");
    check(ccvrf_verify(info, vec->pk, 31, NULL, 0, vec->pi, sizeof vec->pi, output) != 0,
          "verify refuses 31 public-key bytes");
    check(ccvrf_verify(info, vec->pk, 32, NULL, 0, vec->pi, 79, output) != 0,
          "verify refuses a 79-byte proof");
    check(ccvrf_verify(info, vec->pk, 32, NULL, 0, NULL, sizeof vec->pi, output) != 0,
          "verify refuses a NULL proof");
    check(ccvrf_verify(info, vec->pk, 32, NULL, 0, vec->pi, sizeof vec->pi, NULL) != 0,
          "verify refuses a NULL output");
    check(ccvrf_verify(info, vec->pk, 32, NULL, 2, vec->pi, sizeof vec->pi, output) != 0,
          "verify refuses a NULL message of non-zero length");
    check(ccvrf_verify(NULL, vec->pk, 32, NULL, 0, vec->pi, sizeof vec->pi, output) != 0,
          "verify refuses a NULL factory");

    check(ccvrf_proof_to_hash(info, vec->pi, 81, output) != 0,
          "proof_to_hash refuses an 81-byte proof");
    check(ccvrf_proof_to_hash(info, vec->pi, 80, NULL) != 0, "proof_to_hash refuses a NULL output");
    check(ccvrf_proof_to_hash(NULL, vec->pi, 80, output) != 0,
          "proof_to_hash refuses a NULL factory");
    check(ccvrf_proof_to_hash(info, NULL, 80, output) != 0, "proof_to_hash refuses a NULL proof");
}

static void round_trips(void)
{
    static const size_t lengths[] = {0, 1, 2, 3, 31, 32, 33, 1024};
    const struct ccvrf_info *info = ccvrf_factory_irtfdraft03();
    const struct vrf_vector *vec = &vectors[0];
    unsigned char message[1024];
    unsigned char proof[80];
    unsigned char again[80];
    unsigned char output[64];
    unsigned char other[64];
    size_t i;

    fill(message, sizeof message, 7);

    for (i = 0; i < sizeof lengths / sizeof lengths[0]; i++) {
        size_t nbytes = lengths[i];
        char what[96];

        memset(proof, 0, sizeof proof);
        memset(output, 0, sizeof output);
        snprintf(what, sizeof what, "round-trip of a %zu-byte message", nbytes);
        check(ccvrf_prove(info, vec->sk, 32, nbytes == 0 ? NULL : message, nbytes, output, proof) ==
                      0 &&
                  ccvrf_verify(info, vec->pk, 32, nbytes == 0 ? NULL : message, nbytes, proof,
                               sizeof proof, other) == 0 &&
                  memcmp(output, other, sizeof output) == 0,
              what);
    }

    /* Determinism: the same key and message give the same proof and output. */
    check(ccvrf_prove(info, vec->sk, 32, message, 33, output, proof) == 0 &&
              ccvrf_prove(info, vec->sk, 32, message, 33, other, again) == 0 &&
              memcmp(proof, again, sizeof proof) == 0 && memcmp(output, other, sizeof output) == 0,
          "proving is deterministic");

    /* Distinct messages give distinct outputs, and a proof stays bound to
     * its own message. */
    {
        unsigned char out_a[64];
        unsigned char out_b[64];
        unsigned char proof_b[80];

        check(ccvrf_prove(info, vec->sk, 32, message, 32, out_a, proof) == 0 &&
                  ccvrf_prove(info, vec->sk, 32, message, 33, out_b, proof_b) == 0 &&
                  memcmp(out_a, out_b, sizeof out_a) != 0,
              "distinct messages give distinct outputs");
        check(ccvrf_verify(info, vec->pk, 32, message, 32, proof_b, sizeof proof_b, other) != 0,
              "a longer message's proof does not verify for a shorter one");
        check(ccvrf_verify(info, vec->pk, 32, message, 33, proof, sizeof proof, other) != 0,
              "a shorter message's proof does not verify for a longer one");
    }

    /* A message of all zeros is not the absent message. */
    memset(message, 0, 32);
    check(ccvrf_prove(info, vec->sk, 32, message, 32, output, proof) == 0 &&
              memcmp(output, vec->beta, sizeof output) != 0,
          "a non-empty message does not hash as the empty one");
}

int main(void)
{
    scalar_order();
    standard_vectors();
    tampered_proofs();
    malformed_keys();
    argument_refusals();
    round_trips();

    printf("libcc_kext_vrf: %d passed, %d failed\n", checks - failures, failures);

    return failures == 0 ? 0 : 1;
}
