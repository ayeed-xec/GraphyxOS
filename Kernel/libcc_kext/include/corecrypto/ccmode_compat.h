/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Declarations the register_crypto.h table needs beyond the headers this
 * library already ships. ccaes.h, ccdes.h, ccgcm.h and ccrng.h are frozen;
 * the DES mode accessors and the two GCM helpers live here instead so no
 * existing header has to gain a declaration.
 */

#ifndef _CORECRYPTO_CCMODE_COMPAT_H_
#define _CORECRYPTO_CCMODE_COMPAT_H_

#include <stddef.h>

struct ccdigest_info;
struct ccmode_ecb;
struct ccmode_cbc;
struct ccmode_gcm;

/* Mode accessors, one per register_crypto.h cipher-mode field. */
const struct ccmode_ecb *ccdes_ecb_encrypt_mode(void);
const struct ccmode_ecb *ccdes_ecb_decrypt_mode(void);
const struct ccmode_cbc *ccdes_cbc_encrypt_mode(void);
const struct ccmode_cbc *ccdes_cbc_decrypt_mode(void);
const struct ccmode_ecb *cctdes_ecb_encrypt_mode(void);
const struct ccmode_ecb *cctdes_ecb_decrypt_mode(void);
const struct ccmode_cbc *cctdes_cbc_encrypt_mode(void);
const struct ccmode_cbc *cctdes_cbc_decrypt_mode(void);

/*
 * The Triple-DES CBC modes under the name the kernel's NFS GSS code asks for
 * (`bsd/nfs/gss/gss_krb5_mech.c:1118-1120`). The kernel defines both itself,
 * as lookups of `g_crypto_funcs->cctdes_cbc_encrypt`/`_decrypt`
 * (`bsd/nfs/gss/ccrypto.c:62-78`), and takes the prototypes from the
 * corecrypto headers. This library's own accessors are the `cctdes_cbc_*`
 * pair above and it defines neither of these names.
 */
const struct ccmode_cbc *ccdes3_cbc_encrypt_mode(void);
const struct ccmode_cbc *ccdes3_cbc_decrypt_mode(void);

/*
 * Internal implementations behind the mode and digest names the kernel's
 * `bsd/nfs/gss/ccrypto.c` defines itself. The kernel build exports only these
 * `cckeckext_` names; non-kernel builds also export the public accessors as
 * thin wrappers so host and userland callers keep their surface.
 */
const struct ccdigest_info *cckeckext_sha1_di(void);
void cckeckext_des_key_set_odd_parity(void *key, size_t key_len);
const struct ccmode_cbc *cckeckext_aes_cbc_encrypt_mode(void);
const struct ccmode_cbc *cckeckext_aes_cbc_decrypt_mode(void);

/*
 * GCM helpers shaped like Apple's: init_with_iv sets the key and a 96-bit IV
 * in one call, inc_iv starts the next message of that key with the next IV.
 * Contexts are caller-owned and fixed size.
 */
/* Sets the key and a 96-bit IV in one call; -1 for a key length AES rejects. */
int ccgcm_init_with_iv(const struct ccmode_gcm *mode, void *ctx, size_t key_len, const void *key,
                       const void *iv);
/* Adds one to the last 64 bits of the IV given to ccgcm_init_with_iv, which a
 * reset and other messages leave alone, starts a message with the result and
 * writes its 12 bytes to `iv`. -1 if the key was set without an IV. */
int ccgcm_inc_iv(const struct ccmode_gcm *mode, void *ctx, void *iv);

#endif /* _CORECRYPTO_CCMODE_COMPAT_H_ */
