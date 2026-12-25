/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SAE / Dragonfly (RFC 7664) in Kernel/libcc_kext.
 *
 * RFC 7664 carries no test vectors, so the checks are the properties the
 * construction has to have: the password element is a point on the curve, is
 * deterministic, does not depend on which peer's identity comes first, and
 * differs when the password differs; two peers running the commit and confirm
 * exchanges reach the same kck, mk and confirmation; a wrong password, an
 * altered or reflected element, a zero peer scalar and a zero private scalar
 * are all refused. The hunt's arithmetic is exercised for real: a point is only
 * found after the loop, so a broken "temp mod (p-1) + 1" fails to produce one.
 */

#include <stdio.h>
#include <string.h>

#include <corecrypto/ccsae.h>

#define EXPECTED_CHECKS 37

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

static const unsigned char id_a[] = "alice";
static const unsigned char id_b[] = "bob";
static const unsigned char password[] = "password";

static const unsigned char scalar_a[32] = {
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x00,
    0x0f, 0x1e, 0x2d, 0x3c, 0x4b, 0x5a, 0x69, 0x78, 0x87, 0x96, 0xa5, 0xb4, 0xc3, 0xd2, 0xe1, 0xf0,
};

static const unsigned char mask_a[32] = {
    0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf,
    0xb0, 0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf,
};

static const unsigned char scalar_b[32] = {
    0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11, 0x00, 0xfe, 0xed, 0xdc, 0xcb, 0xba, 0xa9, 0x98, 0x87,
    0x76, 0x65, 0x54, 0x43, 0x32, 0x21, 0x10, 0x0f, 0x0e, 0x0d, 0x0c, 0x0b, 0x0a, 0x09, 0x08, 0x07,
};

static const unsigned char mask_b[32] = {
    0x3c, 0x3d, 0x3e, 0x3f, 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b,
    0x4c, 0x4d, 0x4e, 0x4f, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x5b,
};

int main(void)
{
    unsigned char pwe[65], pwe2[65], pwe_swapped[65], pwe_wrong[65];
    unsigned char commit_a[32], elem_a[65], commit_b[32], elem_b[65];
    unsigned char kck_a[40], mk_a[40], kck_b[40], mk_b[40];
    unsigned char kck_wrong[40], mk_wrong[40];
    unsigned char confirm_b[32], confirm_a[32];
    ccsae_p256_state a, b, wrong;

    expect(ccsae_p256_pwe(pwe, sizeof(password) - 1, password, sizeof(id_a) - 1, id_a,
                          sizeof(id_b) - 1, id_b) == 0,
           "the password element is found");
    expect(ccp256_point_valid(pwe) == 0, "the password element is a point on the curve");
    expect(ccsae_p256_pwe(pwe2, sizeof(password) - 1, password, sizeof(id_a) - 1, id_a,
                          sizeof(id_b) - 1, id_b) == 0 &&
               memcmp(pwe, pwe2, 65) == 0,
           "the password element is deterministic");
    expect(ccsae_p256_pwe(pwe_swapped, sizeof(password) - 1, password, sizeof(id_b) - 1, id_b,
                          sizeof(id_a) - 1, id_a) == 0 &&
               memcmp(pwe, pwe_swapped, 65) == 0,
           "the password element does not depend on the order of the identities");
    expect(ccsae_p256_pwe(pwe_wrong, sizeof("password2") - 1, "password2", sizeof(id_a) - 1, id_a,
                          sizeof(id_b) - 1, id_b) == 0 &&
               memcmp(pwe, pwe_wrong, 65) != 0,
           "a different password gives a different element");

    expect(ccsae_p256_commit(&a, CCSAE_ROLE_A, pwe, scalar_a, mask_a, commit_a, elem_a) == 0,
           "peer A commits");
    expect(ccsae_p256_commit(&b, CCSAE_ROLE_B, pwe, scalar_b, mask_b, commit_b, elem_b) == 0,
           "peer B commits");
    expect(ccp256_point_valid(elem_a) == 0 && ccp256_point_valid(elem_b) == 0,
           "both commit elements are points on the curve");
    expect(memcmp(elem_a, elem_b, 65) != 0, "the two commit elements differ");
    {
        unsigned char sum[32];

        expect(ccp256_scalar_add(sum, scalar_a, mask_a) == 0 && memcmp(sum, commit_a, 32) == 0,
               "the commit scalar is private + mask modulo n");
    }

    expect(ccsae_p256_finish(&a, commit_b, elem_b, kck_a, mk_a) == 0, "peer A finishes");
    expect(ccsae_p256_finish(&b, commit_a, elem_a, kck_b, mk_b) == 0, "peer B finishes");
    expect(memcmp(kck_a, kck_b, 40) == 0, "both peers derive the same kck");
    expect(memcmp(mk_a, mk_b, 40) == 0, "both peers derive the same mk");
    expect(memcmp(kck_a, mk_a, 40) != 0, "kck and mk are different keys");

    expect(ccsae_p256_confirm(&b, commit_a, elem_a, sizeof(id_b) - 1, id_b, kck_b, confirm_b) == 0,
           "peer B builds its confirmation");
    expect(ccsae_p256_verify_confirm(&a, commit_b, elem_b, sizeof(id_b) - 1, id_b, kck_a,
                                     confirm_b) == 0,
           "peer A verifies B's confirmation");
    expect(ccsae_p256_confirm(&a, commit_b, elem_b, sizeof(id_a) - 1, id_a, kck_a, confirm_a) ==
                   0 &&
               ccsae_p256_verify_confirm(&b, commit_a, elem_a, sizeof(id_a) - 1, id_a, kck_b,
                                         confirm_a) == 0,
           "peer B verifies A's confirmation");
    confirm_b[0] ^= 1;
    expect(ccsae_p256_verify_confirm(&a, commit_b, elem_b, sizeof(id_b) - 1, id_b, kck_a,
                                     confirm_b) != 0,
           "a confirmation altered in one bit is refused");

    /* The wrong password reaches a different key, so the confirmation fails. */
    expect(ccsae_p256_commit(&wrong, CCSAE_ROLE_A, pwe_wrong, scalar_a, mask_a, commit_a, elem_a) ==
                   0 &&
               ccsae_p256_finish(&wrong, commit_b, elem_b, kck_wrong, mk_wrong) == 0,
           "a peer with the wrong password completes the exchange");
    expect(memcmp(kck_wrong, kck_b, 40) != 0, "the wrong password derives a different kck");

    /* That commit rewrote commit_a and elem_a; put peer A's own commit back. */
    expect(ccsae_p256_commit(&a, CCSAE_ROLE_A, pwe, scalar_a, mask_a, commit_a, elem_a) == 0,
           "peer A re-commits with the right password");

    /* Refusals. */
    {
        unsigned char zero[32] = {0};
        unsigned char out_scalar[32], out_elem[65];
        unsigned char bad[65];

        expect(ccsae_p256_commit(&a, CCSAE_ROLE_A, pwe, zero, mask_a, out_scalar, out_elem) != 0,
               "a zero private scalar is refused");
        memcpy(bad, elem_b, 65);
        bad[64] ^= 1;
        expect(ccsae_p256_finish(&a, commit_b, bad, kck_a, mk_a) != 0,
               "a peer element off the curve is refused");
        expect(ccsae_p256_finish(&a, commit_b, elem_a, kck_a, mk_a) != 0,
               "a reflected element is refused");
        expect(ccsae_p256_finish(&a, zero, elem_b, kck_a, mk_a) != 0,
               "a zero peer scalar is refused");
    }

    /* The remaining refusals: a bad argument, and the paths n exercises. */
    {
        static const unsigned char n_bytes[32] = {
            0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff,
            0xff, 0xff, 0xff, 0xff, 0xff, 0xbc, 0xe6, 0xfa, 0xad, 0xa7, 0x17,
            0x9e, 0x84, 0xf3, 0xb9, 0xca, 0xc2, 0xfc, 0x63, 0x25, 0x51,
        };
        unsigned char out_scalar[32], out_elem[65], garbage_pwe[65];

        expect(ccsae_p256_pwe(pwe2, sizeof(password) - 1, NULL, 0, NULL, 0, NULL) != 0,
               "a NULL password is refused");
        /* Equal-length identities, given in the order the RFC calls min||max. */
        expect(ccsae_p256_pwe(pwe2, sizeof(password) - 1, password, 5, "alice", 5, "bobby") == 0 &&
                   ccsae_p256_pwe(pwe_swapped, sizeof(password) - 1, password, 5, "bobby", 5,
                                  "alice") == 0 &&
                   memcmp(pwe2, pwe_swapped, 65) == 0,
               "equal-length identities hash the same in either order");

        memset(garbage_pwe, 0, sizeof(garbage_pwe));
        expect(ccsae_p256_commit(&a, CCSAE_ROLE_A, garbage_pwe, scalar_a, mask_a, out_scalar,
                                 out_elem) != 0,
               "a password element off the curve is refused at commit");
        expect(ccsae_p256_commit(&a, CCSAE_ROLE_A, pwe, n_bytes, mask_a, out_scalar, out_elem) != 0,
               "a private scalar that reduces to zero is refused");
        expect(ccsae_p256_commit(&a, CCSAE_ROLE_A, pwe, scalar_a, n_bytes, out_scalar, out_elem) !=
                   0,
               "a mask that reduces to zero is refused");

        expect(ccsae_p256_commit(&a, CCSAE_ROLE_A, pwe, scalar_a, mask_a, commit_a, elem_a) == 0,
               "peer A commits again");
        expect(ccsae_p256_finish(&a, n_bytes, elem_b, kck_a, mk_a) != 0,
               "a peer scalar that reduces to zero is refused at finish");
        expect(ccsae_p256_confirm(&a, commit_b, elem_b, 0, NULL, kck_a, confirm_a) == 0,
               "an empty sender identity is allowed");
        expect(ccsae_p256_confirm(&a, commit_b, elem_b, 1, NULL, kck_a, confirm_a) != 0,
               "a NULL sender identity with a length is refused");
        expect(ccsae_p256_verify_confirm(&a, commit_b, elem_b, 1, NULL, kck_a, confirm_a) != 0,
               "a NULL peer identity with a length is refused");
        ccsae_p256_clear(&a);
        expect(a.element[0] == 0, "clearing the state wipes it");
    }

    printf("libcc_kext_sae: %d passed, %d failed\n", passed, failed);
    return failed != 0 || passed + failed != EXPECTED_CHECKS;
}
