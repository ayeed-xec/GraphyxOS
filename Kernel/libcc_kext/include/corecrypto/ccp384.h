/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NIST P-384 (secp384r1) and P-521 (secp521r1) key agreement and signatures.
 *
 * Public keys are X || Y, each coordinate big-endian in COORD_BYTES bytes.
 * Private keys and ECDSA scalars are big-endian in SCALAR_BYTES bytes. ECDH
 * returns the x coordinate of the shared point. Signatures hash the message
 * with SHA-384 (P-384) or SHA-512 (P-521) and derive the nonce with RFC 6979,
 * so the same key, hash and message always produce the same r and s.
 *
 * Every function returns 0 on success and -1 on a NULL argument, a public key
 * whose coordinates are not on the curve, a scalar outside [1, n-1], an r or s
 * outside [1, n-1], or a signature that does not verify.
 */
#ifndef CORE_CRYPTO_CCP384_H
#define CORE_CRYPTO_CCP384_H

#define CCP384_COORD_BYTES 48
#define CCP384_SCALAR_BYTES 48
#define CCP384_KEY_BYTES 48
#define CCP384_HASH_BYTES 48
#define CCP384_PRIVKEY_BYTES CCP384_KEY_BYTES
#define CCP384_PUBKEY_BYTES (2 * CCP384_COORD_BYTES)

#define CCP521_COORD_BYTES 66
#define CCP521_SCALAR_BYTES 66
#define CCP521_KEY_BYTES 66
#define CCP521_HASH_BYTES 64
#define CCP521_PRIVKEY_BYTES CCP521_KEY_BYTES
#define CCP521_PUBKEY_BYTES (2 * CCP521_COORD_BYTES)

/*
 * Derives a key pair from SCALAR_BYTES of caller-supplied randomness. The value
 * is reduced modulo n; zero becomes one.
 */
int ccp384_keygen(unsigned char pub[CCP384_PUBKEY_BYTES], unsigned char priv[CCP384_KEY_BYTES],
                  const unsigned char random[CCP384_KEY_BYTES]);
int ccp521_keygen(unsigned char pub[CCP521_PUBKEY_BYTES], unsigned char priv[CCP521_KEY_BYTES],
                  const unsigned char random[CCP521_KEY_BYTES]);

/* ECDH: out = x(priv * pub). */
int ccp384_ecdh(unsigned char out[CCP384_COORD_BYTES], const unsigned char pub[CCP384_PUBKEY_BYTES],
                const unsigned char priv[CCP384_KEY_BYTES]);
int ccp521_ecdh(unsigned char out[CCP521_COORD_BYTES], const unsigned char pub[CCP521_PUBKEY_BYTES],
                const unsigned char priv[CCP521_KEY_BYTES]);

/* Deterministic ECDSA (RFC 6979) over a SHA-384 / SHA-512 message hash. */
int ccp384_ecdsa_sign(unsigned char r[CCP384_SCALAR_BYTES], unsigned char s[CCP384_SCALAR_BYTES],
                      const unsigned char msg_hash[CCP384_HASH_BYTES],
                      const unsigned char priv[CCP384_KEY_BYTES]);
int ccp521_ecdsa_sign(unsigned char r[CCP521_SCALAR_BYTES], unsigned char s[CCP521_SCALAR_BYTES],
                      const unsigned char msg_hash[CCP521_HASH_BYTES],
                      const unsigned char priv[CCP521_KEY_BYTES]);

int ccp384_ecdsa_verify(const unsigned char r[CCP384_SCALAR_BYTES],
                        const unsigned char s[CCP384_SCALAR_BYTES],
                        const unsigned char msg_hash[CCP384_HASH_BYTES],
                        const unsigned char pub[CCP384_PUBKEY_BYTES]);
int ccp521_ecdsa_verify(const unsigned char r[CCP521_SCALAR_BYTES],
                        const unsigned char s[CCP521_SCALAR_BYTES],
                        const unsigned char msg_hash[CCP521_HASH_BYTES],
                        const unsigned char pub[CCP521_PUBKEY_BYTES]);

#endif /* CORE_CRYPTO_CCP384_H */
