/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The aggregate mode header, at the name XNU includes: <corecrypto/ccmode.h>.
 *
 * Apple's file of this name gathers every mode header it ships. This one gathers
 * the modes this library implements, so a translation unit that includes
 * <corecrypto/ccmode.h> gets the mode structures this library's accessors
 * return, and not a second, incompatible definition of the same names from the
 * vendored header. Modes this library does not implement (SIV) are absent by
 * design; a caller that needs one does not get a stub here.
 */

#ifndef _CORECRYPTO_CCMODE_H_
#define _CORECRYPTO_CCMODE_H_

#include <corecrypto/ccaes.h>         /* the AES modes of SP 800-38A */
#include <corecrypto/ccccm.h>         /* ccmode_ccm */
#include <corecrypto/ccgcm.h>         /* ccmode_gcm, ccgcm_ctx */
#include <corecrypto/ccmode_compat.h> /* the DES mode accessors, ccgcm_init_with_iv */
#include <corecrypto/ccmode_impl.h>   /* the mode structures */
#include <corecrypto/ccpad.h>         /* ccpad_cts3 */
#include <corecrypto/ccwrap.h>        /* ccmode_kw */
#include <corecrypto/ccxts.h>         /* ccmode_xts */

/*
 * The context-declaration macros the kernel's own mode users size their
 * contexts with: `libkern/libkern/crypto/aes.h` declares `aes_decrypt_ctx` with
 * `cccbc_ctx_decl()`, and `bsd/dev/random`, `osfmk/kern/kcdata` and the XTS
 * users name the rest. Apple's `ccmode.h` carried them; ours did not, so every
 * one of those declarations expanded to an undeclared identifier.
 *
 * Each macro declares an array of the context type itself, because the callers
 * use the declared name as a pointer to that type:
 * `ccecb_ctx *ctx = enc ? ks->enc : ks->dec;` (`libkern/crypto/corecrypto_des.c:61`),
 * and `gss_krb5_mech.c:797` hands its `cccbc_ctx_decl()` and `cccbc_iv_decl()`
 * names to a `(cccbc_ctx *, cccbc_iv *)` function. An array of pointers to the
 * type decays to a pointer to a pointer and does not compile there.
 *
 * The sizes come from the mode structure at run time (`cbc->block_size`,
 * `ctx->enc_mode->size`), so these declare variable-length arrays and go
 * through `cc_ctx_decl_vla()`, which keeps -Wvla quiet for the declaration
 * alone (`libkern/crypto/corecrypto_aes.c` and `bsd/nfs/gss/gss_krb5_mech.c`
 * are compiled with -Werror). A constant size folds to an ordinary array.
 *
 * `cc_ctx_n()` rounds the requested bytes up to whole elements, and one element
 * holds the largest key schedule this library's ECB and CBC modes write (AES or
 * DES/3DES, the same union as `struct cccbc_ctx` in `ccpad_compat.h`). So a
 * declaration is never smaller than what `init` fills, whatever size the caller
 * computed: the kernel sizes `des_ecb_key_schedule` with a constant from
 * Apple's implementation (`DES_ECB_CTX_MAX_SIZE`, `libkern/libkern/crypto/des.h:48`),
 * which is half of `struct ccdes_key`.
 */
struct ccecb_ctx {
    union {
        struct ccaes_key aes;
        struct ccdes_key des;
    } key;
};
typedef struct ccecb_ctx ccecb_ctx;
typedef struct ccecb_ctx *ccecb_ctx_t;
typedef struct cccbc_ctx *cccbc_ctx_t;
typedef cccbc_iv *cccbc_iv_t;

#define ccecb_ctx_n(_size_) cc_ctx_n(ccecb_ctx, (_size_))
#define ccecb_ctx_decl(_size_, _name_) cc_ctx_decl_vla(ccecb_ctx, (_size_), _name_)
#define cccbc_ctx_n(_size_) cc_ctx_n(cccbc_ctx, (_size_))
#define cccbc_ctx_decl(_size_, _name_) cc_ctx_decl_vla(cccbc_ctx, (_size_), _name_)
#define cccfb_ctx_decl(_size_, _name_) cc_ctx_decl_vla(cccfb_ctx, (_size_), _name_)
#define cccfb8_ctx_decl(_size_, _name_) cc_ctx_decl_vla(cccfb8_ctx, (_size_), _name_)
#define ccctr_ctx_decl(_size_, _name_) cc_ctx_decl_vla(ccctr_ctx, (_size_), _name_)
#define ccofb_ctx_decl(_size_, _name_) cc_ctx_decl_vla(ccofb_ctx, (_size_), _name_)
#define ccecb_ctx_clear(_size_, _name_) cc_clear((_size_), (_name_))
#define cccbc_ctx_clear(_size_, _name_) cc_clear((_size_), (_name_))
/* Apple's contract: `cccbc_iv_n` is the IV length in bytes, read from the mode
 * the caller already holds, and `cccbc_iv_decl` takes that length. */
#define cccbc_iv_n(_mode_) ((_mode_)->block_size)
#define cccbc_iv_decl(_size_, _name_) cc_ctx_decl_vla(cccbc_iv, (_size_), _name_)
/*
 * The size accessors callers put their allocations and the IV length through.
 * Each reads the field the mode structure already carries, so a mode's own
 * numbers stay the only source of truth.
 */
#define ccecb_block_size(_mode_) ((_mode_)->block_size)
#define ccecb_context_size(_mode_) ((_mode_)->size)
#define cccbc_block_size(_mode_) ((_mode_)->block_size)
#define cccbc_context_size(_mode_) ((_mode_)->size)
#define cccfb_context_size(_mode_) ((_mode_)->size)
#define cccfb_block_size(_mode_) ((_mode_)->block_size)
#define cccfb8_context_size(_mode_) ((_mode_)->size)
#define cccfb8_block_size(_mode_) ((_mode_)->block_size)
#define ccctr_context_size(_mode_) ((_mode_)->size)
#define ccctr_block_size(_mode_) ((_mode_)->block_size)
#define ccofb_context_size(_mode_) ((_mode_)->size)
#define ccofb_block_size(_mode_) ((_mode_)->block_size)
#define cccbc_iv_clear(_size_, _name_) cc_clear((_size_), (_name_))

/* Key, IV, any number of blocks: a NULL iv is one of zeros. Returns 0, or what
   the mode says of a key it does not take, and then writes nothing. */
int cccbc_one_shot(const struct ccmode_cbc *mode, size_t key_len, const void *key, const void *iv,
                   size_t nblocks, const void *in, void *out);

#endif /* _CORECRYPTO_CCMODE_H_ */
