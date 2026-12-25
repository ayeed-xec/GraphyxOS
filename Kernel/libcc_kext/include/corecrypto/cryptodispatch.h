/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The crypto_functions dispatch layer that fills the digest, HMAC and random
 * fields of `g_crypto_funcs` (milestone M8). Each entry point takes the table's
 * `crypto_digest_alg_t`, selects the ccdigest_info for that algorithm from the
 * from-scratch library, and runs the operation. An algorithm the table does not
 * name is rejected: size queries return (size_t)-1, operations do nothing,
 * HMAC verification returns false. Nothing here asserts on caller input.
 *
 * The exact field types come from <libkern/crypto/register_crypto.h> when the
 * kernel headers are on the include path. A host-only build (the tests) has no
 * libkern tree, so this header mirrors the declarations it needs; the mirror is
 * checked by assigning every entry point to the matching field typedef in
 * Tests/host/libcc_kext_dispatch/check.c.
 *
 * Entropy: this layer never gathers any. random_kmem_init() seeds its HMAC_DRBG
 * only from the kernel's already-seeded ccrng_get() singleton; with no entropy
 * available it leaves the context unseeded and random_generate() fails closed
 * (clears the output). A seeded-only DRBG is not a kernel CSPRNG until the
 * kernel has seeded it.
 */

#ifndef _CORECRYPTO_CRYPTODISPATCH_H_
#define _CORECRYPTO_CRYPTODISPATCH_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* First, so the headers below know whether XNU's own declarations are in force
 * (register_crypto.h defines some of the same types, guarded by its own name). */
#if defined(__has_include)
#if __has_include(<libkern/crypto/register_crypto.h>)
#include <libkern/crypto/register_crypto.h>
#define CCK_CRYPTODISPATCH_XNU_TYPES 1
#endif
#endif

#include <corecrypto/ccaes.h>
#include <corecrypto/ccchacha_compat.h>
#include <corecrypto/ccdes.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/ccgcm.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccmode_compat.h>
#include <corecrypto/ccpad_compat.h>
#include <corecrypto/ccrand.h>
#include <corecrypto/ccrsa.h>
#include <corecrypto/ccxts.h>

#ifndef CCK_CRYPTODISPATCH_XNU_TYPES
/* Host-only mirror of the relevant register_crypto.h / rand.h declarations. */
typedef enum crypto_digest_alg {
    CRYPTO_DIGEST_ALG_NONE,
    CRYPTO_DIGEST_ALG_MD5,
    CRYPTO_DIGEST_ALG_SHA1,
    CRYPTO_DIGEST_ALG_SHA256,
    CRYPTO_DIGEST_ALG_SHA384,
    CRYPTO_DIGEST_ALG_SHA512
} crypto_digest_alg_t;

typedef void *crypto_random_ctx_t;

#define CRYPTO_RANDOM_MAX_CTX_SIZE ((size_t)256)

typedef struct ccrng_state *(*ccrng_fn_t)(int *error);

typedef void (*crypto_random_generate_fn_t)(crypto_random_ctx_t ctx, void *random,
                                            size_t random_size);
typedef void (*crypto_random_uniform_fn_t)(crypto_random_ctx_t ctx, uint64_t bound,
                                           uint64_t *random);
typedef size_t (*crypto_random_kmem_ctx_size_fn_t)(void);
typedef void (*crypto_random_kmem_init_fn_t)(crypto_random_ctx_t ctx);

typedef size_t (*crypto_digest_ctx_size_fn_t)(crypto_digest_alg_t alg);
typedef void (*crypto_digest_init_fn_t)(crypto_digest_alg_t alg, void *ctx, size_t ctx_size);
typedef void (*crypto_digest_update_fn_t)(crypto_digest_alg_t alg, void *ctx, size_t ctx_size,
                                          const void *data, size_t data_size);
typedef void (*crypto_digest_final_fn_t)(crypto_digest_alg_t alg, void *ctx, size_t ctx_size,
                                         void *digest, size_t digest_size);
typedef void (*crypto_digest_fn_t)(crypto_digest_alg_t alg, const void *data, size_t data_size,
                                   void *digest, size_t digest_size);

typedef size_t (*crypto_hmac_ctx_size_fn_t)(crypto_digest_alg_t alg);
typedef void (*crypto_hmac_init_fn_t)(crypto_digest_alg_t alg, void *ctx, size_t ctx_size,
                                      const void *key, size_t key_size);
typedef void (*crypto_hmac_update_fn_t)(crypto_digest_alg_t alg, void *ctx, size_t ctx_size,
                                        const void *data, size_t data_size);
typedef void (*crypto_hmac_final_generate_fn_t)(crypto_digest_alg_t alg, void *ctx, size_t ctx_size,
                                                void *tag, size_t tag_size);
typedef bool (*crypto_hmac_final_verify_fn_t)(crypto_digest_alg_t alg, void *ctx, size_t ctx_size,
                                              const void *tag, size_t tag_size);
typedef void (*crypto_hmac_generate_fn_t)(crypto_digest_alg_t alg, const void *key, size_t key_size,
                                          const void *data, size_t data_size, void *tag,
                                          size_t tag_size);
typedef bool (*crypto_hmac_verify_fn_t)(crypto_digest_alg_t alg, const void *key, size_t key_size,
                                        const void *data, size_t data_size, const void *tag,
                                        size_t tag_size);

/*
 * The full table as XNU declares it (register_crypto.h): fifty-six pointers, no
 * field of any other kind. Written field for field with the same names and the
 * same shapes, so the one provider source compiles against either declaration;
 * the size assert fails the moment the two drift, and the shape is proved
 * against the real header by Tests/host/libcc_kext_registry.
 */
struct crypto_functions {
    void (*ccdigest_init_fn)(const struct ccdigest_info *, ccdigest_ctx_t);
    void (*ccdigest_update_fn)(const struct ccdigest_info *, ccdigest_ctx_t, unsigned long,
                               const void *);
    void (*ccdigest_final_fn)(const struct ccdigest_info *, ccdigest_ctx_t, void *);
    void (*ccdigest_fn)(const struct ccdigest_info *, unsigned long, const void *, void *);
    const struct ccdigest_info *ccmd5_di;
    const struct ccdigest_info *ccsha1_di;
    const struct ccdigest_info *ccsha256_di;
    const struct ccdigest_info *ccsha384_di;
    const struct ccdigest_info *ccsha512_di;

    void (*cchmac_init_fn)(const struct ccdigest_info *, cchmac_ctx_t, unsigned long, const void *);
    void (*cchmac_update_fn)(const struct ccdigest_info *, cchmac_ctx_t, unsigned long,
                             const void *);
    void (*cchmac_final_fn)(const struct ccdigest_info *, cchmac_ctx_t, unsigned char *);
    void (*cchmac_fn)(const struct ccdigest_info *, unsigned long, const void *, unsigned long,
                      const void *, unsigned char *);

    const struct ccmode_ecb *ccaes_ecb_encrypt;
    const struct ccmode_ecb *ccaes_ecb_decrypt;
    const struct ccmode_cbc *ccaes_cbc_encrypt;
    const struct ccmode_cbc *ccaes_cbc_decrypt;
    const struct ccmode_ctr *ccaes_ctr_crypt;
    const struct ccmode_xts *ccaes_xts_encrypt;
    const struct ccmode_xts *ccaes_xts_decrypt;
    const struct ccmode_gcm *ccaes_gcm_encrypt;
    const struct ccmode_gcm *ccaes_gcm_decrypt;

    int (*ccgcm_init_with_iv_fn)(const struct ccmode_gcm *, ccgcm_ctx *, size_t, const void *,
                                 const void *);
    int (*ccgcm_inc_iv_fn)(const struct ccmode_gcm *, ccgcm_ctx *, void *);

    const struct ccchacha20poly1305_fns *ccchacha20poly1305_fns;

    const struct ccmode_ecb *ccdes_ecb_encrypt;
    const struct ccmode_ecb *ccdes_ecb_decrypt;
    const struct ccmode_cbc *ccdes_cbc_encrypt;
    const struct ccmode_cbc *ccdes_cbc_decrypt;
    const struct ccmode_ecb *cctdes_ecb_encrypt;
    const struct ccmode_ecb *cctdes_ecb_decrypt;
    const struct ccmode_cbc *cctdes_cbc_encrypt;
    const struct ccmode_cbc *cctdes_cbc_decrypt;
    int (*ccdes_key_is_weak_fn)(void *, unsigned long);
    void (*ccdes_key_set_odd_parity_fn)(void *, unsigned long);
    size_t (*ccpad_cts3_encrypt_fn)(const struct ccmode_cbc *, cccbc_ctx *, cccbc_iv *, size_t,
                                    const void *, void *);
    size_t (*ccpad_cts3_decrypt_fn)(const struct ccmode_cbc *, cccbc_ctx *, cccbc_iv *, size_t,
                                    const void *, void *);

    ccrng_fn_t ccrng_fn;

    int (*ccrsa_make_pub_fn)(ccrsa_pub_ctx_t, size_t, const uint8_t *, size_t, const uint8_t *);
    int (*ccrsa_verify_pkcs1v15_fn)(ccrsa_pub_ctx_t, const uint8_t *, size_t, const uint8_t *,
                                    size_t, const uint8_t *, bool *);

    crypto_random_generate_fn_t random_generate_fn;
    crypto_random_uniform_fn_t random_uniform_fn;
    crypto_random_kmem_ctx_size_fn_t random_kmem_ctx_size_fn;
    crypto_random_kmem_init_fn_t random_kmem_init_fn;

    crypto_digest_ctx_size_fn_t digest_ctx_size_fn;
    crypto_digest_init_fn_t digest_init_fn;
    crypto_digest_update_fn_t digest_update_fn;
    crypto_digest_final_fn_t digest_final_fn;
    crypto_digest_fn_t digest_fn;

    crypto_hmac_ctx_size_fn_t hmac_ctx_size_fn;
    crypto_hmac_init_fn_t hmac_init_fn;
    crypto_hmac_update_fn_t hmac_update_fn;
    crypto_hmac_final_generate_fn_t hmac_final_generate_fn;
    crypto_hmac_final_verify_fn_t hmac_final_verify_fn;
    crypto_hmac_generate_fn_t hmac_generate_fn;
    crypto_hmac_verify_fn_t hmac_verify_fn;
};

typedef struct crypto_functions *crypto_functions_t;
#endif /* !CCK_CRYPTODISPATCH_XNU_TYPES */

/* The size query for a full HMAC context; no table field carries it, but the
 * library exposes it so callers can size a context without asking the digest. */
typedef size_t (*crypto_hmac_di_size_fn_t)(crypto_digest_alg_t alg);

/* Digest dispatch: g_crypto_funcs.digest_*_fn. */
/* Bytes the caller must supply for one digest context; 0 for an unknown alg. */
size_t crypto_digest_ctx_size(crypto_digest_alg_t alg);
/* Starts a digest; a ctx_size below crypto_digest_ctx_size() is a caller bug. */
void crypto_digest_init(crypto_digest_alg_t alg, void *ctx, size_t ctx_size);
void crypto_digest_update(crypto_digest_alg_t alg, void *ctx, size_t ctx_size, const void *data,
                          size_t data_size);
void crypto_digest_final(crypto_digest_alg_t alg, void *ctx, size_t ctx_size, void *digest,
                         size_t digest_size);
void crypto_digest(crypto_digest_alg_t alg, const void *data, size_t data_size, void *digest,
                   size_t digest_size);

/* HMAC dispatch: g_crypto_funcs.hmac_*_fn. */
/* Bytes for one HMAC context (inner and outer digest). */
size_t crypto_hmac_ctx_size(crypto_digest_alg_t alg);
/* Output size of the HMAC built on `alg`, in bytes. */
size_t crypto_hmac_di_size(crypto_digest_alg_t alg);
/* Starts an HMAC; ctx_size below crypto_hmac_ctx_size() is a caller bug. */
void crypto_hmac_init(crypto_digest_alg_t alg, void *ctx, size_t ctx_size, const void *key,
                      size_t key_size);
void crypto_hmac_update(crypto_digest_alg_t alg, void *ctx, size_t ctx_size, const void *data,
                        size_t data_size);
void crypto_hmac_final(crypto_digest_alg_t alg, void *ctx, size_t ctx_size, void *tag,
                       size_t tag_size);
bool crypto_hmac_final_verify(crypto_digest_alg_t alg, void *ctx, size_t ctx_size, const void *tag,
                              size_t tag_size);
void crypto_hmac_oneshot(crypto_digest_alg_t alg, const void *key, size_t key_size,
                         const void *data, size_t data_size, void *tag, size_t tag_size);
bool crypto_hmac_verify(crypto_digest_alg_t alg, const void *key, size_t key_size, const void *data,
                        size_t data_size, const void *tag, size_t tag_size);

/* Random dispatch: g_crypto_funcs.random_*_fn and ccrng_fn. */
/* Fills `random`; an unseeded PRNG zeroes the buffer instead of returning data. */
void random_generate(crypto_random_ctx_t ctx, void *random, size_t random_size);
/* Uniform value below `bound`, rejection-sampled so a factor is not exploitable. */
void random_uniform(crypto_random_ctx_t ctx, uint64_t bound, uint64_t *random);
/* Bytes needed by the kernel-memory PRNG state. */
size_t random_kmem_ctx_size(void);
/* Seeds the kernel-memory PRNG; without entropy random_generate fails closed. */
void random_kmem_init(crypto_random_ctx_t ctx);
struct ccrng_state *ccrng_get_fn(int *error);

#endif /* _CORECRYPTO_CRYPTODISPATCH_H_ */
