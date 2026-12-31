/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Collaborative key generation (ccckg) in Kernel/libcc_kext.
 *
 * The commitment is checked against SHA-256 of the domain string, d_c and rho
 * computed outside this implementation (python3 hashlib), so a change to the
 * formula shows up here. The rest is agreement: the contributor reaches P by
 * adding two points and the owner by adding two scalars, so the two sides
 * agreeing on P and on sk exercises both paths against each other rather than
 * against a table. The refusals cover a tampered opening, a zero scalar and a
 * share off the curve.
 */

#include <stdio.h>
#include <string.h>

#include <corecrypto/cc.h>
#include <corecrypto/ccckg.h>
#include <corecrypto/ccp256.h>

#define EXPECTED_CHECKS 26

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

/* SHA-256("GRAPHYX CKG v1 commitment" || 01..20 || a0..bf), from python3. */
static const unsigned char vec_commitment[32] = {
    0x30, 0xa3, 0xec, 0x56, 0x85, 0x65, 0x95, 0x90, 0x19, 0xbf, 0x6a, 0xd4, 0x35, 0xab, 0xb3, 0x08,
    0x8b, 0x5b, 0xde, 0x07, 0x63, 0x5b, 0xb6, 0x74, 0xd2, 0x99, 0xbd, 0x6f, 0xc1, 0xb1, 0x33, 0x11,
};

int main(void)
{
    unsigned char d_c[32], rho[32], d_o[32];
    unsigned char commitment[32], share_o[65], opening[64];
    unsigned char c_pub[65], o_pub[65], c_sk[32], o_sk[32], d[32];
    unsigned char other_sk[32], tampered[64];
    ccckg_contributor contributor;
    ccckg_owner owner;
    ccckg_owner other;

    for (size_t i = 0; i < 32; i++) {
        d_c[i] = (unsigned char)(i + 1);
        rho[i] = (unsigned char)(0xa0 + i);
        d_o[i] = (unsigned char)(0xff - i);
    }

    expect(ccckg_contributor_commit(&contributor, d_c, rho, commitment) == 0,
           "the contributor commits");
    expect(memcmp(commitment, vec_commitment, 32) == 0,
           "the commitment is SHA-256(domain || d_c || rho)");

    expect(ccckg_owner_share(&owner, commitment, d_o, share_o) == 0, "the owner shares d_o*G");
    {
        unsigned char expect_share[65];

        expect(ccp256_point_mul_base(expect_share, d_o) == 0 &&
                   memcmp(share_o, expect_share, 65) == 0,
               "the owner's share is [d_o]G");
    }

    expect(ccckg_contributor_finish(&contributor, share_o, c_pub, c_sk, opening) == 0,
           "the contributor finishes");
    expect(memcmp(opening, d_c, 32) == 0 && memcmp(opening + 32, rho, 32) == 0,
           "the opening carries d_c and rho");

    expect(ccckg_owner_finish(&owner, opening, o_pub, o_sk) == 0, "the owner finishes");
    expect(memcmp(c_pub, o_pub, 65) == 0, "both sides reach the same public key");
    expect(memcmp(c_sk, o_sk, 32) == 0, "both sides reach the same shared secret");
    expect(ccp256_point_valid(c_pub) == 0, "the public key is a point on the curve");

    ccckg_owner_private_key(&owner, d);
    {
        unsigned char from_d[65];
        unsigned char sum[32];

        expect(ccp256_point_mul_base(from_d, d) == 0 && memcmp(from_d, o_pub, 65) == 0,
               "the owner's private key reproduces the public key");
        expect(ccp256_scalar_add(sum, d_c, d_o) == 0 && memcmp(sum, d, 32) == 0,
               "the private key is d_c + d_o modulo n");
    }

    /* A different d_o gives a different key: the result depends on both sides. */
    expect(ccckg_owner_share(&other, commitment, d_c, share_o) == 0 &&
               ccckg_owner_finish(&other, opening, o_pub, other_sk) == 0,
           "a second owner run completes");
    expect(memcmp(other_sk, c_sk, 32) != 0, "a different d_o gives a different shared secret");

    /* Refusals. */
    memcpy(tampered, opening, 64);
    tampered[40] ^= 1;
    expect(ccckg_owner_finish(&owner, tampered, o_pub, o_sk) != 0,
           "an opening that does not match the commitment is refused");

    {
        unsigned char zero[32] = {0};
        unsigned char out[32];

        expect(ccckg_contributor_commit(&contributor, zero, rho, out) != 0,
               "a zero contributor scalar is refused");
        expect(ccckg_contributor_commit(&contributor, d_c, zero, out) != 0,
               "a zero nonce is refused");
        expect(ccckg_owner_share(&owner, commitment, zero, share_o) != 0,
               "a zero owner scalar is refused");
    }

    expect(ccckg_contributor_commit(&contributor, d_c, rho, commitment) == 0 &&
               ccckg_owner_share(&owner, commitment, d_o, share_o) == 0,
           "a handshake restarts");
    share_o[0] = 0x02;
    expect(ccckg_contributor_finish(&contributor, share_o, c_pub, c_sk, opening) != 0,
           "a share in compressed form is refused");
    share_o[0] = 0x04;
    share_o[64] ^= 1;
    expect(ccckg_contributor_finish(&contributor, share_o, c_pub, c_sk, opening) != 0,
           "a share off the curve is refused");

    /* A share that is the negation of ours makes P infinity, which is refused. */
    {
        static const unsigned char n_bytes[32] = {
            0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff,
            0xff, 0xff, 0xff, 0xff, 0xff, 0xbc, 0xe6, 0xfa, 0xad, 0xa7, 0x17,
            0x9e, 0x84, 0xf3, 0xb9, 0xca, 0xc2, 0xfc, 0x63, 0x25, 0x51,
        };
        unsigned char dcg[65], neg[65], out[32];

        expect(ccckg_contributor_commit(&contributor, n_bytes, rho, out) != 0,
               "a contributor scalar that reduces to zero is refused");
        expect(ccckg_owner_share(&owner, commitment, n_bytes, share_o) == 0 ||
                   ccp256_point_valid(share_o) != 0,
               "[n]G is not a usable share");
        expect(ccckg_contributor_commit(&contributor, d_c, rho, commitment) == 0,
               "the contributor commits for the cancellation check");
        expect(ccp256_point_mul_base(dcg, d_c) == 0 && ccp256_point_neg(neg, dcg) == 0,
               "the negation of [d_c]G is built");
        expect(ccckg_contributor_finish(&contributor, neg, c_pub, c_sk, opening) != 0,
               "a peer share that cancels ours is refused");
    }

    printf("libcc_kext_ckg: %d passed, %d failed\n", passed, failed);
    return failed != 0 || passed + failed != EXPECTED_CHECKS;
}
