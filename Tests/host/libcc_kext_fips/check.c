/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The FIPS 140-3 style power-on self-tests in Kernel/libcc_kext.
 *
 * The expected bytes live in the library's fips/cc_fips.c, so this suite
 * checks the contract the API makes: ccfips_post() runs every known-answer
 * test and returns 0, each per-algorithm entry point returns 0 on its own,
 * and ccfips_last_failure() stays NULL whenever a test passes. Running the
 * whole battery twice also checks that the POST leaves no state behind.
 */

#include <stdint.h>
#include <stdio.h>

#include <corecrypto/cc_fips.h>

static int passed;
static int failed;

static void ok(const char *what, int condition)
{
    if (condition) {
        passed++;
    }
    else {
        failed++;
        fprintf(stderr, "  %s: did not hold\n", what);
    }
}

struct entry {
    const char *name;
    int (*fn)(void);
};

static const struct entry entries[] = {
    {"aes128_ecb", ccfips_post_aes128_ecb},
    {"aes128_cbc", ccfips_post_aes128_cbc},
    {"aes256_ecb", ccfips_post_aes256_ecb},
    {"aes256_cbc", ccfips_post_aes256_cbc},
    {"sha1", ccfips_post_sha1},
    {"sha256", ccfips_post_sha256},
    {"sha512", ccfips_post_sha512},
    {"hmac_sha256", ccfips_post_hmac_sha256},
    {"drbg_hmac", ccfips_post_drbg_hmac},
    {"gcm", ccfips_post_gcm},
    {"ccm", ccfips_post_ccm},
    {"chacha20poly1305", ccfips_post_chacha20poly1305},
    {"mlkem768", ccfips_post_mlkem768},
    {"mldsa65", ccfips_post_mldsa65},
    {"xwing", ccfips_post_xwing},
    {"p256_ecdsa", ccfips_post_p256_ecdsa},
    {"ed25519", ccfips_post_ed25519},
    {"rsa_verify", ccfips_post_rsa_verify},
    {"pct_p256_ecdsa", ccfips_pct_p256_ecdsa},
    {"pct_ed25519", ccfips_pct_ed25519},
    {"pct_mlkem768", ccfips_pct_mlkem768},
    {"pct_mldsa65", ccfips_pct_mldsa65},
    {"crngt_drbg", ccfips_crngt_drbg},
};

int main(void)
{
    size_t i;

    ok("no failure is recorded before the first test", ccfips_last_failure() == NULL);
    ok("ccfips_post passes", ccfips_post() == 0);
    ok("a passing post leaves no failure", ccfips_last_failure() == NULL);
    ok("ccfips_post is repeatable", ccfips_post() == 0);

    for (i = 0; i < sizeof(entries) / sizeof(entries[0]); i++) {
        int rc = entries[i].fn();

        ok(entries[i].name, rc == 0 && ccfips_last_failure() == NULL);
    }

    printf("libcc_kext_fips: %d passed, %d failed\n", passed, failed);
    return failed != 0;
}
