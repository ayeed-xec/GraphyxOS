/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * FIPS 140-3 style power-on self-tests.
 *
 * `ccfips_post()` runs one known-answer test per algorithm this library
 * provides, each pinned to a published vector (FIPS 197, FIPS 180-4, FIPS 203,
 * FIPS 204, NIST SP 800-38A/C/D, SP 800-90A, RFC 4231, RFC 6979, RFC 8032,
 * RFC 8439, draft-connolly-cfrg-xwing-kem and the NIST ACVP sets). The
 * expected bytes live in `fips/cc_fips.c`; none of them is produced by this
 * library.
 *
 * Every entry point returns 0 when all its known-answer tests pass and -1 on
 * the first failure. `ccfips_last_failure()` then names the failing test until
 * the next entry point runs.
 */

#ifndef _CORECRYPTO_CC_FIPS_H_
#define _CORECRYPTO_CC_FIPS_H_

#include <stddef.h>

/* Runs every known-answer test, stopping at the first failure. */
int ccfips_post(void);

/*
 * The test that failed in the last `ccfips_post()` or per-algorithm call, or
 * NULL when it passed. The returned string is static and never freed.
 */
const char *ccfips_last_failure(void);

/* One entry point per algorithm, each with the same 0 / -1 contract. */
int ccfips_post_aes128_ecb(void);
int ccfips_post_aes128_cbc(void);
int ccfips_post_aes256_ecb(void);
int ccfips_post_aes256_cbc(void);
int ccfips_post_sha1(void);
int ccfips_post_sha256(void);
int ccfips_post_sha512(void);
int ccfips_post_hmac_sha256(void);
int ccfips_post_drbg_hmac(void);
int ccfips_post_gcm(void);
int ccfips_post_ccm(void);
int ccfips_post_chacha20poly1305(void);
int ccfips_post_mlkem768(void);
int ccfips_post_mldsa65(void);
int ccfips_post_xwing(void);
int ccfips_post_p256_ecdsa(void);
int ccfips_post_ed25519(void);
int ccfips_post_rsa_verify(void);

/*
 * Pairwise consistency tests (SP 800-140B 4.3): generate a key pair, sign or
 * encapsulate with it, and require the private half to reproduce what the
 * public half produced -- and to fail when the input is changed. Each returns
 * 0 or -1 like the known-answer tests, and sets `ccfips_last_failure()`.
 */
int ccfips_pct_p256_ecdsa(void);
int ccfips_pct_ed25519(void);
int ccfips_pct_mlkem768(void);
int ccfips_pct_mldsa65(void);

/*
 * Continuous random number generator test (SP 800-90A 11.3.2). Compare two
 * consecutive outputs of one generator: 0 when they differ, -1 when they are
 * equal, which is the alarm condition. `ccfips_crngt_drbg()` runs the test on
 * the CTR-DRBG itself, drawing three consecutive blocks.
 */
int ccfips_crngt_compare(const void *previous, const void *current, size_t n);
int ccfips_crngt_drbg(void);

#endif /* _CORECRYPTO_CC_FIPS_H_ */
