/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * KMAC128/KMAC256 (NIST SP 800-185 section 4): a MAC over cSHAKE, built as
 *
 *   KMAC128(K, X, L, S) = cSHAKE128(bytepad(encode_string(K), 168) || X ||
 *                                   right_encode(L), L, "KMAC", S)
 *
 * so the key is length-prefixed and padded to the sponge's rate rather than
 * being a raw sponge input.
 */

#ifndef _CORECRYPTO_CCKMAC_H_
#define _CORECRYPTO_CCKMAC_H_

#include <corecrypto/cc.h>

void cckmac128(size_t key_nbytes, const void *key, size_t in_nbytes, const void *in,
               size_t tag_nbytes, void *tag, size_t custom_nbytes, const void *custom);
void cckmac256(size_t key_nbytes, const void *key, size_t in_nbytes, const void *in,
               size_t tag_nbytes, void *tag, size_t custom_nbytes, const void *custom);

#endif /* _CORECRYPTO_CCKMAC_H_ */
