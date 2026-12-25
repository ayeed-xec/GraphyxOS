/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * `ccdh` over Curve25519 against RFC 7748 section 6.1's key exchange, plus the
 * rejections the header promises: a short key, a low-order public point (whose
 * secret is all zero), and a NULL output.
 */

#include <stdio.h>
#include <string.h>

#include <corecrypto/cc.h>
#include <corecrypto/ccdh.h>

#define EXPECTED_CHECKS 8

static int failed;
static int passed;

static const uint8_t alice_priv[32] = {
    0x77, 0x07, 0x6d, 0x0a, 0x73, 0x18, 0xa5, 0x7d, 0x3c, 0x16, 0xc1, 0x72, 0x51, 0xb2, 0x66, 0x45,
    0xdf, 0x4c, 0x2f, 0x87, 0xeb, 0xc0, 0x99, 0x2a, 0xb1, 0x77, 0xfb, 0xa5, 0x1d, 0xb9, 0x2c, 0x2a,
};
static const uint8_t alice_pub[32] = {
    0x85, 0x20, 0xf0, 0x09, 0x89, 0x30, 0xa7, 0x54, 0x74, 0x8b, 0x7d, 0xdc, 0xb4, 0x3e, 0xf7, 0x5a,
    0x0d, 0xbf, 0x3a, 0x0d, 0x26, 0x38, 0x1a, 0xf4, 0xeb, 0xa4, 0xa9, 0x8e, 0xaa, 0x9b, 0x4e, 0x6a,
};
static const uint8_t bob_priv[32] = {
    0x5d, 0xab, 0x08, 0x7e, 0x62, 0x4a, 0x8a, 0x4b, 0x79, 0xe1, 0x7f, 0x8b, 0x83, 0x80, 0x0e, 0xe6,
    0x6f, 0x3b, 0xb1, 0x29, 0x26, 0x18, 0xb6, 0xfd, 0x1c, 0x2f, 0x8b, 0x27, 0xff, 0x88, 0xe0, 0xeb,
};
static const uint8_t bob_pub[32] = {
    0xde, 0x9e, 0xdb, 0x7d, 0x7b, 0x7d, 0xc1, 0xb4, 0xd3, 0x5b, 0x61, 0xc2, 0xec, 0xe4, 0x35, 0x37,
    0x3f, 0x83, 0x43, 0xc8, 0x5b, 0x78, 0x67, 0x4d, 0xad, 0xfc, 0x7e, 0x14, 0x6f, 0x88, 0x2b, 0x4f,
};
static const uint8_t shared[32] = {
    0x4a, 0x5d, 0x9d, 0x5b, 0xa4, 0xce, 0x2d, 0xe1, 0x72, 0x8e, 0x3b, 0xf4, 0x80, 0x35, 0x0f, 0x25,
    0xe0, 0x7e, 0x21, 0xc9, 0x47, 0xd1, 0x9e, 0x33, 0x76, 0xf0, 0x9b, 0x3c, 0x1e, 0x16, 0x17, 0x42,
};

static void check(int condition, const char *what)
{
    if (condition) {
        passed++;
    }
    else {
        fprintf(stderr, "  %s: failed\n", what);
        failed++;
    }
}

int main(void)
{
    const struct ccdh_gp *gp = ccdh_gp_curve25519();
    uint8_t secret[32];
    size_t n;

    check(gp != NULL, "group exists");
    check(ccdh_gp_public_key_nbytes(gp) == 32 && ccdh_gp_shared_secret_nbytes(gp) == 32,
          "group is 32 bytes");

    n = sizeof(secret);
    check(ccdh_compute_shared_secret(gp, 32, alice_priv, 32, bob_pub, &n, secret) == 0 && n == 32 &&
              memcmp(secret, shared, 32) == 0,
          "alice+bob");
    n = sizeof(secret);
    check(ccdh_compute_shared_secret(gp, 32, bob_priv, 32, alice_pub, &n, secret) == 0 && n == 32 &&
              memcmp(secret, shared, 32) == 0,
          "bob+alice");

    /* A wrong key length is refused before any arithmetic. */
    n = sizeof(secret);
    check(ccdh_compute_shared_secret(gp, 31, alice_priv, 32, bob_pub, &n, secret) == -1,
          "short private key");
    n = sizeof(secret);
    check(ccdh_compute_shared_secret(gp, 32, alice_priv, 16, bob_pub, &n, secret) == -1,
          "short public key");

    /* u = 0 is a low-order point: the secret would be all zero. */
    {
        uint8_t zero_point[32];
        int rc;

        cc_clear(sizeof(zero_point), zero_point);
        n = sizeof(secret);
        rc = ccdh_compute_shared_secret(gp, 32, alice_priv, 32, zero_point, &n, secret);
        check(rc == -1, "low-order point refused");
    }

    check(ccdh_compute_shared_secret(gp, 32, alice_priv, 32, bob_pub, NULL, secret) == -1,
          "NULL length refused");

    if (passed + failed != EXPECTED_CHECKS) {
        fprintf(stderr, "  expected %d checks, ran %d\n", EXPECTED_CHECKS, passed + failed);
        failed++;
    }
    printf("libcc_kext_dh: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
