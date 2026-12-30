/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Declarations the register_crypto.h table needs beyond the headers this
 * library already ships: the Triple-DES accessors under the table's names and
 * the two GCM helpers.
 */

#ifndef _CORECRYPTO_CCMODE_COMPAT_H_
#define _CORECRYPTO_CCMODE_COMPAT_H_

#include <stddef.h>

struct ccdigest_info;
struct ccmode_ecb;
struct ccmode_cbc;
struct ccmode_gcm;

/* Triple DES under the names of its register_crypto.h fields; <corecrypto/ccdes.h>
 * has the same modes as `ccdes3_*`. */
const struct ccmode_ecb *cctdes_ecb_encrypt_mode(void);
const struct ccmode_ecb *cctdes_ecb_decrypt_mode(void);
const struct ccmode_cbc *cctdes_cbc_encrypt_mode(void);
const struct ccmode_cbc *cctdes_cbc_decrypt_mode(void);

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
 * in one call, inc_iv advances the rightmost 32 bits of the counter block and
 * copies the new block to `iv`. Contexts are caller-owned and fixed size.
 */
/* Sets the key and a 96-bit IV in one call; -1 for a key length AES rejects. */
int ccgcm_init_with_iv(const struct ccmode_gcm *mode, void *ctx, size_t key_len, const void *key,
                       const void *iv);
/* Adds one to the counter's low 32 bits and copies the new block to `iv`. */
int ccgcm_inc_iv(const struct ccmode_gcm *mode, void *ctx, void *iv);

#endif /* _CORECRYPTO_CCMODE_COMPAT_H_ */
