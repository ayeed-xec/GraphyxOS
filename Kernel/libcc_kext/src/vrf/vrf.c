/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ECVRF-EDWARDS25519-SHA512-TAI, RFC 9381: suite string 0x03 (section
 * 5.5), so every transcript below is the RFC's byte for byte — suite
 * octet, domain separator, fixed-order points, 0x00 tail. The host suite
 * pins Appendix B.3 (Examples 16-18), which fixes the proof, the public
 * key and the output for those secret keys.
 *
 * Prove (5.1): x is the clamped SHA-512(SK)[0..31] and SK is the RFC 8032
 * seed, so the public key is RFC 8032's too. H is the try-and-increment
 * map of 5.4.1.1 with the key's encoding as the salt; Gamma = [x]H; the
 * nonce is 5.4.2.2 — SHA-512(SHA-512(SK)[32..63] || H) mod L; c is the
 * first 16 bytes of 5.4.3's challenge over (Y, H, Gamma, [k]B, [k]H),
 * little-endian; s = k + c·x mod L.
 *
 * Verify (5.3): U = [s]B - [c]Y and V = [s]H - [c]Gamma, computed with a
 * negated scalar instead of point subtraction, and the challenge over
 * (Y, H, Gamma, U, V) must reproduce c. Key validation (5.4.5) is always
 * on: a small-order Y is refused.
 *
 * Output (5.2): SHA-512(suite || 0x03 || [8]Gamma || 0x00), 64 bytes.
 * Gamma, not the whole proof, carries the output, which is what gives the
 * VRF its uniqueness: [s]B - [c]Y == [k]B and [s]H - [c]Gamma == [k]H
 * only hold together for the one Gamma the prover committed to.
 */

#include <corecrypto/ccdigest.h>
#include <corecrypto/cced25519.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha2.h>
#include <corecrypto/ccvrf.h>
#include <stddef.h>

#define CCVRF_C_NBYTES 16u
#define CCVRF_POINT_NBYTES 32u
#define CCVRF_PROOF_POINT 0u
#define CCVRF_PROOF_C 32u
#define CCVRF_PROOF_S 48u

/* The group order L, little-endian: 2^252 + 27742317777372353535851937790883648493. */
static const unsigned char ccvrf_order_l[32] = {
    0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10,
};

/* The encoded identity element: 0x01 followed by zeros. */
static const unsigned char ccvrf_identity[32] = {0x01};

/* edwards25519's cofactor, as a scalar operand. */
static const unsigned char ccvrf_cofactor[32] = {8};

/* One buffer of a hashing chain; a zero-length part is skipped, so a caller
 * may pass a NULL message of length 0. */
struct ccvrf_part {
    const unsigned char *bytes;
    size_t nbytes;
};

static void sha512_parts(const struct ccvrf_part *parts, size_t count, unsigned char out[64])
{
    const struct ccdigest_info *di = ccsha512_di();
    size_t i;

    ccdigest_di_decl(di, ctx);

    ccdigest_init(di, ctx);
    for (i = 0; i < count; i++) {
        if (parts[i].nbytes != 0) {
            ccdigest_update(di, ctx, parts[i].nbytes, parts[i].bytes);
        }
    }
    ccdigest_final(di, ctx, out);
}

const struct ccvrf_info *ccvrf_factory_irtfdraft03(void)
{
    static const struct ccvrf_info info = {{0x03}};

    return &info;
}

static int ge_is_identity(const struct cced25519_ge *p)
{
    unsigned char encoded[32];
    unsigned int diff = 0;
    size_t i;

    cced25519_ge_encode(encoded, p);
    for (i = 0; i < sizeof encoded; i++) {
        diff |= (unsigned int)(encoded[i] ^ ccvrf_identity[i]);
    }

    return diff == 0;
}

/* 5.4.1.1 with interpret_hash_value_as_a_point(s) = string_to_point(s[0..31]):
 * ctr = 0, 1, ... until the hashed string decodes to a point that is not the
 * identity. Step 5.d multiplies the decoded point by the cofactor, which is 8
 * for edwards25519 — leave it out and every hash lands on a different point
 * from the standard's. The salt is the public key's encoding. */
static int hash_to_point(const struct ccvrf_info *info, const unsigned char pub[32],
                         const unsigned char *message, size_t message_nbytes,
                         struct cced25519_ge *h)
{
    const unsigned char front = 0x01;
    const unsigned char back = 0x00;
    unsigned char digest[64];
    unsigned int ctr;

    for (ctr = 0; ctr < 256u; ctr++) {
        const unsigned char ctr_byte = (unsigned char)ctr;
        const struct ccvrf_part parts[6] = {
            {info->suite_string, 1},   {&front, 1},    {pub, CCVRF_POINT_NBYTES},
            {message, message_nbytes}, {&ctr_byte, 1}, {&back, 1},
        };
        struct cced25519_ge mapped;

        sha512_parts(parts, 6, digest);
        if (cced25519_ge_decode(&mapped, digest) != 0) {
            continue;
        }
        cced25519_ge_scalarmult(h, &mapped, ccvrf_cofactor);
        if (!ge_is_identity(h)) {
            return 0;
        }
    }

    return -1;
}

/* 5.4.3 over five points: c is the first cLen bytes of the digest,
 * little-endian, kept zero-extended so it can be a scalar operand. */
static void challenge(const struct ccvrf_info *info, const struct cced25519_ge *p1,
                      const struct cced25519_ge *p2, const struct cced25519_ge *p3,
                      const struct cced25519_ge *p4, const struct cced25519_ge *p5,
                      unsigned char c[32])
{
    const struct cced25519_ge *points[5];
    const unsigned char front = 0x02;
    const unsigned char back = 0x00;
    unsigned char transcript[1 + 5 * CCVRF_POINT_NBYTES + 1];
    unsigned char digest[64];
    struct ccvrf_part parts[2];
    size_t i;

    points[0] = p1;
    points[1] = p2;
    points[2] = p3;
    points[3] = p4;
    points[4] = p5;

    /* point_to_string is the identity on a 32-byte encoding, so the five
     * encodings go straight into one buffer in the RFC's order. */
    transcript[0] = front;
    for (i = 0; i < 5; i++) {
        cced25519_ge_encode(transcript + 1 + i * CCVRF_POINT_NBYTES, points[i]);
    }
    transcript[sizeof transcript - 1] = back;

    parts[0].bytes = info->suite_string;
    parts[0].nbytes = 1;
    parts[1].bytes = transcript;
    parts[1].nbytes = sizeof transcript;

    sha512_parts(parts, 2, digest);

    memcpy(c, digest, CCVRF_C_NBYTES);
    memset(c + CCVRF_C_NBYTES, 0, 32 - CCVRF_C_NBYTES);
}

/* x from the seed's hash, clamped as RFC 8032 5.1.5 does; `prefix` is the
 * second half of the same hash, the nonce's key material. */
static void derive_scalar(const unsigned char secret[32], unsigned char x[32],
                          unsigned char prefix[32])
{
    struct ccvrf_part parts[1];
    unsigned char digest[64];

    parts[0].bytes = secret;
    parts[0].nbytes = 32;
    sha512_parts(parts, 1, digest);

    memcpy(x, digest, 32);
    x[0] &= 248u;
    x[31] &= 127u;
    x[31] |= 64u;
    memcpy(prefix, digest + 32, 32);
}

/* -s mod L as a scalar operand, which turns a point subtraction into an
 * addition. The inputs are the 128-bit challenge or a canonical s. */
static void scalar_negate(unsigned char out[32], const unsigned char s[32])
{
    unsigned int borrow = 0;
    size_t i;

    for (i = 0; i < 32; i++) {
        unsigned int sub = (unsigned int)s[i] + borrow;

        out[i] = (unsigned char)((unsigned int)ccvrf_order_l[i] - sub);
        borrow = (unsigned int)ccvrf_order_l[i] < sub ? 1u : 0u;
    }
}

int ccvrf_derive_public_key(unsigned char pub[CCVRF_KEYSIZE_PUBLIC], size_t priv_nbytes,
                            const unsigned char *priv)
{
    struct cced25519_ge base;
    struct cced25519_ge y;
    unsigned char x[32];
    unsigned char prefix[32];

    if (pub == NULL || priv == NULL || priv_nbytes != CCVRF_KEYSIZE_PRIVATE) {
        return -1;
    }
    if (cced25519_ge_base(&base) != 0) {
        return -1;
    }

    derive_scalar(priv, x, prefix);
    cced25519_ge_scalarmult(&y, &base, x);
    cced25519_ge_encode(pub, &y);

    return 0;
}

int ccvrf_prove(const struct ccvrf_info *info, const unsigned char *secret, size_t secret_nbytes,
                const unsigned char *message, size_t message_nbytes, unsigned char *output,
                unsigned char *proof)
{
    struct cced25519_ge base;
    struct cced25519_ge y;
    struct cced25519_ge h;
    struct cced25519_ge gamma;
    struct cced25519_ge kb;
    struct cced25519_ge kh;
    unsigned char pub[CCVRF_KEYSIZE_PUBLIC];
    unsigned char x[32];
    unsigned char prefix[32];
    unsigned char h_string[CCVRF_POINT_NBYTES];
    unsigned char nonce[32];
    unsigned char c[32];
    unsigned char s[32];
    unsigned char digest[64];

    if (info == NULL || secret == NULL || secret_nbytes != CCVRF_KEYSIZE_PRIVATE ||
        (message == NULL && message_nbytes != 0) || output == NULL || proof == NULL) {
        return -1;
    }
    if (cced25519_ge_base(&base) != 0) {
        return -1;
    }

    derive_scalar(secret, x, prefix);
    cced25519_ge_scalarmult(&y, &base, x);
    cced25519_ge_encode(pub, &y);

    if (hash_to_point(info, pub, message, message_nbytes, &h) != 0) {
        return -1;
    }
    cced25519_ge_encode(h_string, &h);
    cced25519_ge_scalarmult(&gamma, &h, x);

    /* 5.4.2.2: k = SHA-512(SHA-512(SK)[32..63] || h_string) mod L. */
    {
        const struct ccvrf_part parts[2] = {
            {prefix, sizeof prefix},
            {h_string, sizeof h_string},
        };

        sha512_parts(parts, 2, digest);
        cced25519_sc_reduce(nonce, digest, sizeof digest);
    }

    cced25519_ge_scalarmult(&kb, &base, nonce);
    cced25519_ge_scalarmult(&kh, &h, nonce);

    challenge(info, &y, &h, &gamma, &kb, &kh, c);
    cced25519_sc_muladd(s, c, x, nonce);

    cced25519_ge_encode(proof + CCVRF_PROOF_POINT, &gamma);
    memcpy(proof + CCVRF_PROOF_C, c, CCVRF_C_NBYTES);
    memcpy(proof + CCVRF_PROOF_S, s, sizeof s);

    return ccvrf_proof_to_hash(info, proof, CCVRFProof_SIZE, output);
}

int ccvrf_verify(const struct ccvrf_info *info, const unsigned char *pub, size_t pub_nbytes,
                 const unsigned char *message, size_t message_nbytes, const unsigned char *proof,
                 size_t proof_nbytes, unsigned char *output)
{
    struct cced25519_ge base;
    struct cced25519_ge y;
    struct cced25519_ge h;
    struct cced25519_ge gamma;
    struct cced25519_ge sb;
    struct cced25519_ge sh;
    struct cced25519_ge cy;
    struct cced25519_ge cg;
    struct cced25519_ge u;
    struct cced25519_ge v;
    unsigned char neg_c[32];
    unsigned char s[32];
    unsigned char c[32];
    unsigned char expected[32];

    if (info == NULL || pub == NULL || pub_nbytes != CCVRF_KEYSIZE_PUBLIC ||
        (message == NULL && message_nbytes != 0) || proof == NULL ||
        proof_nbytes != CCVRFProof_SIZE || output == NULL) {
        return -1;
    }

    /* 5.3 steps 1-3: a valid point, and 5.4.5's key validation. */
    if (cced25519_ge_decode(&y, pub) != 0 || cced25519_ge_is_small_order(&y)) {
        return -1;
    }

    /* 5.4.4: Gamma decodes, s is canonical. */
    if (cced25519_ge_decode(&gamma, proof + CCVRF_PROOF_POINT) != 0) {
        return -1;
    }
    memcpy(s, proof + CCVRF_PROOF_S, sizeof s);
    if (cced25519_sc_is_canonical(s) == 0) {
        return -1;
    }

    if (hash_to_point(info, pub, message, message_nbytes, &h) != 0) {
        return -1;
    }
    if (cced25519_ge_base(&base) != 0) {
        return -1;
    }

    memcpy(c, proof + CCVRF_PROOF_C, CCVRF_C_NBYTES);
    memset(c + CCVRF_C_NBYTES, 0, 32 - CCVRF_C_NBYTES);
    scalar_negate(neg_c, c);

    cced25519_ge_scalarmult(&sb, &base, s);
    cced25519_ge_scalarmult(&sh, &h, s);
    cced25519_ge_scalarmult(&cy, &y, neg_c);
    cced25519_ge_scalarmult(&cg, &gamma, neg_c);
    cced25519_ge_add(&u, &sb, &cy);
    cced25519_ge_add(&v, &sh, &cg);

    challenge(info, &y, &h, &gamma, &u, &v, expected);
    /* cc_cmp_safe is 1 when a byte differed and 0 when the buffers match. */
    if (cc_cmp_safe(CCVRF_C_NBYTES, expected, proof + CCVRF_PROOF_C) != 0) {
        return -1;
    }

    return ccvrf_proof_to_hash(info, proof, proof_nbytes, output);
}

int ccvrf_proof_to_hash(const struct ccvrf_info *info, const unsigned char *proof,
                        size_t proof_nbytes, unsigned char output[CCVRFOutput_SIZE])
{
    const unsigned char front = 0x03;
    const unsigned char back = 0x00;
    const unsigned char cofactor[32] = {8};
    struct cced25519_ge gamma;
    struct cced25519_ge cg;
    unsigned char gamma_string[CCVRF_POINT_NBYTES];
    unsigned char digest[64];
    struct ccvrf_part parts[4];

    if (info == NULL || proof == NULL || proof_nbytes != CCVRFProof_SIZE || output == NULL) {
        return -1;
    }
    if (cced25519_ge_decode(&gamma, proof + CCVRF_PROOF_POINT) != 0) {
        return -1;
    }
    if (cced25519_sc_is_canonical(proof + CCVRF_PROOF_S) == 0) {
        return -1;
    }

    cced25519_ge_scalarmult(&cg, &gamma, cofactor);
    cced25519_ge_encode(gamma_string, &cg);

    parts[0].bytes = info->suite_string;
    parts[0].nbytes = 1;
    parts[1].bytes = &front;
    parts[1].nbytes = 1;
    parts[2].bytes = gamma_string;
    parts[2].nbytes = sizeof gamma_string;
    parts[3].bytes = &back;
    parts[3].nbytes = 1;

    sha512_parts(parts, 4, digest);
    memcpy(output, digest, CCVRFOutput_SIZE);

    return 0;
}
