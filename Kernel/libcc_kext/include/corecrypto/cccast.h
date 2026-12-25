/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CAST-128 / CAST5 (RFC 2144). A 64-bit Feistel block cipher with 16 pairs
 * of round subkeys (a 32-bit mask and 5-bit rotation per round). Keys up to
 * 80 bits use 12 rounds; longer keys use all 16, per section 2.5.
 */

#ifndef _CORECRYPTO_CCCAST_H_
#define _CORECRYPTO_CCCAST_H_

#include <corecrypto/cc.h>

#define CCCA_BLOCK_SIZE 8
#define CCCA_KEY_SIZE 16

struct cccast_key {
    uint32_t km[16];
    uint32_t kr[16];
    unsigned int rounds;
};

/*
 * key_len is 5..16 bytes (40..128 bits); shorter keys are zero-padded on the
 * right to 128 bits and select 12 rounds, longer ones 16.
 */
void cccast_init(struct cccast_key *key, size_t key_len, const void *key_bytes);
void cccast_encrypt_block(const struct cccast_key *key, const void *in, void *out);
void cccast_decrypt_block(const struct cccast_key *key, const void *in, void *out);

#endif /* _CORECRYPTO_CCCAST_H_ */
