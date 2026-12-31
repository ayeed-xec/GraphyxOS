/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * DES (FIPS 46-3) and Triple-DES EDE (SP 800-67) in ECB and CBC, in the plain
 * call shape the rest of libcc_kext uses: expand a key once into a
 * `struct ccdes_key`, then encrypt or decrypt whole 8-byte blocks. There is no
 * allocation and no assertion; a key length other than 8 or 24 is refused by
 * leaving the schedule zeroed.
 *
 * The struct carries the single-DES schedule and the three-key schedule side
 * by side. An 8-byte key fills the three-key schedule with that one key, so
 * `ccdes3_*` on it degenerates to single DES exactly as EDE with K1=K2=K3
 * does; a 24-byte key fills all four schedules, with `ccdes_*` using K1.
 */

#ifndef _CORECRYPTO_CCDES_H_
#define _CORECRYPTO_CCDES_H_

#include <corecrypto/cc.h>
#include <corecrypto/ccmode_impl.h>

#define CCDES_BLOCK_SIZE 8
#define CCDES_KEY_SIZE 8
#define CCDES3_KEY_SIZE 24

/* 16 subkeys of 48 bits for DES, and three such schedules for 3DES EDE. */
struct ccdes_key {
    uint64_t subkeys[16];
    uint64_t subkeys3[3][16];
};

/* Expands an 8-byte (DES) or 24-byte (3DES EDE) key into `key`. */
void ccdes_init(struct ccdes_key *key, size_t key_len, const void *raw);

/* One-block DES ECB; `in` and `out` are 8 bytes and may alias. */
void ccdes_ecb_encrypt(const struct ccdes_key *key, const void *in, void *out);
/* See ccdes_ecb_encrypt. */
void ccdes_ecb_decrypt(const struct ccdes_key *key, const void *in, void *out);
void ccdes_cbc_encrypt(const struct ccdes_key *key, void *iv, size_t nblocks, const void *in,
                       void *out);
void ccdes_cbc_decrypt(const struct ccdes_key *key, void *iv, size_t nblocks, const void *in,
                       void *out);

/*
 * FIPS 113 (X9.9) CBC-MAC: CBC-encrypts the whole blocks under a zero IV and
 * writes the final block to `out` (8 bytes; FIPS 113 takes its last four). Returns 0, or
 * -1 with `out` zeroed when `in_nbytes` is zero or not a multiple of eight.
 * With an 8-byte key the two forms chain under the same schedule.
 */
int ccdes_cbc_mac(const struct ccdes_key *key, const void *in, size_t in_nbytes, void *out);
/* See ccdes_cbc_mac; EDE schedule, for a 24-byte key. */
int ccdes3_cbc_mac(const struct ccdes_key *key, const void *in, size_t in_nbytes, void *out);

/*
 * The checksum of a message of any length: CBC encryption from the eight-byte
 * `iv` under a key of 8 or 24 bytes, a short last block filled with zeros. The
 * last block goes to `out`, which may be NULL, and its last four bytes come back
 * as a big-endian number. A key of another length gives 0 and eight zeros.
 */
uint32_t ccdes_cbc_cksum(const void *in, void *out, size_t in_nbytes, const void *key,
                         size_t key_nbytes, const void *iv);

/* One-block 3DES (EDE) ECB; `in` and `out` are 8 bytes and may alias. */
void ccdes3_ecb_encrypt(const struct ccdes_key *key, const void *in,
                        void *out); /* See ccdes3_ecb_encrypt. */
void ccdes3_ecb_decrypt(const struct ccdes_key *key, const void *in, void *out);
void ccdes3_cbc_encrypt(const struct ccdes_key *key, void *iv, size_t nblocks, const void *in,
                        void *out);
void ccdes3_cbc_decrypt(const struct ccdes_key *key, void *iv, size_t nblocks, const void *in,
                        void *out);

/*
 * Reports whether an 8-byte key is one of the four weak or twelve semi-weak
 * DES keys (FIPS 74, listed in SP 800-67), or whether a 24-byte key has a weak
 * component or two equal components. Parity bits are ignored. Lengths other
 * than 8 and 24 are not keys and answer 0.
 */
int ccdes_key_is_weak(const void *key, size_t key_len);

/* Rewrites every byte in place to odd parity, as SP 800-67 asks of a DES key. */
void ccdes_key_set_odd_parity(void *key, size_t key_len);

/*
 * SP 800-38A modes; see <corecrypto/ccmode_impl.h> for how they are called.
 * `ccdes_*` takes an 8-byte key and `ccdes3_*` a 24-byte one. Weak, semi-weak
 * and repeated keys are accepted: `ccdes_key_is_weak()` is for a caller that
 * wants to refuse them.
 */
const struct ccmode_ecb *ccdes_ecb_encrypt_mode(void);
const struct ccmode_ecb *ccdes_ecb_decrypt_mode(void);
const struct ccmode_cbc *ccdes_cbc_encrypt_mode(void);
const struct ccmode_cbc *ccdes_cbc_decrypt_mode(void);
const struct ccmode_cfb *ccdes_cfb_encrypt_mode(void);
const struct ccmode_cfb *ccdes_cfb_decrypt_mode(void);
const struct ccmode_cfb8 *ccdes_cfb8_encrypt_mode(void);
const struct ccmode_cfb8 *ccdes_cfb8_decrypt_mode(void);
const struct ccmode_ctr *ccdes_ctr_crypt_mode(void);
const struct ccmode_ofb *ccdes_ofb_crypt_mode(void);

/*
 * The kernel defines the two CBC accessors itself, as lookups in
 * `g_crypto_funcs` (`bsd/nfs/gss/ccrypto.c`), so a kernel build of this library
 * leaves them out.
 */
const struct ccmode_ecb *ccdes3_ecb_encrypt_mode(void);
const struct ccmode_ecb *ccdes3_ecb_decrypt_mode(void);
const struct ccmode_cbc *ccdes3_cbc_encrypt_mode(void);
const struct ccmode_cbc *ccdes3_cbc_decrypt_mode(void);
const struct ccmode_cfb *ccdes3_cfb_encrypt_mode(void);
const struct ccmode_cfb *ccdes3_cfb_decrypt_mode(void);
const struct ccmode_cfb8 *ccdes3_cfb8_encrypt_mode(void);
const struct ccmode_cfb8 *ccdes3_cfb8_decrypt_mode(void);
const struct ccmode_ctr *ccdes3_ctr_crypt_mode(void);
const struct ccmode_ofb *ccdes3_ofb_crypt_mode(void);

#endif /* _CORECRYPTO_CCDES_H_ */
