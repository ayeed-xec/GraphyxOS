/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * g_crypto_funcs ChaCha20-Poly1305 vtable (Kernel/libcc_kext, milestone M8).
 *
 * The table field is `ccchacha20poly1305_fns_t`, the Apple vtable declared in
 * Kernel/xnu/libkern/libkern/crypto/register_crypto.h.  Its members are
 * `info`, `init`, `reset`, `setnonce`, `incnonce`, `aad`, `encrypt`,
 * `finalize`, `decrypt` and `verify`; there is no `setkey` or `one_shot` in
 * this tree's header.  Each member bridges to `ccmode_chacha20poly1305`:
 *
 *   init      = encrypt mode setkey (32-byte key)
 *   reset     = drop the message state, keep the key schedule
 *   setnonce  = set_iv
 *   incnonce  = increment the 96-bit nonce little-endian, then set_iv
 *   aad       = aad
 *   encrypt   = encrypt mode crypt
 *   finalize  = encrypt mode finalize (16-byte tag)
 *   decrypt   = decrypt mode crypt
 *   verify    = decrypt mode finalize + constant-time compare
 *
 * `struct ccchacha20poly1305_info` is Apple's "just a stub right now"
 * descriptor: it carries no parameters and no implementation number.  This
 * tree's mode also needs none, so `info()` returns a pointer to one zeroed
 * stub.  The field is never read; it exists only because the vtable has it.
 *
 * The context is this tree's `struct ccchacha20poly1305_ctx`.  Its layout is
 * not Apple's, so a caller must allocate `sizeof(struct
 * ccchacha20poly1305_ctx)`, not the size from Apple's header.
 */

#ifndef _CORECRYPTO_CCCHACHA_COMPAT_H_
#define _CORECRYPTO_CCCHACHA_COMPAT_H_

#include <corecrypto/cc.h>
#include <corecrypto/ccchacha20poly1305.h>

#include <stddef.h>
#include <stdint.h>

typedef struct ccchacha20poly1305_ctx ccchacha20poly1305_ctx;

struct ccchacha20poly1305_info {
    unsigned reserved; /* never read; Apple's descriptor is an empty stub */
};

#ifndef _CRYPTO_REGISTER_CRYPTO_H_
typedef const struct ccchacha20poly1305_fns {
    const struct ccchacha20poly1305_info *(*info)(void);
    int (*init)(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx,
                const uint8_t *key);
    int (*reset)(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx);
    int (*setnonce)(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx,
                    const uint8_t *nonce);
    int (*incnonce)(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx,
                    uint8_t *nonce);
    int (*aad)(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx,
               size_t nbytes, const void *aad);
    int (*encrypt)(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx,
                   size_t nbytes, const void *ptext, void *ctext);
    int (*finalize)(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx,
                    uint8_t *tag);
    int (*decrypt)(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx,
                   size_t nbytes, const void *ctext, void *ptext);
    int (*verify)(const struct ccchacha20poly1305_info *info, ccchacha20poly1305_ctx *ctx,
                  const uint8_t *tag);
} *ccchacha20poly1305_fns_t;
#endif /* _CRYPTO_REGISTER_CRYPTO_H_ */

extern const struct ccchacha20poly1305_fns ccchacha20poly1305_fns;

#endif /* _CORECRYPTO_CCCHACHA_COMPAT_H_ */
