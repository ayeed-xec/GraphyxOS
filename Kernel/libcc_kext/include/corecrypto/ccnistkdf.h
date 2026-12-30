/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SP 800-108 KDF in counter mode with HMAC as the PRF (the `r=32` form of
 * section 5.1): the output blocks are
 *
 *   K(i) = HMAC(key, [i]_4 || label || 0x00 || context || [L]_4)
 *
 * with i counting from 1 and L the output length in bits, both big-endian.
 * Apple's `ccnistkdf` is this function; the feedback and double-pipeline modes
 * of the same standard are not here.
 */

#ifndef _CORECRYPTO_CCNISTKDF_H_
#define _CORECRYPTO_CCNISTKDF_H_

#include <corecrypto/ccdigest.h>

/* Fills `key_nbytes` of `key`. Returns one past the last block a counter can
 * number (the standard caps L at 2^32-1 blocks), or 0 on success. */
int ccnistkdf_ctr_hmac(const struct ccdigest_info *hmac_di, size_t prf_key_nbytes,
                       const void *prf_key, size_t label_nbytes, const void *label,
                       size_t context_nbytes, const void *context, size_t key_nbytes, void *key);

/*
 * SP 800-108 section 5.1 fixed-input-data variant: the caller builds the
 * complete fixed input (`label || 0x00 || context` per CommonKeyDerivationSPI)
 * and this hashes `[i]_4 || fixed_input`, with no length trailer appended
 * (Apple's CommonNISTKDF.c answers only match without it).
 */
int ccnistkdf_ctr_hmac_fixed(const struct ccdigest_info *hmac_di, size_t prf_key_nbytes,
                             const void *prf_key, size_t fixed_nbytes, const void *fixed,
                             size_t key_nbytes, void *key);

#endif /* _CORECRYPTO_CCNISTKDF_H_ */
