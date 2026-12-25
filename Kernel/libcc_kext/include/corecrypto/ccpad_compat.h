/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Table-facing CBC-CS3 entry points (Kernel/libcc_kext, milestone M8).
 *
 * `g_crypto_funcs` wants `ccpad_cts3_encrypt_fn` and `ccpad_cts3_decrypt_fn`
 * in Apple's shape:
 *
 *   size_t (*)(const struct ccmode_cbc *cbc, cccbc_ctx *cbc_key,
 *              cccbc_iv *iv, size_t nbytes, const void *in, void *out)
 *
 * Apple calls that the "cbc" mode even for CTS3: the key is already expanded
 * by `cccbc_init()` and the IV is a separate 16-byte block.  This tree has no
 * `cccbc_ctx`/`cccbc_iv` typedefs (its ccmode_cbc context is a plain
 * `struct ccaes_key`), so the two names are supplied here.  They alias the
 * layouts `ccpad_cts3_*` already uses, which keeps the bridge a memcpy and
 * leaves the frozen `ccpad.h` alone.
 *
 * The compat entry points build a `struct ccpad_cts3_ctx` from the caller's
 * key and IV, call `ccpad_cts3_encrypt()`/`_decrypt()`, and copy the CBC
 * chaining value C_n (the last full ciphertext block) back to `*iv` so a
 * caller can chain segments.  For encryption C_n is in `out`, for decryption
 * it is in `in`.  They return `nbytes` on success and 0 on failure, matching
 * the table's size_t convention.
 */

#ifndef _CORECRYPTO_CCPAD_COMPAT_H_
#define _CORECRYPTO_CCPAD_COMPAT_H_

#include <corecrypto/cc.h>
#include <corecrypto/ccaes.h>
#include <corecrypto/ccdes.h>
#include <corecrypto/ccpad.h>

/*
 * The CBC context XNU and this library's CTS3 bridge pass by pointer. It is a
 * real tagged struct because XNU spells the same object both ways —
 * `struct cccbc_ctx` (libkern/crypto/aes.h, gss_krb5_mech.c) and `cccbc_ctx`
 * (this header, cts3_compat.c) — and when the typedef named another tag
 * (`struct ccaes_key`), `struct cccbc_ctx` became an undefined, incompatible
 * type and 21 kernel units stopped compiling (wave-2-t0-boot, Docs/STATUS.md).
 *
 * The AES schedule sits first, so a caller's AES-CBC context reads in place
 * with no copy; the union also reserves room for the DES/3DES schedule the
 * kernel runs through the same declaration macros, so a context sized for
 * either cipher fits.
 */
struct cccbc_ctx {
    union {
        struct ccaes_key aes;
        struct ccdes_key des;
    } key;
};
typedef struct cccbc_ctx cccbc_ctx;
typedef unsigned char cccbc_iv[CCAES_BLOCK_SIZE];

typedef size_t (*ccpad_cts3_crypt_fn_t)(const struct ccmode_cbc *cbc, cccbc_ctx *cbc_key,
                                        cccbc_iv *iv, size_t nbytes, const void *in, void *out);

size_t ccpad_cts3_encrypt_compat(const struct ccmode_cbc *cbc, cccbc_ctx *cbc_key, cccbc_iv *iv,
                                 size_t nbytes, const void *in, void *out);
size_t ccpad_cts3_decrypt_compat(const struct ccmode_cbc *cbc, cccbc_ctx *cbc_key, cccbc_iv *iv,
                                 size_t nbytes, const void *in, void *out);

/*
 * The same two entry points under the name the kernel's NFS GSS code calls
 * (`bsd/nfs/gss/gss_krb5_mech.c:797`). The kernel defines both itself, in
 * `bsd/nfs/gss/ccrypto.c:80-98`, as calls through `g_crypto_funcs`'
 * `ccpad_cts3_encrypt_fn`/`ccpad_cts3_decrypt_fn` -- which the table fills with
 * the `_compat` pair above -- and takes the prototypes from this header: without
 * them `ccrypto.c` has definitions with no previous prototype and
 * `gss_krb5_mech.c` an undeclared identifier. This library defines neither
 * name, so the kernel's definitions are the only ones in its link.
 */
size_t ccpad_cts3_encrypt(const struct ccmode_cbc *cbc, cccbc_ctx *cbc_key, cccbc_iv *iv,
                          size_t nbytes, const void *in, void *out);
size_t ccpad_cts3_decrypt(const struct ccmode_cbc *cbc, cccbc_ctx *cbc_key, cccbc_iv *iv,
                          size_t nbytes, const void *in, void *out);

/*
 * `cccbc_ctx_decl()`, `cccbc_iv_decl()` and `cccbc_ctx_clear()` come with the
 * padding header for the kernel: `bsd/nfs/gss/gss_krb5_mech.h` includes
 * `ccaes.h`, `ccdes.h` and `ccpad.h` and then declares its contexts with them
 * (`gss_krb5_mech.c:945-946`, `:1069`). They are defined in `ccmode.h`, which
 * needs the two typedefs above, so it is included after them.
 */
#include <corecrypto/ccmode.h>

#endif /* _CORECRYPTO_CCPAD_COMPAT_H_ */
