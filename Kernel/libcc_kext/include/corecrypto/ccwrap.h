/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES Key Wrap (RFC 3394) and Key Wrap with Padding (RFC 5649).
 *
 * `cckw_*` take key data whose length is a multiple of 8 and at least 16
 * bytes, and write 8 bytes more than they read. `cckwp_*` take any non-empty
 * length and write `((nbytes + 7) / 8 + 1) * 8` bytes.
 *
 * Every function returns 0 on success and -1 on a rejected length, a null
 * argument or a bad integrity check. An unwrap that fails leaves `out`
 * zeroed rather than holding a partially unwrapped plaintext.
 */

#ifndef _CORECRYPTO_CCWRAP_H_
#define _CORECRYPTO_CCWRAP_H_

#include <stddef.h>

/* 16, 24 or 32-byte KEK; `nbytes` a multiple of 8, at least 16. */
int cckw_wrap(size_t key_len, const void *key, size_t nbytes, const void *in, void *out);
/* Checks the 8-byte integrity value; `out` zeroed when it does not match. */
int cckw_unwrap(size_t key_len, const void *key, size_t nbytes, const void *in, void *out);

/* The padded form: any non-empty `nbytes`. */
int cckwp_wrap(size_t key_len, const void *key, size_t nbytes, const void *in, void *out);
/* Checks the 4-byte AIV; returns -1 and zeroes `out` when it does not match. */
int cckwp_unwrap(size_t key_len, const void *key, size_t nbytes, const void *in, void *out);

/* Output length in bytes for the padded form, or 0 when `nbytes` is 0. */
static inline size_t cckwp_wrapped_size(size_t nbytes)
{
    return nbytes == 0 ? 0 : ((nbytes + 7) / 8 + 1) * 8;
}

#endif /* _CORECRYPTO_CCWRAP_H_ */
