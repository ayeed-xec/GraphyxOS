/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AES-CMAC (NIST SP 800-38B, RFC 4493).
 *
 * A context is `struct cccmac_ctx`: the AES key schedule, the two subkeys K1
 * and K2, and the block that streaming calls have not yet committed. Only the
 * final call decides whether that block takes K1 or the padded K2, so it is
 * held back until `cccmac_final` knows it is the last one.
 *
 * `cccmac_init` expands the key and returns non-zero for a key length that is
 * not 16, 24 or 32 bytes; it also returns non-zero if the AES subkey step
 * fails. `cccmac_final` writes a full 16-byte tag.
 */

#ifndef _CORECRYPTO_CCCMAC_H_
#define _CORECRYPTO_CCCMAC_H_

#include <corecrypto/cc.h>
#include <corecrypto/ccaes.h>

#define CCCMAC_BLOCK_SIZE CCAES_BLOCK_SIZE
#define CCCMAC_TAG_SIZE CCCMAC_BLOCK_SIZE

struct ccmode_cbc;

typedef struct cccmac_ctx {
    const struct ccmode_cbc *cbc; /* the AES-CBC encryption given to cccmac_init() */
    struct ccaes_key key;
    unsigned char k1[CCCMAC_BLOCK_SIZE];
    unsigned char k2[CCCMAC_BLOCK_SIZE];
    unsigned char x[CCCMAC_BLOCK_SIZE]; /* chaining value of the committed blocks */
    unsigned char buf[CCCMAC_BLOCK_SIZE];
    size_t used; /* bytes of the last block currently held in `buf` */
} *cccmac_ctx_t;

/* Starts a CMAC over the given key; key_len must be 16, 24 or 32 and `cbc` a mode
   of 16-byte blocks, which AES is the only one of. Returns -1 otherwise. */
int cccmac_init(const struct ccmode_cbc *cbc, struct cccmac_ctx *ctx, size_t key_len,
                const void *key);
/* Absorbs `len` bytes; any split of the message is allowed. */
void cccmac_update(struct cccmac_ctx *ctx, size_t len, const void *data);
/* Writes the 16-byte tag into `tag`; the context must not be reused. */
void cccmac_final(struct cccmac_ctx *ctx, void *tag);
/* The same for the first `tag_len` bytes of the tag, 1 to 16 of them; returns -1
   and leaves `tag` alone for another length. */
int cccmac_final_generate(struct cccmac_ctx *ctx, size_t tag_len, void *tag);
/* init, update, final in one call; returns -1 on a bad key length. */
int cccmac_one_shot(size_t key_len, const void *key, size_t len, const void *data, void *tag);

/* The name CommonCMAC.c calls; `cbc` is the AES-CBC encrypt mode it has in hand. */
int cccmac_one_shot_generate(const struct ccmode_cbc *cbc, size_t key_len, const void *key,
                             size_t len, const void *data, size_t tag_len, void *tag);

/* The mode the context was started with, also after the tag. */
#define cccmac_cbc(ctx) ((ctx)->cbc)

#define cccmac_ctx_size(cbc) ((void)(cbc), sizeof(struct cccmac_ctx))
#define cccmac_ctx_decl(name) unsigned char name[sizeof(struct cccmac_ctx)] CC_ALIGNED(8)

#endif /* _CORECRYPTO_CCCMAC_H_ */
