/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * GHASH on the ARMv8 Crypto Extensions' 64-bit polynomial multiply (`pmull`).
 *
 * The specification's bit order is MSB-first within each byte; the polynomial
 * multiply works on the integer bit order, so every 128-bit block is reversed
 * bit for bit on the way in and on the way out, exactly as the x86 path in
 * ghash.c does. The reduction polynomial is x^128 + x^7 + x^2 + x + 1, whose
 * low half is 0x87, folded twice because the product is 256 bits wide.
 *
 * Runs of eight blocks fold in one dependency step per group: with H^1..H^8
 * in hand, Y' = (Y xor X1)*H^8 xor X2*H^7 xor ... xor X8*H, so the eight
 * multiplies are independent. Shorter runs use the four-block groups and then
 * the single-block chain, which is also what a caller that updates a few bytes
 * at a time pays for.
 *
 * The multiply is a register operation with no data-dependent branch or table
 * index; `ccghash_blocks_spec` in ghash.c stays the definition of the
 * algorithm and this function is checked against it by the arm64 suite.
 */

#include <stddef.h>
#include <stdint.h>

#if defined(__aarch64__)

#include <arm_neon.h>

#include "../../modes/ghash.h"
#include "ghash_pmull_priv.h"

CC_GHASH_PMULL_TARGET static uint64x2_t fold4(const uint64x2_t hp[4], uint64x2_t yv,
                                              const unsigned char *data)
{
    uint64x2_t x[4];

    for (size_t j = 0; j < 4; j++) {
        x[j] = load_rev(data + 16 * j);
    }

    return gh_fold4(hp, yv, x);
}

CC_GHASH_PMULL_TARGET static uint64x2_t fold8(const uint64x2_t hp[8], uint64x2_t yv,
                                              const unsigned char *data)
{
    uint64x2_t x[8];

    for (size_t j = 0; j < 8; j++) {
        x[j] = load_rev(data + 16 * j);
    }

    return gh_fold8(hp, yv, x);
}

CC_GHASH_PMULL_TARGET void ccghash_pmull_blocks(const uint64_t h[2], uint64_t y[2], size_t nblocks,
                                                const unsigned char *data)
{
    uint64x2_t hv = gh_load(h);
    uint64x2_t yv = gh_load(y);
    size_t i = 0;

    if (nblocks >= 32) {
        uint64x2_t hp[8];

        gh_powers(hp, 8, hv);
        for (; i + 8 <= nblocks; i += 8) {
            yv = fold8(hp, yv, data + 16 * i);
        }
    }
    else if (nblocks >= 8) {
        uint64x2_t hp[4];

        gh_powers(hp, 4, hv);
        for (; i + 4 <= nblocks; i += 4) {
            yv = fold4(hp, yv, data + 16 * i);
        }
    }

    for (; i < nblocks; i++) {
        yv = gfmul(veorq_u64(yv, load_rev(data + 16 * i)), hv);
    }

    gh_store(y, yv);
}

#endif /* __aarch64__ */
