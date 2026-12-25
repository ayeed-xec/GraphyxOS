/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-CCM (NIST SP 800-38C), one-shot.
 *
 * `ccm_encrypt` writes CCM's ciphertext followed by the tag, in one buffer of
 * `nbytes + tag_len` bytes; `ccm_decrypt` takes that same layout, decrypts
 * into `out`, recomputes the tag over the recovered plaintext (CCM's CBC-MAC
 * covers the plaintext, not the ciphertext), compares it in constant time and
 * zeroes `out` when it does not match.
 *
 * Nonce length L is 15 - nonce_len, so a nonce may be 7 to 13 bytes. Tag
 * length must be 4, 6, 8, 10, 12, 14 or 16. In-place operation is allowed
 * (`in == out`).
 */

#ifndef _CORECRYPTO_CCCCM_H_
#define _CORECRYPTO_CCCCM_H_

#include <stddef.h>

/* 0 on success, -1 on a rejected length or argument. */
int ccm_encrypt(size_t key_len, const void *key, const void *nonce, size_t nonce_len,
                const void *aad, size_t aad_len, const void *in, size_t nbytes, void *out,
                size_t tag_len);
int ccm_decrypt(size_t key_len, const void *key, const void *nonce, size_t nonce_len,
                const void *aad, size_t aad_len, const void *in, size_t nbytes, void *out,
                size_t tag_len);

#endif /* _CORECRYPTO_CCCCM_H_ */
