/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * cSHAKE128/256 (NIST SP 800-185 section 3): SHAKE with a function name N and
 * a customization string S mixed in ahead of the message. The encoding is the
 * standard's — `bytepad(encode_string(N) || encode_string(S), rate) || X ||
 * right_encode(L)` — and an all-empty N and S is plain SHAKE, as section 3.3
 * requires.
 *
 * The domain byte is 0x04 where SHAKE's is 0x1f; that is the whole difference
 * at the sponge level, which is why this lives next to `ccshake*` and not in a
 * second Keccak.
 */

#ifndef _CORECRYPTO_CCCSHAKE_H_
#define _CORECRYPTO_CCCSHAKE_H_

#include <corecrypto/cc.h>

/* 168-byte and 136-byte rates respectively. */
void cccshake128(size_t out_nbytes, void *out, size_t in_nbytes, const void *in, size_t name_nbytes,
                 const void *name, size_t custom_nbytes, const void *custom);
void cccshake256(size_t out_nbytes, void *out, size_t in_nbytes, const void *in, size_t name_nbytes,
                 const void *name, size_t custom_nbytes, const void *custom);

#endif /* _CORECRYPTO_CCCSHAKE_H_ */
