/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * PBKDF2 (RFC 8018 §5.2, PKCS #5 v2.1) over a `struct ccdigest_info` and the
 * HMAC of `cchmac.h`: the password is the PRF key and the salt is the first
 * part of its message.
 *
 * The iteration count and the derived-key length alone decide how much work
 * and how many bytes are touched; neither the password nor the salt is
 * compared, branched on or indexed by. The password is a PRF input, so there
 * is no "password comparison" here to make constant-time — the timing of a
 * call leaks only `iterations`, `dk_len` and the digest's block size.
 *
 * Returns 0 on success and nonzero on an invalid request: `iterations == 0`,
 * `dk_len == 0`, or a derived-key length whose block count (dk_len divided by
 * the digest size, rounded up) does not fit the 32-bit block index INT(i) of
 * RFC 8018 §5.2 step 3. Nothing is written to `dk` on failure.
 */

#ifndef _CORECRYPTO_CCPBKDF2_H_
#define _CORECRYPTO_CCPBKDF2_H_

#include <corecrypto/ccdigest.h>

int ccpbkdf2(const struct ccdigest_info *di, size_t password_len, const void *password,
             size_t salt_len, const void *salt, unsigned iterations, size_t dk_len, void *dk);

/* The name CommonCrypto's CommonKeyDerivation.c calls (RFC 8018 section 5.2). */
int ccpbkdf2_hmac(const struct ccdigest_info *di, size_t password_len, const void *password,
                  size_t salt_len, const void *salt, unsigned rounds, size_t dk_len, void *dk);

#endif /* _CORECRYPTO_CCPBKDF2_H_ */
