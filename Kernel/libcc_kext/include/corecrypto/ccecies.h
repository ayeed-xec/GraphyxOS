/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * <ccecies.h>, ECIES over the P-256 flat API: the encryptor draws an
 * ephemeral pair, derives Z = X(ephemeral, recipient), expands
 * (kE, kM) = HKDF-SHA256(Z || ephemeral_public, salt, 64) and seals the
 * plaintext with AES-128-GCM keyed kE under nonce 0^96 with kM as the tag
 * key — Apple's encrypt_gcm/decrypt_gcm shape, with the composite form
 * (ciphertext || tag || ephemeral_public) packed by the size helpers.
 */

#ifndef _CORECRYPTO_CCECIES_H_
#define _CORECRYPTO_CCECIES_H_

#include <corecrypto/ccp256.h>
#include <corecrypto/ccrng.h>
#include <stddef.h>
#include <stdint.h>

/* Composite layout: ciphertext bytes, then the 16-byte tag, then the
 * 65-byte ephemeral public key. */
#define CCECIES_TAG_NBYTES 16
#define CCECIES_EPHEM_NBYTES 64 /* the P-256 public key, x || y */
#define CCECIES_COMPOSITE_NBYTES(plain_nbytes)                                                     \
    ((plain_nbytes) + CCECIES_TAG_NBYTES + CCECIES_EPHEM_NBYTES)

size_t ccecies_ciphertext_size(size_t plaintext_nbytes);
size_t ccecies_plaintext_size(size_t ciphertext_nbytes);

/*
 * Seals `plaintext_nbytes` bytes. `salt` may be NULL (hashes as empty).
 * `ephemeral32` may be NULL (the rng draws it); when given it makes the
 * encryption deterministic for the same key pair. `ciphertext_nbytes` must
 * be ccecies_ciphertext_size(plaintext_nbytes).
 */
int ccecies_encrypt_gcm(const unsigned char pub[CCEC_P256_PUBKEY_NBYTES], struct ccrng_state *rng,
                        const unsigned char *salt, size_t salt_nbytes, size_t plaintext_nbytes,
                        const void *plaintext, size_t ciphertext_nbytes, void *ciphertext,
                        unsigned char *ephemeral32);

/* Opens the composite form; returns 0 only on an authenticated tag. */
int ccecies_decrypt_gcm(const unsigned char priv[CCEC_P256_PRIVKEY_NBYTES],
                        const unsigned char *salt, size_t salt_nbytes, size_t ciphertext_nbytes,
                        const void *ciphertext, size_t plaintext_nbytes, void *plaintext);

#endif /* _CORECRYPTO_CCECIES_H_ */
