/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Keccak-f[1600] and the byte-level sponge, written from FIPS 202 sections 3
 * and 4. The permutation is the straight 24-round loop over the five steps;
 * the sponge treats the 25 lanes as 200 little-endian bytes, which is how
 * FIPS 202 defines absorbing and squeezing.
 */

#include <corecrypto/ccmem.h>
#include <corecrypto/ccsha3.h>

#include "keccak_priv.h"

/*
 * `src/arch/arm64/sha3_armv8.c` holds Keccak-f[1600] on the ARMv8.2 SHA-3
 * instructions. Its unit is non-empty wherever it can assemble, so a build for
 * an architecture without the feature links the portable permutation from
 * keccak.c alone. Selection is per call: it needs the CPU probe, which reads
 * no ID register on a host that would trap.
 */
#if defined(__aarch64__)
#include "../cpu/cc_cpu.h"
void cckeccak_f1600_armv82(uint64_t state[25]);
size_t cckeccak_absorb_armv82(uint64_t state[25], size_t rate, const unsigned char *data,
                              size_t nblocks);
#endif

#define ROTL64(x, n) (((x) << (n)) | ((x) >> (64 - (n))))

static uint64_t rotl64(uint64_t x, unsigned int n)
{
    return ROTL64(x, n);
}

/* Iota round constants, FIPS 202 section 3.2.5 (rc via LFSR). */
static const uint64_t iota_rc[24] = {
    0x0000000000000001ull, 0x0000000000008082ull, 0x800000000000808aull, 0x8000000080008000ull,
    0x000000000000808bull, 0x0000000080000001ull, 0x8000000080008081ull, 0x8000000000008009ull,
    0x000000000000008aull, 0x0000000000000088ull, 0x0000000080008009ull, 0x000000008000000aull,
    0x000000008000808bull, 0x800000000000008bull, 0x8000000000008089ull, 0x8000000000008003ull,
    0x8000000000008002ull, 0x8000000000000080ull, 0x000000000000800aull, 0x800000008000000aull,
    0x8000000080008081ull, 0x8000000000008080ull, 0x0000000080000001ull, 0x8000000080008008ull,
};

/* Rho rotation amounts and the Pi walk, in the order of the 24 moving lanes. */
static const unsigned int rho_offset[24] = {
    1, 3, 6, 10, 15, 21, 28, 36, 45, 55, 2, 14, 27, 41, 56, 8, 25, 43, 62, 18, 39, 61, 20, 44,
};

static const unsigned int pi_lane[24] = {
    10, 7, 11, 17, 18, 3, 5, 16, 8, 21, 24, 4, 15, 23, 19, 13, 12, 2, 20, 14, 22, 9, 6, 1,
};

void cckeccak_f1600(uint64_t state[25])
{
    for (unsigned int round = 0; round < 24; round++) {
        uint64_t c[5], d, t;

        /* Theta: column parities, then mix each column with its neighbours. */
        for (unsigned int x = 0; x < 5; x++) {
            c[x] = state[x] ^ state[x + 5] ^ state[x + 10] ^ state[x + 15] ^ state[x + 20];
        }
        for (unsigned int x = 0; x < 5; x++) {
            d = c[(x + 4) % 5] ^ rotl64(c[(x + 1) % 5], 1);
            for (unsigned int y = 0; y < 25; y += 5) {
                state[y + x] ^= d;
            }
        }

        /* Rho and Pi together: the lane at pi_lane[i] takes the rotated
         * value carried in `t`, which started as lane 1. */
        t = state[1];
        for (unsigned int i = 0; i < 24; i++) {
            unsigned int lane = pi_lane[i];
            uint64_t next = state[lane];

            state[lane] = rotl64(t, rho_offset[i]);
            t = next;
        }

        /* Chi: the only non-linear step, applied per row. */
        for (unsigned int y = 0; y < 25; y += 5) {
            for (unsigned int x = 0; x < 5; x++) {
                c[x] = state[y + x];
            }
            for (unsigned int x = 0; x < 5; x++) {
                state[y + x] = c[x] ^ (~c[(x + 1) % 5] & c[(x + 2) % 5]);
            }
        }

        /* Iota: break the round symmetry. */
        state[0] ^= iota_rc[round];
    }
}

/* Byte i of the state, little-endian within each lane (FIPS 202 section 3.1.2). */
static void xor_byte(uint64_t state[25], size_t i, unsigned char value)
{
    state[i >> 3] ^= (uint64_t)value << (8u * (unsigned int)(i & 7u));
}

static unsigned char get_byte(const uint64_t state[25], size_t i)
{
    return (unsigned char)(state[i >> 3] >> (8u * (unsigned int)(i & 7u)));
}

void cckeccak_init(struct ccsha3_ctx *ctx, size_t rate, unsigned char domain)
{
    memset(ctx->state, 0, sizeof(ctx->state));
    ctx->rate = rate;
    ctx->index = 0;
    ctx->domain = domain;
}

static uint64_t load64(const unsigned char *p)
{
    return (uint64_t)p[0] | ((uint64_t)p[1] << 8) | ((uint64_t)p[2] << 16) |
           ((uint64_t)p[3] << 24) | ((uint64_t)p[4] << 32) | ((uint64_t)p[5] << 40) |
           ((uint64_t)p[6] << 48) | ((uint64_t)p[7] << 56);
}

void cckeccak_xor_in(uint64_t state[25], const unsigned char *data, size_t len)
{
    size_t i = 0;

    for (; i + 8 <= len; i += 8) {
        state[i >> 3] ^= load64(data + i);
    }
    for (; i < len; i++) {
        xor_byte(state, i, data[i]);
    }
}

void cckeccak_permute(uint64_t state[25])
{
#if defined(__aarch64__)
    if (cc_cpu_has(CC_CPU_ARM_SHA3)) {
        cckeccak_f1600_armv82(state);
        return;
    }
#endif
    cckeccak_f1600(state);
}

void cckeccak_absorb_blocks(uint64_t state[25], size_t rate, const unsigned char *data,
                            size_t nblocks)
{
#if defined(__aarch64__)
    if (cc_cpu_has(CC_CPU_ARM_SHA3)) {
        const size_t done = cckeccak_absorb_armv82(state, rate, data, nblocks);

        data += done * rate;
        nblocks -= done;
    }
#endif
    while (nblocks != 0) {
        cckeccak_xor_in(state, data, rate);
        cckeccak_permute(state);
        data += rate;
        nblocks--;
    }
}

void cckeccak_absorb(struct ccsha3_ctx *ctx, size_t len, const void *data)
{
    const unsigned char *p = (const unsigned char *)data;

    if (ctx->index != 0) {
        size_t take = ctx->rate - ctx->index;

        if (take > len) {
            take = len;
        }
        memcpy(ctx->buf + ctx->index, p, take);
        ctx->index += take;
        p += take;
        len -= take;
        if (ctx->index < ctx->rate) {
            return;
        }
        cckeccak_absorb_blocks(ctx->state, ctx->rate, ctx->buf, 1);
        ctx->index = 0;
    }
    if (len >= ctx->rate) {
        const size_t nblocks = len / ctx->rate;

        cckeccak_absorb_blocks(ctx->state, ctx->rate, p, nblocks);
        p += nblocks * ctx->rate;
        len -= nblocks * ctx->rate;
    }
    if (len != 0) {
        memcpy(ctx->buf, p, len);
        ctx->index = len;
    }
}

void cckeccak_pad(struct ccsha3_ctx *ctx)
{
    cckeccak_xor_in(ctx->state, ctx->buf, ctx->index);
    cc_clear(ctx->index, ctx->buf);
    xor_byte(ctx->state, ctx->index, ctx->domain);
    xor_byte(ctx->state, ctx->rate - 1, 0x80);
    cckeccak_permute(ctx->state);
    /* The state now holds the first block of output. */
    ctx->index = 0;
}

void cckeccak_squeeze(struct ccsha3_ctx *ctx, size_t outlen, unsigned char *out)
{
    while (outlen != 0) {
        size_t take;

        if (ctx->index == ctx->rate) {
            cckeccak_permute(ctx->state);
            ctx->index = 0;
        }
        take = ctx->rate - ctx->index;
        if (take > outlen) {
            take = outlen;
        }
        {
            size_t i = 0;

            for (; i < take && ((ctx->index + i) & 7u) != 0; i++) {
                out[i] = get_byte(ctx->state, ctx->index + i);
            }
            for (; i + 8 <= take; i += 8) {
                const uint64_t lane = ctx->state[(ctx->index + i) >> 3];

                out[i] = (unsigned char)lane;
                out[i + 1] = (unsigned char)(lane >> 8);
                out[i + 2] = (unsigned char)(lane >> 16);
                out[i + 3] = (unsigned char)(lane >> 24);
                out[i + 4] = (unsigned char)(lane >> 32);
                out[i + 5] = (unsigned char)(lane >> 40);
                out[i + 6] = (unsigned char)(lane >> 48);
                out[i + 7] = (unsigned char)(lane >> 56);
            }
            for (; i < take; i++) {
                out[i] = get_byte(ctx->state, ctx->index + i);
            }
        }
        ctx->index += take;
        out += take;
        outlen -= take;
    }
}
