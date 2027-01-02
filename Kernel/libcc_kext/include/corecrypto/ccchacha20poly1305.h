/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ChaCha20-Poly1305 AEAD (RFC 8439 section 2.8) in the shape ccgcm.h uses:
 * `ccchacha20poly1305_encrypt_mode()` and `..._decrypt_mode()` return a
 * `const struct ccmode_chacha20poly1305 *`, and the macros drive it.
 *
 * The one-time Poly1305 key is the first 32 bytes of the counter-0 ChaCha20
 * block; text is encrypted from counter 1. The MAC covers AAD || pad16 ||
 * ciphertext || pad16 || [len(AAD)]_64 || [len(ciphertext)]_64, each length
 * little-endian. The only nonce is the RFC's 96-bit one.
 *
 * `finalize` writes the computed tag in both directions; a decrypting caller
 * compares it with the received tag using `cc_cmp_safe`. As with GCM the
 * plaintext is written before the tag is checked, so a caller must discard it
 * when the comparison fails.
 */

#ifndef _CORECRYPTO_CCCHACHA20POLY1305_H_
#define _CORECRYPTO_CCCHACHA20POLY1305_H_

#include <corecrypto/cc.h>
#include <corecrypto/cchacha.h>
#include <corecrypto/ccpoly1305.h>

#define CCCHACHA20POLY1305_KEY_SIZE 32
#define CCCHACHA20POLY1305_NONCE_SIZE 12
#define CCCHACHA20POLY1305_TAG_SIZE 16

/* The two names the kernel holds its own ESP sizes against, in an `#if` that
 * reads an undefined name as 0 (`bsd/netinet6/esp_chachapoly.c:60-63`). */
#define CCCHACHA20_KEY_NBYTES CCCHACHA20_KEY_SIZE
#define CCCHACHA20POLY1305_NONCE_NBYTES CCCHACHA20POLY1305_NONCE_SIZE

/* Internal state flags; callers never name them. */
#define CCCHACHA20POLY1305_KEY_SET 0x1u
#define CCCHACHA20POLY1305_IV_SET 0x2u
#define CCCHACHA20POLY1305_AAD_DONE 0x4u

struct ccchacha20poly1305_ctx {
    struct ccchacha20_ctx chacha;
    struct ccpoly1305_ctx poly;
    unsigned char aad_buf[CCPOLY1305_BLOCK_SIZE];
    unsigned char text_buf[CCPOLY1305_BLOCK_SIZE];
    uint64_t aad_len;
    uint64_t text_len;
    size_t aad_used;
    size_t text_used;
    unsigned flags;
};

typedef struct ccchacha20poly1305_ctx ccchacha20poly1305_ctx;

struct ccmode_chacha20poly1305 {
    size_t size; /* sizeof this structure */
    size_t block_size;
    size_t key_size;
    size_t nonce_size;
    int (*setkey)(const struct ccmode_chacha20poly1305 *mode, void *ctx, size_t key_len,
                  const void *key);
    int (*set_iv)(const struct ccmode_chacha20poly1305 *mode, void *ctx, const void *nonce);
    int (*aad)(const struct ccmode_chacha20poly1305 *mode, void *ctx, size_t aad_len,
               const void *aad);
    int (*crypt)(const struct ccmode_chacha20poly1305 *mode, void *ctx, size_t nbytes,
                 const void *in, void *out);
    int (*finalize)(const struct ccmode_chacha20poly1305 *mode, void *ctx, size_t tag_size,
                    void *tag);
};

const struct ccmode_chacha20poly1305 *ccchacha20poly1305_encrypt_mode(void);
const struct ccmode_chacha20poly1305 *ccchacha20poly1305_decrypt_mode(void);

/* One-shot helper behind ccchacha20poly1305_one_shot(); not normally called. */
int ccchacha20poly1305_one_shot_impl(const struct ccmode_chacha20poly1305 *mode, const void *key,
                                     size_t key_len, const void *nonce, const void *aad,
                                     size_t aad_len, const void *in, size_t nbytes, void *out,
                                     void *tag, size_t tag_len);

#define ccchacha20poly1305_ctx_size(mode) ((size_t)sizeof(struct ccchacha20poly1305_ctx))
#define ccchacha20poly1305_ctx_decl(mode, name)                                                    \
    unsigned char name[sizeof(struct ccchacha20poly1305_ctx)] CC_ALIGNED(8)

#define ccchacha20poly1305_init(_m, _c, _kl, _k) ((_m)->setkey((_m), (_c), (_kl), (_k)))
#define ccchacha20poly1305_set_iv(_m, _c, _iv) ((_m)->set_iv((_m), (_c), (_iv)))
#define ccchacha20poly1305_aad(_m, _c, _n, _p) ((_m)->aad((_m), (_c), (_n), (_p)))
#define ccchacha20poly1305_update(_m, _c, _n, _i, _o) ((_m)->crypt((_m), (_c), (_n), (_i), (_o)))
#define ccchacha20poly1305_finalize(_m, _c, _n, _t) ((_m)->finalize((_m), (_c), (_n), (_t)))

/*
 * setkey, set_iv, aad, crypt and finalize against a context on the stack.
 * With the decrypt mode `in` is ciphertext, `out` is plaintext and `tag` is the
 * received tag, which is only read: the result is CCERR_INTEGRITY and `out` is
 * cleared when it is not the tag of the message.
 */
#define ccchacha20poly1305_one_shot(mode, key, key_len, nonce, aad, aad_len, in, nbytes, out, tag, \
                                    tag_len)                                                       \
    ccchacha20poly1305_one_shot_impl((mode), (key), (key_len), (nonce), (aad), (aad_len), (in),    \
                                     (nbytes), (out), (tag), (tag_len))

#endif /* _CORECRYPTO_CCCHACHA20POLY1305_H_ */
