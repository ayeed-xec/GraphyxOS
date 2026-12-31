/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The two KDFs built on a digest: SP 800-108 counter mode over HMAC, and the
 * ANSI X9.63 concatenation. Both are "hash a counter with some context until
 * the output is full", so both share the block loop below and differ only in
 * what goes into the hash.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccansikdf.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccnistkdf.h>

/* The largest output a 32-bit counter can number, in bytes. */
#define SP800_108_MAX_BYTES ((uint64_t)0xffffffffu * 64u)

static void be32(unsigned char out[4], uint32_t value)
{
    out[0] = (unsigned char)(value >> 24);
    out[1] = (unsigned char)(value >> 16);
    out[2] = (unsigned char)(value >> 8);
    out[3] = (unsigned char)value;
}

int ccansikdf_x963(const struct ccdigest_info *di, size_t z_nbytes, const void *z,
                   size_t shared_info_nbytes, const void *shared_info, size_t key_nbytes, void *key)
{
    unsigned char *out = (unsigned char *)key;
    unsigned char counter[4];
    unsigned char block[CCK_MAX_DIGEST_OUTPUT];
    size_t filled = 0;
    uint32_t index = 1;

    if (di == NULL || (z == NULL && z_nbytes != 0) || (key == NULL && key_nbytes != 0) ||
        (shared_info == NULL && shared_info_nbytes != 0) ||
        (uint64_t)key_nbytes > (uint64_t)0xffffffffu * di->output_size) {
        return -1;
    }
    while (filled < key_nbytes) {
        ccdigest_di_decl(di, ctx);
        size_t take = key_nbytes - filled;

        be32(counter, index++);
        ccdigest_init(di, ctx);
        ccdigest_update(di, ctx, z_nbytes, z);
        ccdigest_update(di, ctx, sizeof(counter), counter);
        if (shared_info_nbytes != 0) {
            ccdigest_update(di, ctx, shared_info_nbytes, shared_info);
        }
        ccdigest_final(di, ctx, block);
        if (take > di->output_size) {
            take = di->output_size;
        }
        memcpy(out + filled, block, take);
        filled += take;
        cc_clear(sizeof(block), block);
    }
    return 0;
}

int ccnistkdf_ctr_hmac(const struct ccdigest_info *hmac_di, size_t prf_key_nbytes,
                       const void *prf_key, size_t label_nbytes, const void *label,
                       size_t context_nbytes, const void *context, size_t key_nbytes, void *key)
{
    unsigned char *out = (unsigned char *)key;
    unsigned char header[4];
    unsigned char trailer[4];
    unsigned char block[CCK_MAX_DIGEST_OUTPUT];
    size_t filled = 0;
    uint32_t index = 1;

    if (key_nbytes == 0) {
        return 0;
    }
    if ((uint64_t)key_nbytes > SP800_108_MAX_BYTES) {
        return -1;
    }
    /* L is the output length in bits: a size_t that would overflow the field
     * is rejected rather than truncated. */
    if (key_nbytes > (SIZE_MAX / 8)) {
        return -1;
    }
    be32(trailer, (uint32_t)(key_nbytes * 8));

    while (filled < key_nbytes) {
        cchmac_ctx_decl(hmac_di->state_size, hmac_di->block_size, hctx);
        size_t take = key_nbytes - filled;

        be32(header, index++);
        cchmac_init(hmac_di, hctx, prf_key_nbytes, prf_key);
        cchmac_update(hmac_di, hctx, sizeof(header), header);
        if (label_nbytes != 0) {
            cchmac_update(hmac_di, hctx, label_nbytes, label);
        }
        {
            static const unsigned char separator = 0x00;

            cchmac_update(hmac_di, hctx, 1, &separator);
        }
        if (context_nbytes != 0) {
            cchmac_update(hmac_di, hctx, context_nbytes, context);
        }
        cchmac_update(hmac_di, hctx, sizeof(trailer), trailer);
        cchmac_final(hmac_di, hctx, block);
        if (take > hmac_di->output_size) {
            take = hmac_di->output_size;
        }
        memcpy(out + filled, block, take);
        filled += take;
        cc_clear(sizeof(block), block);
    }
    return 0;
}
