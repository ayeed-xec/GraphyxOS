/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The private names CommonCryptorChaCha20Poly1305.c calls. RFC 8439 section
 * 2.8 defines the algorithm; these are thin one-shot wrappers over the
 * existing ccchacha20poly1305 one-shot path.
 */
#ifndef _CORECRYPTO_CCCHACHA20POLY1305_PRIV_H_
#define _CORECRYPTO_CCCHACHA20POLY1305_PRIV_H_

#include <stddef.h>
#include <corecrypto/ccchacha20poly1305.h>

#define CCCHACHA20_NONCE_NBYTES CCCHACHA20POLY1305_NONCE_SIZE
#define CCPOLY1305_TAG_NBYTES CCPOLY1305_TAG_SIZE

struct ccchacha20poly1305_info {
    const struct ccmode_chacha20poly1305 *encrypt;
    const struct ccmode_chacha20poly1305 *decrypt;
    size_t key_size;
    size_t nonce_size;
    size_t tag_size;
};

const struct ccchacha20poly1305_info *ccchacha20poly1305_info(void);

int ccchacha20poly1305_encrypt_oneshot(const struct ccchacha20poly1305_info *info, const void *key,
                                       const void *iv, size_t aad_len, const void *aad,
                                       size_t nbytes, const void *in, void *out, void *tag);
int ccchacha20poly1305_decrypt_oneshot(const struct ccchacha20poly1305_info *info, const void *key,
                                       const void *iv, size_t aad_len, const void *aad,
                                       size_t nbytes, const void *in, void *out,
                                       const void *tag);

#endif /* _CORECRYPTO_CCCHACHA20POLY1305_PRIV_H_ */
