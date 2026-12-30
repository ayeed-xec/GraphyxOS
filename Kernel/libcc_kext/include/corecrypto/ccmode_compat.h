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
 * GCM with the IVs made here, for a sender that must never repeat one: the
 * deterministic construction of SP 800-38D section 8.2.1, a fixed field of 4
 * bytes and a 64-bit big-endian counter. xnu's IPsec is the caller
 * (`bsd/netinet6/esp_rijndael.c`): the fixed field is the salt of RFC 4106, the
 * counter goes into the packet, and each packet is
 *
 *     reset, inc_iv, aad, gcm, finalize
 *
 * so the sequence belongs to the key and outlives reset and finalize. What ends
 * it is a new init, or a set_iv that is accepted: section 8.2 allows one
 * construction for a key, and an IV from outside could be one of the sequence.
 */
/* Sets the key and starts a message under the 12 bytes at `iv`, which are also
 * the first IV of the sequence. An error for a key length AES rejects. */
int ccgcm_init_with_iv(const struct ccmode_gcm *mode, void *ctx, size_t key_len, const void *key,
                       const void *iv);
/* Starts a message under the next IV, one more than the last, and writes its
 * CCGCM_IV_SIZE bytes to `iv`. An error, with `iv` untouched and no message
 * started, when there is no sequence or when it has come back to its first IV. */
int ccgcm_inc_iv(const struct ccmode_gcm *mode, void *ctx, void *iv);

#endif /* _CORECRYPTO_CCMODE_COMPAT_H_ */
