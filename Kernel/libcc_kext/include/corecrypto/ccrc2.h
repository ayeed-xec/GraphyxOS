/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RC2 (RFC 2268). Sixty-four 16-bit subkeys, a 16-round mix over four
 * 16-bit words with a rotation schedule, and the RFC's effective-key-length
 * mask applied to the tail of the expanded key.
 */

#ifndef _CORECRYPTO_CCRC2_H_
#define _CORECRYPTO_CCRC2_H_

#include <stddef.h>
#include <stdint.h>

#define CCR2_BLOCK_SIZE 8

struct ccrc2_key {
    uint16_t k[64];
};

/*
 * key_len is 1..128 bytes. effective_bits is the RFC 2268 T1 parameter;
 * pass key_len * 8 for a full-strength key.
 */
void ccrc2_init(struct ccrc2_key *key, size_t key_len, const void *key_bytes,
                size_t effective_bits);
void ccrc2_encrypt_block(const struct ccrc2_key *key, const void *in, void *out);
void ccrc2_decrypt_block(const struct ccrc2_key *key, const void *in, void *out);

#endif /* _CORECRYPTO_CCRC2_H_ */
