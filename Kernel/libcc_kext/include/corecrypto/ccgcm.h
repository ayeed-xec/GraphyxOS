/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-GCM (NIST SP 800-38D) in the shape corecrypto's callers use:
 * `ccaes_gcm_encrypt_mode()` and `ccaes_gcm_decrypt_mode()` return a
 * `const struct ccmode_gcm *`, and the `ccgcm_*` macros drive it.
 *
 * A context is `struct ccgcm_ctx`: the AES key schedule, the GHASH subkey and
 * accumulator, the pre-counter J0, the working counter and the partial blocks
 * that streaming calls carry across, and the IV sequence of
 * `ccgcm_init_with_iv()`, which outlives a message. Encryption and decryption differ only in
 * which bytes GHASH sees, so each mode has its own `gcm` entry point.
 *
 * `finalize` on encryption writes the tag. On decryption the caller passes the
 * received tag in the same buffer: it is compared in constant time, and
 * replaced by the computed one. The result is 0, or CCMODE_INTEGRITY_FAILURE
 * when the two differ. The kernel's ESP input accepts a packet on that result
 * alone (`bsd/netinet6/esp_input.c`), and CommonCrypto's deprecated
 * `CCCryptorGCMFinal()` ignores it and hands the computed tag to its caller.
 *
 * Decryption accepts no tag under 8 bytes: the result for one is
 * CCERR_PARAMETER, never 0, whatever the bytes are. The computed tag is still
 * put in the buffer, for `CCCryptorGCMFinal()`. `ccgcm_one_shot()` refuses such
 * a length before it decrypts anything.
 */

#ifndef _CORECRYPTO_CCGCM_H_
#define _CORECRYPTO_CCGCM_H_

#include <corecrypto/cc.h>
#include <corecrypto/ccaes.h>

#define CCGCM_TAG_SIZE 16
#define CCGCM_IV_SIZE 12
/* The leading bytes of an IV that ccgcm_inc_iv() leaves alone: SP 800-38D
 * section 8.2.1's fixed field, which for ESP is the salt of RFC 4106. */
#define CCGCM_IV_FIXED 4
/* NIST SP 800-38D fixes the GCM IV at 96 bits. */
#define CCGCM_IV_NBYTES 12
/* A GCM tag and its working block are one AES block; IOHibernatePrivate.h
 * sizes the tag it stores with this name. */
#define CCGCM_BLOCK_NBYTES CCAES_BLOCK_SIZE

/* Internal state flags; callers never name them. */
#define CCGCM_KEY_SET 0x1u
#define CCGCM_IV_SET 0x2u
#define CCGCM_AAD_DONE 0x4u
#define CCGCM_IV_COUNTS 0x8u /* iv and iv_first hold a sequence for ccgcm_inc_iv */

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
    unsigned char iv[CCGCM_IV_SIZE];                        /* the last one of the sequence */
    unsigned char iv_first[CCGCM_IV_SIZE - CCGCM_IV_FIXED]; /* where its counter began */
    unsigned flags;
};

typedef struct ccgcm_ctx ccgcm_ctx;

const struct ccmode_gcm *ccaes_gcm_encrypt_mode(void);
const struct ccmode_gcm *ccaes_gcm_decrypt_mode(void);

#define ccgcm_context_size(mode) ((mode)->size)
#define ccgcm_ctx_size(mode) ((size_t)sizeof(struct ccgcm_ctx))
#define ccgcm_ctx_decl(mode, name) unsigned char name[sizeof(struct ccgcm_ctx)] CC_ALIGNED(8)

#define ccgcm_init(_m, _c, _kl, _k) ((_m)->init((_m), (_c), (_kl), (_k)))
#define ccgcm_set_iv(_m, _c, _n, _iv) ((_m)->set_iv((_m), (_c), (_n), (_iv)))
#define ccgcm_reset(_m, _c) ((_m)->reset((_m), (_c)))
#define ccgcm_aad(_m, _c, _n, _p) ((_m)->aad((_m), (_c), (_n), (_p)))
#define ccgcm_update(_m, _c, _n, _i, _o) ((_m)->gcm((_c), (_n), (_i), (_o)))
#define ccgcm_finalize(_m, _c, _n, _t) ((_m)->finalize((_m), (_c), (_n), (_t)))

/*
 * `ccgcm_set_iv()` for the deprecated CommonCrypto calls that take an IV of no
 * bytes. SP 800-38D section 5.2.1.1 does not allow one; GHASH of nothing is
 * the zero block, and the published answers (CCRegression,
 * CommonCryptoSymGCM.c) are the ones J0 = 0 gives. Two messages under one key
 * then share a keystream, so new code has no use for this.
 */
int ccgcm_set_iv_legacy(const struct ccmode_gcm *mode, void *ctx, size_t iv_len, const void *iv);

/*
 * init, set_iv, aad, gcm and finalize against a context on the stack, wiped
 * before the return. Encryption writes `tag`. Decryption only reads it, and
 * when it does not match, clears `out` and returns CCMODE_INTEGRITY_FAILURE.
 */
int ccgcm_one_shot(const struct ccmode_gcm *mode, size_t key_len, const void *key, size_t iv_len,
                   const void *iv, size_t aad_len, const void *aad, size_t nbytes, const void *in,
                   void *out, size_t tag_len, void *tag);

#endif /* _CORECRYPTO_CCGCM_H_ */
