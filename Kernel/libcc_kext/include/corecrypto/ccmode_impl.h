/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * <corecrypto/ccmode_impl.h>: the mode structures, each defined once.
 *
 * The kernel (`libkern/crypto/corecrypto_{aes,aesxts,des}.c`, `bsd/nfs/gss`)
 * and CommonCrypto (`lib/corecryptoSymmetricBridge.c`) both call through the
 * members of these structures, so member names, argument order and units are
 * the ones those published callers use (ADR-341). There is no second layout for
 * either of them.
 *
 * What every mode has in common:
 *   size        bytes of context `init` fills; the caller allocates them;
 *   block_size  the unit the crypt call counts in. ECB, CBC and XTS count
 *               cipher blocks. The stream shaped modes report 1 and take any
 *               number of bytes, with a partial block carried in the context;
 *   key_size    the longest key `init` takes, in bytes;
 *   init        0, or CCERR_PARAMETER for a key length the cipher refuses,
 *               which leaves the context unusable;
 *   in, out     equal, or not overlapping at all.
 *
 * A NULL IV means an IV of zero bytes wherever one is taken:
 * `aes_encrypt()` in `corecrypto_aes.c` runs one ECB block as CBC that way.
 */

#ifndef _CORECRYPTO_CCMODE_IMPL_H_
#define _CORECRYPTO_CCMODE_IMPL_H_

#include <corecrypto/cc.h>
#include <corecrypto/cc_priv.h>

/* The two failures a mode reports about a message rather than an argument. */
#define CCMODE_INTEGRITY_FAILURE CCERR_INTEGRITY
#define CCMODE_INVALID_CALL_SEQUENCE CCERR_CALL_SEQUENCE

/*
 * Contexts whose size depends on the cipher. Each type is one storage unit:
 * the `_ctx_decl` macros in ccmode.h declare as many as `size` asks for.
 */
typedef struct cccfb_ctx {
    uint64_t unit;
} cccfb_ctx;
typedef struct cccfb8_ctx {
    uint64_t unit;
} cccfb8_ctx;
typedef struct ccctr_ctx {
    uint64_t unit;
} ccctr_ctx;
typedef struct ccofb_ctx {
    uint64_t unit;
} ccofb_ctx;

struct ccmode_ecb {
    size_t size;
    size_t block_size;
    size_t key_size;
    int (*init)(const struct ccmode_ecb *mode, void *ctx, size_t key_len, const void *key);
    int (*ecb)(const void *ctx, size_t nblocks, const void *in, void *out);
};

struct ccmode_cbc {
    size_t size;
    size_t block_size;
    size_t key_size;
    int (*init)(const struct ccmode_cbc *mode, void *ctx, size_t key_len, const void *key);
    /* Moves `iv` to the last ciphertext block, so calls chain. */
    int (*cbc)(const void *ctx, void *iv, size_t nblocks, const void *in, void *out);
};

/* CFB with a full block of feedback: CFB128 for AES, CFB64 for the others. */
struct ccmode_cfb {
    size_t size;
    size_t block_size;
    size_t key_size;
    int (*init)(const struct ccmode_cfb *mode, cccfb_ctx *ctx, size_t key_len, const void *key,
                const void *iv);
    int (*cfb)(cccfb_ctx *ctx, size_t nbytes, const void *in, void *out);
};

struct ccmode_cfb8 {
    size_t size;
    size_t block_size;
    size_t key_size;
    int (*init)(const struct ccmode_cfb8 *mode, cccfb8_ctx *ctx, size_t key_len, const void *key,
                const void *iv);
    int (*cfb8)(cccfb8_ctx *ctx, size_t nbytes, const void *in, void *out);
};

/*
 * The counter is the last eight bytes of the block, big-endian, modulo 2^64:
 * a wrap leaves the first eight bytes of a 16-byte block alone. SP 800-38A
 * appendix B.1 lets an implementation choose the width, and the expected answer
 * published in CommonCrypto's CCRegression (CommonCryptoSymCTR.c, an all-ones
 * IV) fixes it at 64 bits.
 */
struct ccmode_ctr {
    size_t size;
    size_t block_size;
    size_t ecb_block_size; /* bytes of counter `setctr` reads */
    size_t key_size;
    int (*init)(const struct ccmode_ctr *mode, ccctr_ctx *ctx, size_t key_len, const void *key,
                const void *iv);
    /* Restarts the stream at the beginning of the block `ctr` names. */
    int (*setctr)(const struct ccmode_ctr *mode, ccctr_ctx *ctx, const void *ctr);
    int (*ctr)(ccctr_ctx *ctx, size_t nbytes, const void *in, void *out);
};

struct ccmode_ofb {
    size_t size;
    size_t block_size;
    size_t key_size;
    int (*init)(const struct ccmode_ofb *mode, ccofb_ctx *ctx, size_t key_len, const void *key,
                const void *iv);
    int (*ofb)(ccofb_ctx *ctx, size_t nbytes, const void *in, void *out);
};

struct ccmode_xts {
    size_t size;
    size_t block_size;
    size_t tweak_size; /* bytes of tweak storage `set_tweak` fills */
    size_t key_size;   /* of each of the two keys */
    /* CCERR_PARAMETER for equal keys too, but with a usable context: see
     * <corecrypto/ccxts.h>. */
    int (*init)(const struct ccmode_xts *mode, void *ctx, size_t key_len, const void *data_key,
                const void *tweak_key);
    /* `tweak` = the encryption of the 16-byte data unit number `iv`. */
    int (*set_tweak)(const void *ctx, void *tweak, const void *iv);
    /* Moves `tweak` past the blocks it processed, so calls chain. */
    void (*xts)(const void *ctx, void *tweak, size_t nblocks, const void *in, void *out);
};

struct ccmode_gcm {
    size_t size;
    size_t block_size;
    size_t key_size;
    int (*init)(const struct ccmode_gcm *mode, void *ctx, size_t key_len, const void *key);
    int (*set_iv)(const struct ccmode_gcm *mode, void *ctx, size_t iv_len, const void *iv);
    int (*aad)(const struct ccmode_gcm *mode, void *ctx, size_t aad_len, const void *aad);
    int (*gcm)(void *ctx, size_t nbytes, const void *in, void *out);
    /* On decryption compares `tag` first: see <corecrypto/ccgcm.h>. */
    int (*finalize)(const struct ccmode_gcm *mode, void *ctx, size_t tag_len, void *tag);
    int (*reset)(const struct ccmode_gcm *mode, void *ctx);
};

struct ccccm_ctx;
struct _ccmode_ccm_nonce;

struct ccmode_ccm {
    size_t size;
    size_t block_size;
    size_t key_size;
    int (*init)(const struct ccmode_ccm *mode, struct ccccm_ctx *ctx, size_t key_len,
                const void *key);
    int (*set_iv)(const struct ccmode_ccm *mode, struct ccccm_ctx *ctx,
                  struct _ccmode_ccm_nonce *nonce_ctx, size_t nonce_len, const void *nonce,
                  size_t mac_size, size_t aad_len, size_t data_len);
    int (*cbcmac)(const struct ccmode_ccm *mode, struct ccccm_ctx *ctx,
                  struct _ccmode_ccm_nonce *nonce_ctx, size_t nbytes, const void *in);
    int (*ccm)(struct ccccm_ctx *ctx, struct _ccmode_ccm_nonce *nonce_ctx, size_t nbytes,
               const void *in, void *out);
    int (*finalize)(struct ccccm_ctx *ctx, struct _ccmode_ccm_nonce *nonce_ctx, void *mac);
};

#endif /* _CORECRYPTO_CCMODE_IMPL_H_ */
