/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The ML-KEM-backed cckem infos. Every operation is a size-checked forward to
 * ccmlkem; the seed form FIPS 203 ships (d || z) is what the full context
 * stores, so `sk` here is the 64-byte decapsulation seed plus the expanded
 * key ccmlkem computes and keeps, and the pub form holds the encapsulation
 * key alone.
 */

#include <corecrypto/cc.h>
#include <corecrypto/cckem.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccrand.h>
#include <stddef.h>

/* The context in cckem.h is fixed-size, so it carries the largest parameter
 * set: ML-KEM-1024's encapsulation key, decapsulation key and ciphertext. */
#define KEM_PK_MAX 1568
#define KEM_SK_MAX 3168
#define KEM_CT_MAX 1568

struct cckem_info {
    enum ccmlkem_param param;
};

static const struct cckem_info kyber768_info = {CCMLKEM_768};
static const struct cckem_info kyber1024_info = {CCMLKEM_1024};

const struct cckem_info *cckem_kyber768_info(void)
{
    return &kyber768_info;
}

const struct cckem_info *cckem_kyber1024_info(void)
{
    return &kyber1024_info;
}

static enum ccmlkem_param param_of(const struct cckem_info *info)
{
    return info->param;
}

size_t cckem_sizeof_full_ctx(const struct cckem_info *info)
{
    (void)info;

    return sizeof(struct cckem_full_ctx);
}

size_t cckem_sizeof_pub_ctx(const struct cckem_info *info)
{
    (void)info;

    return sizeof(struct cckem_pub_ctx);
}

void cckem_full_ctx_init(cckem_full_ctx_t ctx, const struct cckem_info *info)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->info = info;
}

void cckem_pub_ctx_init(cckem_pub_ctx_t ctx, const struct cckem_info *info)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->info = info;
}

int cckem_generate_key(cckem_full_ctx_t ctx, struct ccrng_state *rng)
{
    uint8_t d[CCMLKEM_SEED_NBYTES];
    uint8_t z[CCMLKEM_SEED_NBYTES];
    int rc;

    if (ctx == NULL || rng == NULL || ccrng_generate(rng, sizeof d, d) != 0 ||
        ccrng_generate(rng, sizeof z, z) != 0) {
        return -1;
    }
    rc = cckem_generate_key_with_seed(ctx, d, z);
    cc_clear(sizeof d, d);
    cc_clear(sizeof z, z);

    return rc;
}

int cckem_generate_key_with_seed(cckem_full_ctx_t ctx, const uint8_t d[CCMLKEM_SEED_NBYTES],
                                 const uint8_t z[CCMLKEM_SEED_NBYTES])
{
    if (ctx == NULL || d == NULL || z == NULL) {
        return -1;
    }

    return ccmlkem_keygen(param_of(ctx->info), d, z, ctx->pk, ctx->sk);
}

int cckem_encapsulate(const cckem_pub_ctx_t ctx, uint8_t *ek, uint8_t *k, struct ccrng_state *rng)
{
    uint8_t m[CCMLKEM_MSG_NBYTES];
    int rc;

    if (ctx == NULL || rng == NULL || ccrng_generate(rng, sizeof m, m) != 0) {
        return -1;
    }
    rc = cckem_encapsulate_with_randomness(ctx, ek, k, m);
    cc_clear(sizeof m, m);

    return rc;
}

int cckem_encapsulate_with_randomness(const cckem_pub_ctx_t ctx, uint8_t *ek, uint8_t *k,
                                      const uint8_t m[CCMLKEM_MSG_NBYTES])
{
    if (ctx == NULL || ek == NULL || k == NULL || m == NULL) {
        return -1;
    }

    return ccmlkem_encaps(param_of(ctx->info), ctx->pk, m, ek, k);
}

int cckem_decapsulate(const cckem_full_ctx_t ctx, const uint8_t *ek, uint8_t *k)
{
    if (ctx == NULL || ek == NULL || k == NULL) {
        return -1;
    }

    return ccmlkem_decaps(param_of(ctx->info), ctx->sk, ek, k);
}

size_t cckem_encapsulated_key_nbytes_info(const struct cckem_info *info)
{
    return ccmlkem_ct_nbytes(param_of(info));
}

size_t cckem_shared_key_nbytes_info(const struct cckem_info *info)
{
    (void)info;

    return CCMLKEM_SS_NBYTES;
}

size_t cckem_pubkey_nbytes_info(const struct cckem_info *info)
{
    return ccmlkem_pk_nbytes(param_of(info));
}

size_t cckem_privkey_nbytes_info(const struct cckem_info *info)
{
    return ccmlkem_sk_nbytes(param_of(info));
}

size_t cckem_seed_nbytes_info(const struct cckem_info *info)
{
    (void)info;

    return 2 * CCMLKEM_SEED_NBYTES;
}

size_t cckem_encapsulated_key_nbytes_ctx(const cckem_pub_ctx_t ctx)
{
    return cckem_encapsulated_key_nbytes_info(ctx->info);
}

size_t cckem_shared_key_nbytes_ctx(const cckem_pub_ctx_t ctx)
{
    return cckem_shared_key_nbytes_info(ctx->info);
}

size_t cckem_pubkey_nbytes_ctx(const cckem_pub_ctx_t ctx)
{
    return cckem_pubkey_nbytes_info(ctx->info);
}

size_t cckem_privkey_nbytes_ctx(const cckem_full_ctx_t ctx)
{
    return cckem_privkey_nbytes_info(ctx->info);
}

size_t cckem_seed_nbytes_ctx(const cckem_full_ctx_t ctx)
{
    return cckem_seed_nbytes_info(ctx->info);
}
