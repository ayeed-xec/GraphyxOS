/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SHA-1 (FIPS 180-4). The kernel's NFS/GSS code includes this header for the
 * descriptor and the sizes a context is declared with. There is one descriptor
 * object, `ccsha1_ltc_di`; `ccsha1_di()` is the call the contract exposes and
 * returns its address.
 */

#ifndef _CORECRYPTO_CCSHA1_H_
#define _CORECRYPTO_CCSHA1_H_

#include <corecrypto/ccsha.h>

/* FIPS 180-4 §1: a 512-bit block, a 160-bit chaining value and digest. */
#define CCSHA1_BLOCK_SIZE 64
#define CCSHA1_STATE_SIZE 20
#define CCSHA1_OUTPUT_SIZE 20

extern const struct ccdigest_info ccsha1_ltc_di;

#endif /* _CORECRYPTO_CCSHA1_H_ */
