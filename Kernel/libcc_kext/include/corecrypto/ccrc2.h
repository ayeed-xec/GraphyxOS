/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * RC2 (RFC 2268). Sixty-four 16-bit subkeys, a 16-round mix over four
 * 16-bit words with a rotation schedule, and the RFC's effective-key-length
 * mask applied to the tail of the expanded key.
 */

#ifndef _CORECRYPTO_CCRC2_H_
#define _CORECRYPTO_CCRC2_H_

#include <corecrypto/ccmode_impl.h>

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

/* SP 800-38A modes; see <corecrypto/ccmode_impl.h> for how they are called. */
/* The effective key length is the whole key, key_len * 8 bits. */
const struct ccmode_ecb *ccrc2_ecb_encrypt_mode(void);
const struct ccmode_ecb *ccrc2_ecb_decrypt_mode(void);
const struct ccmode_cbc *ccrc2_cbc_encrypt_mode(void);
const struct ccmode_cbc *ccrc2_cbc_decrypt_mode(void);
const struct ccmode_cfb *ccrc2_cfb_encrypt_mode(void);
const struct ccmode_cfb *ccrc2_cfb_decrypt_mode(void);
const struct ccmode_cfb8 *ccrc2_cfb8_encrypt_mode(void);
const struct ccmode_cfb8 *ccrc2_cfb8_decrypt_mode(void);
const struct ccmode_ctr *ccrc2_ctr_crypt_mode(void);
const struct ccmode_ofb *ccrc2_ofb_crypt_mode(void);

#endif /* _CORECRYPTO_CCRC2_H_ */
