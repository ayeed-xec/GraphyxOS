/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SHA-256, SHA-384 and SHA-512 (FIPS 180-4). The kernel includes this header
 * for the descriptor objects and for the sizes its HMAC and digest contexts
 * are declared with. Each descriptor exists once, as the `_ltc_di` object;
 * the `*_di()` call returns its address.
 *
 * The 224- and 512/256-bit truncations are not implemented by libcc_kext, so
 * they are not declared here either.
 */

#ifndef _CORECRYPTO_CCSHA2_H_
#define _CORECRYPTO_CCSHA2_H_

#include <corecrypto/ccsha.h>

/* FIPS 180-4 §1: SHA-256 works on 512-bit blocks; SHA-384 and SHA-512 on
 * 1024-bit blocks. */
#define CCSHA256_BLOCK_SIZE 64
#define CCSHA256_STATE_SIZE 32
#define CCSHA256_OUTPUT_SIZE 32
#define CCSHA384_BLOCK_SIZE 128
#define CCSHA384_STATE_SIZE 64
#define CCSHA384_OUTPUT_SIZE 48
#define CCSHA512_BLOCK_SIZE 128
#define CCSHA512_STATE_SIZE 64
#define CCSHA512_OUTPUT_SIZE 64
#define CCSHA224_BLOCK_SIZE 64
#define CCSHA224_STATE_SIZE 32
#define CCSHA224_OUTPUT_SIZE 28
#define CCSHA512_224_BLOCK_SIZE 128
#define CCSHA512_224_STATE_SIZE 64
#define CCSHA512_224_OUTPUT_SIZE 28
#define CCSHA512_256_BLOCK_SIZE 128
#define CCSHA512_256_STATE_SIZE 64
#define CCSHA512_256_OUTPUT_SIZE 32

extern const struct ccdigest_info ccsha256_ltc_di;
extern const struct ccdigest_info ccsha512_ltc_di;

#endif /* _CORECRYPTO_CCSHA2_H_ */
