/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-GCM (NIST SP 800-38D) in the shape corecrypto's callers use:
 * `ccaes_gcm_encrypt_mode()` and `ccaes_gcm_decrypt_mode()` return a
 * `const struct ccmode_gcm *`, and the `ccgcm_*` macros drive it.
 *
 * A context is `struct ccgcm_ctx`: the AES key schedule, the GHASH subkey and
 * accumulator, the pre-counter J0, the working counter and the partial blocks
 * that streaming calls carry across. Encryption and decryption differ only in
 * which bytes GHASH sees, so each mode has its own `crypt` entry point.
 *
 * `finalize` writes the computed tag on encryption. On decryption `tag` holds
 * the received tag: it is compared in constant time, CCMODE_INTEGRITY_FAILURE
 * says that it is wrong, and the computed tag replaces it either way. The
 * plaintext is written before that, so a caller must discard it on an error.
 */

#ifndef _CORECRYPTO_CCGCM_H_
#define _CORECRYPTO_CCGCM_H_

#include <corecrypto/cc.h>
#include <corecrypto/ccaes.h>

#define CCGCM_TAG_SIZE 16
#define CCGCM_IV_SIZE 12
/* NIST SP 800-38D fixes the GCM IV at 96 bits. */
#define CCGCM_IV_NBYTES 12
/* A GCM tag and its working block are one AES block; IOHibernatePrivate.h
 * sizes the tag it stores with this name. */
#define CCGCM_BLOCK_NBYTES CCAES_BLOCK_SIZE

/* What the decryption mode's finalize returns for a wrong tag. -1 is every
 * other error; CommonCrypto's CCCryptorGCMFinal tells the two apart. */
#define CCMODE_INTEGRITY_FAILURE (-3)

/* Internal state flags; callers never name them. */
#define CCGCM_KEY_SET 0x1u
#define CCGCM_IV_SET 0x2u
#define CCGCM_AAD_DONE 0x4u
#define CCGCM_NEXT_IV_SET 0x8u

struct ccgcm_ctx {
    struct ccaes_key key;
    uint64_t h[2]; /* GHASH subkey H, big-endian word order */
    uint64_t y[2]; /* GHASH accumulator */
    unsigned char j0[CCAES_BLOCK_SIZE];
    unsigned char counter[CCAES_BLOCK_SIZE];
    unsigned char keystream[CCAES_BLOCK_SIZE];
    unsigned char aad_buf[CCAES_BLOCK_SIZE];
    unsigned char text_buf[CCAES_BLOCK_SIZE];
    uint64_t aad_bits;
    uint64_t text_bits;
    size_t aad_used;
    size_t text_used;
    size_t counter_used;
    /* The IV of ccgcm_init_with_iv, which ccgcm_inc_iv counts on; reset keeps it. */
    unsigned char next_iv[CCGCM_IV_SIZE];
    unsigned flags;
};

typedef struct ccgcm_ctx ccgcm_ctx;

struct ccmode_gcm {
    size_t size; /* sizeof this structure */
    size_t block_size;
    size_t key_size; /* the largest key it takes */
    size_t custom;
    int (*setkey)(const struct ccmode_gcm *mode, void *ctx, size_t key_len, const void *key);
    int (*reset)(const struct ccmode_gcm *mode, void *ctx);
    int (*set_iv)(const struct ccmode_gcm *mode, void *ctx, size_t iv_len, const void *iv);
    int (*aad)(const struct ccmode_gcm *mode, void *ctx, size_t aad_len, const void *aad);
    int (*crypt)(const struct ccmode_gcm *mode, void *ctx, size_t nbytes, const void *in,
                 void *out);
    int (*finalize)(const struct ccmode_gcm *mode, void *ctx, size_t tag_size, void *tag);
};

const struct ccmode_gcm *ccaes_gcm_encrypt_mode(void);
const struct ccmode_gcm *ccaes_gcm_decrypt_mode(void);

/* One-shot helper behind ccgcm_one_shot(); not normally called directly. */
int ccgcm_one_shot_impl(const struct ccmode_gcm *mode, const void *key, size_t key_len,
                        const void *iv, size_t iv_len, const void *aad, size_t aad_len,
                        const void *in, size_t nbytes, void *out, void *tag, size_t tag_len);

#define ccgcm_ctx_size(mode) ((size_t)sizeof(struct ccgcm_ctx))
#define ccgcm_ctx_decl(mode, name) unsigned char name[sizeof(struct ccgcm_ctx)] CC_ALIGNED(8)

#define ccgcm_init(_m, _c, _kl, _k) ((_m)->setkey((_m), (_c), (_kl), (_k)))
#define ccgcm_set_iv(_m, _c, _n, _iv) ((_m)->set_iv((_m), (_c), (_n), (_iv)))
#define ccgcm_reset(_m, _c) ((_m)->reset((_m), (_c)))
#define ccgcm_aad(_m, _c, _n, _p) ((_m)->aad((_m), (_c), (_n), (_p)))
#define ccgcm_update(_m, _c, _n, _i, _o) ((_m)->crypt((_m), (_c), (_n), (_i), (_o)))
#define ccgcm_finalize(_m, _c, _n, _t) ((_m)->finalize((_m), (_c), (_n), (_t)))

/*
 * setkey, set_iv, aad, crypt and finalize against a context on the stack.
 * With the decrypt mode `in` is ciphertext, `out` is plaintext and `tag` is the
 * received tag, as for finalize above.
 */
#define ccgcm_one_shot(mode, key, key_len, iv, iv_len, aad, aad_len, in, nbytes, out, tag,         \
                       tag_len)                                                                    \
    ccgcm_one_shot_impl((mode), (key), (key_len), (iv), (iv_len), (aad), (aad_len), (in),          \
                        (nbytes), (out), (tag), (tag_len))

#endif /* _CORECRYPTO_CCGCM_H_ */
