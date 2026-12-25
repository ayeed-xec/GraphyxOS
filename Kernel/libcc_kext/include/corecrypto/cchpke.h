/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * HPKE (RFC 9180), ciphersuite DHKEM(X25519, HKDF-SHA256) / HKDF-SHA256 /
 * AES-128-GCM (kem_id 0x0020, kdf_id 0x0001, aead_id 0x0001).
 *
 * The single-shot API follows RFC 9180 sections 4, 5.1, 5.2 and 6.1 and only
 * the base (0x00) and PSK (0x01) modes are provided. A sequence number is
 * fixed at zero, so the AEAD nonce is the key schedule's base_nonce.
 *
 * `skE` is an explicit parameter so a caller can reproduce the fixed test
 * vectors of RFC 9180 Appendix A. Production callers pass fresh random bytes
 * from a CSPRNG as skE; the ephemeral public key `enc` is derived from it.
 *
 * Every function returns 0 on success and -1 on a bad argument, an
 * unsupported mode or algorithm identifier, or a tag that does not verify.
 * A failed open clears the plaintext buffer before returning.
 */

#ifndef _CORECRYPTO_CCHPKE_H_
#define _CORECRYPTO_CCHPKE_H_

#include <stddef.h>
#include <stdint.h>

#define CCHPKE_MODE_BASE 0x00
#define CCHPKE_MODE_PSK 0x01

#define CCHPKE_KEM_ID 0x0020
#define CCHPKE_KDF_ID 0x0001
#define CCHPKE_AEAD_ID 0x0001

#define CCHPKE_NK 16
#define CCHPKE_NN 12
#define CCHPKE_NH 32
#define CCHPKE_NT 16

#define CCHPKE_NENC 32
#define CCHPKE_NSK 32
#define CCHPKE_NPK 32
#define CCHPKE_NSECRET 32

/* mode || psk_id_hash[Nh] || info_hash[Nh] (RFC 9180 section 5.1). */
#define CCHPKE_KEY_SCHEDULE_CONTEXT_SIZE (1 + 2 * CCHPKE_NH)

/*
 * DHKEM(X25519, HKDF-SHA256) Encap() and Decap() (RFC 9180 sections 4.1 and
 * 7.1.3). `skE` is the sender's ephemeral private key.
 */
int cchpke_dhkem_encap(uint8_t *enc, uint8_t *shared_secret, const uint8_t *pkR,
                       const uint8_t *skE);
int cchpke_dhkem_decap(uint8_t *shared_secret, const uint8_t *enc, const uint8_t *skR);

/*
 * KeySchedule() pieces (RFC 9180 section 5.1). `psk` and `psk_id` must both be
 * empty in base mode and both be non-empty in PSK mode. `psk`, `psk_id` and
 * `info` may be NULL when their length is zero.
 */
int cchpke_key_schedule_context(uint8_t mode, const void *psk_id, size_t psk_id_len,
                                const void *info, size_t info_len, uint8_t *context);
int cchpke_key_schedule(uint8_t mode, const uint8_t *shared_secret, const void *info,
                        size_t info_len, const void *psk, size_t psk_len, const void *psk_id,
                        size_t psk_id_len, uint8_t *secret, uint8_t *key, uint8_t *base_nonce);

/*
 * Seal() and Open() (RFC 9180 section 6.1). `ct` holds pt_len + CCHPKE_NT
 * bytes. `info`, `aad` and `pt`/`ct` may be NULL only when their length is
 * zero. `open` writes pt_len bytes to `pt`.
 */
int cchpke_seal(uint8_t *enc, uint8_t *ct, size_t pt_len, const uint8_t *pkR, const uint8_t *skE,
                const void *info, size_t info_len, const void *aad, size_t aad_len, const void *pt);
int cchpke_open(uint8_t *pt, size_t pt_len, const uint8_t *enc, const uint8_t *skR,
                const void *info, size_t info_len, const void *aad, size_t aad_len,
                const uint8_t *ct);

int cchpke_seal_psk(uint8_t *enc, uint8_t *ct, size_t pt_len, const uint8_t *pkR,
                    const uint8_t *skE, const void *info, size_t info_len, const void *aad,
                    size_t aad_len, const void *pt, const void *psk, size_t psk_len,
                    const void *psk_id, size_t psk_id_len);
int cchpke_open_psk(uint8_t *pt, size_t pt_len, const uint8_t *enc, const uint8_t *skR,
                    const void *info, size_t info_len, const void *aad, size_t aad_len,
                    const uint8_t *ct, const void *psk, size_t psk_len, const void *psk_id,
                    size_t psk_id_len);

#endif /* _CORECRYPTO_CCHPKE_H_ */
