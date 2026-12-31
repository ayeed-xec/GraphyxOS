/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SHA3-224/256/384/512 (FIPS 202 section 6.1) and SHAKE128/256 (section 6.2)
 * over the sponge in keccak.c. Each description carries the rate and the
 * domain byte that `struct ccdigest_info` has no room for.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccasn1.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha3.h>

#include "keccak_priv.h"

/*
 * The descriptors below are also usable through the generic `ccdigest_*`
 * engine (and therefore through `cchmac`, which drives it): compress() absorbs
 * whole rate-sized blocks into the sponge, and final() applies FIPS 202's
 * padding to the engine's tail. Both are rate-specific because `compress`
 * receives no descriptor.
 */

/* The sponge starts empty, so the IV is all zeros; it may not be NULL, because
 * `ccdigest_init` copies `state_size` bytes out of it. */
static const unsigned char sha3_initial_state[CCSHA3_STATE_BYTES];

static void sha3_absorb(ccdigest_state_t state, size_t nblocks, const void *data, size_t rate)
{
    uint64_t *st = (uint64_t *)(void *)state->state;
    const unsigned char *p = (const unsigned char *)data;

    cckeccak_absorb_blocks(st, rate, p, nblocks);
}

static void sha3_224_compress(ccdigest_state_t state, size_t nblocks, const void *data)
{
    sha3_absorb(state, nblocks, data, 144);
}

static void sha3_256_compress(ccdigest_state_t state, size_t nblocks, const void *data)
{
    sha3_absorb(state, nblocks, data, 136);
}

static void sha3_384_compress(ccdigest_state_t state, size_t nblocks, const void *data)
{
    sha3_absorb(state, nblocks, data, 104);
}

static void sha3_512_compress(ccdigest_state_t state, size_t nblocks, const void *data)
{
    sha3_absorb(state, nblocks, data, 72);
}

/* `di` is the first member of its ccsha3_info, so this recovers the rate and
 * the domain byte the generic engine cannot pass to compress(). */
static void sha3_final_generic(const struct ccdigest_info *di, ccdigest_ctx_t ctx,
                               unsigned char *digest)
{
    const struct ccsha3_info *info = (const struct ccsha3_info *)(const void *)di;
    uint64_t *st = (uint64_t *)(void *)ccdigest_state(di, ctx)->state;
    const unsigned char *tail = ccdigest_data(di, ctx);
    size_t used = ccdigest_num(di, ctx);

    /* pad10*1 with the domain byte: when the message ends one byte short of the
     * rate the two land in the same byte, which is 0x86 for SHA-3. */
    cckeccak_xor_in(st, tail, used);
    st[used >> 3] ^= (uint64_t)info->domain << (8u * (unsigned int)(used & 7u));
    st[(info->rate - 1) >> 3] ^= (uint64_t)0x80 << (8u * (unsigned int)((info->rate - 1) & 7u));
    cckeccak_permute(st);

    for (size_t i = 0; i < di->output_size; i++) {
        digest[i] = (unsigned char)(st[i >> 3] >> (8u * (unsigned int)(i & 7u)));
    }
}

static const struct ccsha3_info sha3_224_info = {
    .di =
        {
            .output_size = 28,
            .state_size = CCSHA3_STATE_BYTES,
            .block_size = 144,
            .oid_size = CCASN1_OID_SHA3_224_LEN,
            .oid = (const unsigned char *)CCASN1_OID_SHA3_224,
            .compress = sha3_224_compress,
            .final = sha3_final_generic,
            .initial_state = sha3_initial_state,
        },
    .rate = 144,
    .domain = CCSHA3_DOMAIN_SHA3,
};

static const struct ccsha3_info sha3_256_info = {
    .di =
        {
            .output_size = 32,
            .state_size = CCSHA3_STATE_BYTES,
            .block_size = 136,
            .oid_size = CCASN1_OID_SHA3_256_LEN,
            .oid = (const unsigned char *)CCASN1_OID_SHA3_256,
            .compress = sha3_256_compress,
            .final = sha3_final_generic,
            .initial_state = sha3_initial_state,
        },
    .rate = 136,
    .domain = CCSHA3_DOMAIN_SHA3,
};

static const struct ccsha3_info sha3_384_info = {
    .di =
        {
            .output_size = 48,
            .state_size = CCSHA3_STATE_BYTES,
            .block_size = 104,
            .oid_size = CCASN1_OID_SHA3_384_LEN,
            .oid = (const unsigned char *)CCASN1_OID_SHA3_384,
            .compress = sha3_384_compress,
            .final = sha3_final_generic,
            .initial_state = sha3_initial_state,
        },
    .rate = 104,
    .domain = CCSHA3_DOMAIN_SHA3,
};

static const struct ccsha3_info sha3_512_info = {
    .di =
        {
            .output_size = 64,
            .state_size = CCSHA3_STATE_BYTES,
            .block_size = 72,
            .oid_size = CCASN1_OID_SHA3_512_LEN,
            .oid = (const unsigned char *)CCASN1_OID_SHA3_512,
            .compress = sha3_512_compress,
            .final = sha3_final_generic,
            .initial_state = sha3_initial_state,
        },
    .rate = 72,
    .domain = CCSHA3_DOMAIN_SHA3,
};

const struct ccdigest_info *ccsha3_224_di(void)
{
    return &sha3_224_info.di;
}

const struct ccdigest_info *ccsha3_256_di(void)
{
    return &sha3_256_info.di;
}

const struct ccdigest_info *ccsha3_384_di(void)
{
    return &sha3_384_info.di;
}

const struct ccdigest_info *ccsha3_512_di(void)
{
    return &sha3_512_info.di;
}

/* `di` is the first member of its ccsha3_info, so this recovers the rest. */
static const struct ccsha3_info *info_of(const struct ccdigest_info *di)
{
    return (const struct ccsha3_info *)di;
}

void ccsha3_init(const struct ccdigest_info *di, struct ccsha3_ctx *ctx)
{
    const struct ccsha3_info *info = info_of(di);

    cckeccak_init(ctx, info->rate, info->domain);
}

void ccsha3_update(const struct ccdigest_info *di, struct ccsha3_ctx *ctx, size_t len,
                   const void *data)
{
    (void)di;
    cckeccak_absorb(ctx, len, data);
}

void ccsha3_final(const struct ccdigest_info *di, struct ccsha3_ctx *ctx, unsigned char *digest)
{
    cckeccak_pad(ctx);
    cckeccak_squeeze(ctx, di->output_size, digest);
    cc_clear(sizeof(*ctx), ctx);
}

void ccsha3_digest(const struct ccdigest_info *di, size_t len, const void *data,
                   unsigned char *digest)
{
    struct ccsha3_ctx ctx;

    ccsha3_init(di, &ctx);
    cckeccak_absorb(&ctx, len, data);
    ccsha3_final(di, &ctx, digest);
}

void ccshake128_init(struct ccsha3_ctx *ctx)
{
    cckeccak_init(ctx, 168, CCSHA3_DOMAIN_SHAKE);
}

void ccshake256_init(struct ccsha3_ctx *ctx)
{
    cckeccak_init(ctx, 136, CCSHA3_DOMAIN_SHAKE);
}

void ccshake_update(struct ccsha3_ctx *ctx, size_t len, const void *data)
{
    cckeccak_absorb(ctx, len, data);
}

void ccshake_final(struct ccsha3_ctx *ctx)
{
    cckeccak_pad(ctx);
}

void ccshake_squeeze(struct ccsha3_ctx *ctx, size_t outlen, unsigned char *out)
{
    cckeccak_squeeze(ctx, outlen, out);
}

/* One-shot XOF: absorbs `in`, then pours outlen bytes and clears the state. */
static void shake_one_shot(struct ccsha3_ctx *ctx, size_t outlen, unsigned char *out, size_t inlen,
                           const void *in)
{
    cckeccak_absorb(ctx, inlen, in);
    cckeccak_pad(ctx);
    cckeccak_squeeze(ctx, outlen, out);
    cc_clear(sizeof(*ctx), ctx);
}

void ccshake128(size_t outlen, unsigned char *out, size_t inlen, const void *in)
{
    struct ccsha3_ctx ctx;

    ccshake128_init(&ctx);
    shake_one_shot(&ctx, outlen, out, inlen, in);
}

void ccshake256(size_t outlen, unsigned char *out, size_t inlen, const void *in)
{
    struct ccsha3_ctx ctx;

    ccshake256_init(&ctx);
    shake_one_shot(&ctx, outlen, out, inlen, in);
}
