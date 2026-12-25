/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * HMAC_DRBG as NIST SP 800-90A Rev 1 section 10.1.2 defines it, with the
 * SHA-1/SHA-2 digests of <corecrypto/ccsha.h>.
 *
 * The caller owns the state (declare `struct ccdrbg_state`; nothing is
 * allocated here) and the entropy source: `ccdrbg_init()` and
 * `ccdrbg_reseed()` are handed entropy the kernel has already gathered. This
 * code never touches a hardware RNG. A state is single-threaded; the caller
 * serialises use of one instance.
 *
 * Every call that can fail returns a CCDRBG_STATUS_* value; 0 is success.
 */

#ifndef _CORECRYPTO_CCDRBG_H_
#define _CORECRYPTO_CCDRBG_H_

#include <corecrypto/ccdigest.h>

/* Success. */
#define CCDRBG_STATUS_OK 0
/* A bad argument: a NULL pointer, a short entropy input, a state not set up. */
#define CCDRBG_STATUS_ERR_PARAM (-1)
/* The hash rejected the request: it exceeds the per-request limit. */
#define CCDRBG_STATUS_ERR_REQUEST (-2)
/* Too many requests since the last reseed; reseed before generating again. */
#define CCDRBG_STATUS_NEED_RESEED (-3)
/* The underlying digest failed (cannot happen with the digests provided). */
#define CCDRBG_STATUS_ERR_DIGEST (-4)

/*
 * SP 800-90A Rev 1 table 2 for HMAC_DRBG: max_number_of_bits_per_request is
 * 2^19, and max_reseed_interval is 2^48.
 */
#define CCDRBG_MAX_REQUEST_BYTES ((size_t)65536)
#define CCDRBG_MAX_RESEED_INTERVAL ((uint64_t)1 << 48)

struct ccdrbg_nisthmac_custom;

/*
 * Names the digest and the least entropy input it accepts. The security
 * strength of HMAC_DRBG is bounded by the digest, so an entropy input shorter
 * than one digest output is refused.
 *
 * `size` is what a caller needs for its state buffer: `osfmk/prng/prng_random.c`
 * declares `uint8_t drbg_state[264]` and asserts `info.size <=` that, which is
 * why the factory fills it rather than leaving the caller to guess.
 */
struct ccdrbg_info {
    size_t size;
    const struct ccdigest_info *di;
    const struct ccdrbg_nisthmac_custom *custom;
};

/*
 * What `ccdrbg_factory_nisthmac()` is configured with: the digest to run
 * HMAC_DRBG over. `strictFIPS` keeps the NIST reseed interval mandatory
 * (`CCDRBG_STATUS_NEED_RESEED`); the kernel sets it to 0, so its DRBG never
 * asks to be reseeded and a failure is a panic rather than a reseed.
 */
struct ccdrbg_nisthmac_custom {
    const struct ccdigest_info *di;
    int strictFIPS;
};

/* Fills `info` from `custom`, including the state size the caller must provide. */
void ccdrbg_factory_nisthmac(struct ccdrbg_info *info, const struct ccdrbg_nisthmac_custom *custom);

/*
 * The whole DRBG state: Key and V are one digest output each. The caller
 * declares one and passes it to every call; it is about 150 bytes at most.
 */
struct ccdrbg_state {
    const struct ccdigest_info *di;
    uint64_t reseed_counter;
    uint64_t magic;
    unsigned char key[CCK_MAX_DIGEST_OUTPUT];
    unsigned char v[CCK_MAX_DIGEST_OUTPUT];
};

/* Fills `info` for `di` (ccsha1_di(), ccsha256_di(), ccsha384_di(), ccsha512_di()). */
void ccdrbg_init_info(struct ccdrbg_info *info, const struct ccdigest_info *di);

/*
 * HMAC_DRBG_Instantiate_algorithm(): entropy_input || nonce ||
 * personalization_string is the seed material. The nonce and personalization
 * string may be omitted by passing a length of 0 and a NULL pointer.
 */
int ccdrbg_init(const struct ccdrbg_info *info, struct ccdrbg_state *state, size_t entropy_len,
                const void *entropy, size_t nonce_len, const void *nonce, size_t ps_len,
                const void *personalization);

/*
 * HMAC_DRBG_Generate_algorithm(). `additional_len`/`additional` are the
 * optional additional input (NULL when absent). At most
 * CCDRBG_MAX_REQUEST_BYTES bytes may be asked for in one call.
 */
int ccdrbg_generate(const struct ccdrbg_info *info, struct ccdrbg_state *state, size_t out_len,
                    void *out, size_t additional_len, const void *additional);

/* HMAC_DRBG_Reseed_algorithm(); resets the reseed counter to 1. */
int ccdrbg_reseed(const struct ccdrbg_info *info, struct ccdrbg_state *state, size_t entropy_len,
                  const void *entropy, size_t additional_len, const void *additional);

/* Wipes the state, including Key and V. Safe on an already wiped state. */
void ccdrbg_uninstantiate(struct ccdrbg_state *state);

#endif /* _CORECRYPTO_CCDRBG_H_ */
