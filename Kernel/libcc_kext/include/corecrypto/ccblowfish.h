/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Blowfish (Schneier, 1993): a 64-bit block cipher with a 4..56-byte key,
 * sixteen Feistel rounds and four key-dependent S-boxes.
 */

#ifndef _CORECRYPTO_CCBLOWFISH_H_
#define _CORECRYPTO_CCBLOWFISH_H_

#include <stddef.h>
#include <stdint.h>

#define CCR_BLOWFISH_BLOCK_SIZE 8
#define CCR_BLOWFISH_MIN_KEY 4
#define CCR_BLOWFISH_MAX_KEY 56

struct ccblowfish_key {
    uint32_t p[18];
    uint32_t s[4][256];
};

void ccblowfish_init(struct ccblowfish_key *key, size_t key_len, const void *key_bytes);
void ccblowfish_encrypt_block(const struct ccblowfish_key *key, void *left, void *right);
void ccblowfish_decrypt_block(const struct ccblowfish_key *key, void *left, void *right);
void ccblowfish_encrypt_cbc(const struct ccblowfish_key *key, void *iv, size_t len, const void *in,
                            void *out);
void ccblowfish_decrypt_cbc(const struct ccblowfish_key *key, void *iv, size_t len, const void *in,
                            void *out);

#endif /* _CORECRYPTO_CCBLOWFISH_H_ */
