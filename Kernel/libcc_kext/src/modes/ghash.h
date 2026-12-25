/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * GHASH as SP 800-38D defines it: multiplication in GF(2^128) with the
 * reduction polynomial x^128 + x^7 + x^2 + x + 1, operating on a 128-bit
 * block in the spec's MSB-first bit order. This internal header is not part of
 * the kernel's corecrypto headers.
 *
 * H and the accumulator are carried as two big-endian 64-bit words: word 0
 * holds bytes 0..7, word 1 holds bytes 8..15. Every byte in these functions
 * is a public length or a value already independent of the key, so the loops
 * may branch on lengths; the multiplication itself masks instead of branching.
 */

#ifndef _CCGHASH_H_
#define _CCGHASH_H_

#include <stddef.h>
#include <stdint.h>

#define CCGHASH_BLOCK_SIZE 16

/* Load H (16 big-endian bytes) and clear the accumulator. */
void ccghash_init(uint64_t h[2], uint64_t y[2], const unsigned char hbytes[CCGHASH_BLOCK_SIZE]);
void ccghash_reset(uint64_t y[2]);

/* Absorb one block: y = (y xor block) * h. */
void ccghash_block(const uint64_t h[2], uint64_t y[2],
                   const unsigned char block[CCGHASH_BLOCK_SIZE]);
/* The specification's fold, for the tests that hold the accelerator to it. */
void ccghash_blocks_spec(const uint64_t h[2], uint64_t y[2], size_t nblocks,
                         const unsigned char *data);

void ccghash_blocks(const uint64_t h[2], uint64_t y[2], size_t nblocks, const unsigned char *data);

/* Absorb len (< 16) bytes followed by zero padding to one block. */
void ccghash_pad_block(const uint64_t h[2], uint64_t y[2], size_t len, const unsigned char *data);

/* Write the accumulator as 16 big-endian bytes. */
void ccghash_output(const uint64_t y[2], unsigned char out[CCGHASH_BLOCK_SIZE]);

#endif /* _CCGHASH_H_ */
