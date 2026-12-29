/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES Key Wrap (RFC 3394 section 2.2) as CommonCrypto's
 * CommonSymmetricKeywrap.c calls it: a caller-supplied initial value and an
 * already-expanded AES-ECB context. The one-shot `cckw_*` entry points in
 * ccwrap.h expand the key themselves; these do not.
 */
#ifndef _CORECRYPTO_CCWRAP_PRIV_H_
#define _CORECRYPTO_CCWRAP_PRIV_H_

#include <corecrypto/ccaes.h>
#include <stddef.h>
#include <stdint.h>

#define CCWRAP_SEMIBLOCK 8

static inline size_t ccwrap_wrapped_size(size_t nbytes)
{
    return nbytes == 0 ? 0 : ((nbytes + 7) / 8 + 1) * 8;
}

static inline size_t ccwrap_unwrapped_size(size_t nbytes)
{
    return nbytes > CCWRAP_SEMIBLOCK ? nbytes - CCWRAP_SEMIBLOCK : 0;
}

int ccwrap_auth_encrypt_withiv(const struct ccmode_ecb *mode, const void *ctx, size_t raw_key_len,
                               const void *raw_key, size_t *wrapped_key_len, void *wrapped_key,
                               const uint8_t *iv);
int ccwrap_auth_decrypt_withiv(const struct ccmode_ecb *mode, const void *ctx,
                               size_t wrapped_key_len, const void *wrapped_key, size_t *raw_key_len,
                               void *raw_key, const uint8_t *iv);

#endif /* _CORECRYPTO_CCWRAP_PRIV_H_ */
