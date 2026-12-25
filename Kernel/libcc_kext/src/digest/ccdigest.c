/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The buffering engine every digest in <corecrypto/ccsha.h> shares: it keeps a
 * partial block and a bit count in the caller's context and hands whole blocks
 * to `di->compress`.
 *
 * The context's shape is the contract's, not this file's: `ccdigest_nbits()`,
 * `ccdigest_state()`, `ccdigest_data()` and `ccdigest_num()` name the offsets
 * `Kernel/xnu/EXTERNAL_HEADERS/corecrypto/ccdigest.h` gives them, because the
 * caller sized the block with that header's macros.
 */

#include <corecrypto/ccdigest.h>
#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha.h>

#include "pad.h"

void ccdigest_init(const struct ccdigest_info *di, ccdigest_ctx_t ctx)
{
    cc_clear(ccdigest_di_size(di), ctx);
    memcpy(ccdigest_state(di, ctx), di->initial_state, di->state_size);
}

void cck_digest_pad(const struct ccdigest_info *di, ccdigest_ctx_t ctx, size_t len_bytes, int le)
{
    static const unsigned char pad[CCK_MAX_BLOCK] = {0x80};
    size_t used = ccdigest_num(di, ctx);
    size_t padlen = (used < di->block_size - len_bytes) ? di->block_size - len_bytes - used
                                                        : 2 * di->block_size - len_bytes - used;
    unsigned char bits[16] = {0};
    uint64_t nbits = ccdigest_nbits(di, ctx);

    for (size_t i = 0; i < 8; i++) {
        if (le) {
            bits[len_bytes - 8 + i] = (unsigned char)(nbits >> (8 * i));
        }
        else {
            bits[len_bytes - 1 - i] = (unsigned char)(nbits >> (8 * i));
        }
    }
    ccdigest_update(di, ctx, padlen, pad);
    ccdigest_update(di, ctx, len_bytes, bits);
}

void ccdigest_update(const struct ccdigest_info *di, ccdigest_ctx_t ctx, size_t len,
                     const void *data)
{
    const unsigned char *p = (const unsigned char *)data;
    unsigned char *buf = (unsigned char *)ccdigest_data(di, ctx);
    unsigned int index = ccdigest_num(di, ctx);

    ccdigest_nbits(di, ctx) += (uint64_t)len * 8;
    if (index != 0) {
        size_t take = di->block_size - index;

        if (take > len) {
            take = len;
        }
        memcpy(buf + index, p, take);
        index += (unsigned int)take;
        p += take;
        len -= take;
        if (index < di->block_size) {
            ccdigest_num(di, ctx) = index;
            return;
        }
        di->compress(ccdigest_state(di, ctx), 1, buf);
        index = 0;
    }
    if (len >= di->block_size) {
        size_t blocks = len / di->block_size;

        di->compress(ccdigest_state(di, ctx), blocks, p);
        p += blocks * di->block_size;
        len -= blocks * di->block_size;
    }
    if (len != 0) {
        memcpy(buf, p, len);
        index = (unsigned int)len;
    }
    ccdigest_num(di, ctx) = index;
}

void ccdigest(const struct ccdigest_info *di, size_t len, const void *data, void *digest)
{
    ccdigest_di_decl(di, ctx);

    ccdigest_init(di, ctx);
    ccdigest_update(di, ctx, len, data);
    ccdigest_final(di, ctx, (unsigned char *)digest);
    ccdigest_di_clear(di, ctx);
}

void ccdigest_u8(const struct ccdigest_info *di, ccdigest_ctx_t ctx, uint8_t n)
{
    ccdigest_update(di, ctx, 1, &n);
}

void ccdigest_u16(const struct ccdigest_info *di, ccdigest_ctx_t ctx, uint16_t n)
{
    unsigned char be[2] = {(unsigned char)(n >> 8), (unsigned char)n};

    ccdigest_update(di, ctx, sizeof(be), be);
}

void ccdigest_u32(const struct ccdigest_info *di, ccdigest_ctx_t ctx, uint32_t n)
{
    unsigned char be[4] = {
        (unsigned char)(n >> 24),
        (unsigned char)(n >> 16),
        (unsigned char)(n >> 8),
        (unsigned char)n,
    };

    ccdigest_update(di, ctx, sizeof(be), be);
}

void ccdigest_u64(const struct ccdigest_info *di, ccdigest_ctx_t ctx, uint64_t n)
{
    unsigned char be[8];

    for (int i = 0; i < 8; i++) {
        be[i] = (unsigned char)(n >> (56 - 8 * i));
    }
    ccdigest_update(di, ctx, sizeof(be), be);
}

void ccdigest_ccn(const struct ccdigest_info *di, ccdigest_ctx_t ctx, size_t nbytes,
                  const void *number)
{
    ccdigest_update(di, ctx, nbytes, number);
}

void ccdigest_parallel(const struct ccdigest_info *di, size_t data_nbytes, const void *data1,
                       void *digest1, const void *data2, void *digest2)
{
    ccdigest(di, data_nbytes, data1, (unsigned char *)digest1);
    ccdigest(di, data_nbytes, data2, (unsigned char *)digest2);
}
