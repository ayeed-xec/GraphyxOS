/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * GHASH on the RISC-V vector crypto extension Zvbc's 64-bit carry-less
 * multiply (`vclmul` and `vclmulh`).
 *
 * The specification's bit order is MSB-first within each byte; the polynomial
 * multiply works on the integer bit order, so every 128-bit block is reversed
 * bit for bit on the way in and on the way out, exactly as the x86 and arm64
 * paths do. The reduction polynomial is x^128 + x^7 + x^2 + x + 1, whose low
 * half is 0x87, folded twice because the product is 256 bits wide.
 *
 * The reversal is a fixed sequence of mask-and-shift steps with no table and
 * no data-dependent branch, and the multiply is a register operation. Zvbc is
 * not part of the base ISA, so this unit is empty unless the build targets it;
 * `ccghash_blocks_spec` in ghash.c stays the definition of the algorithm and
 * the riscv64 suite checks this function against it. There is no riscv64
 * hardware here: a pass is a pass on qemu's model of Zvbc.
 */

#include <stddef.h>
#include <stdint.h>

#if defined(__riscv) && (__riscv_xlen == 64) && defined(__riscv_zvbc)

#include <riscv_vector.h>

#include "../../modes/ghash.h"

/* A 128-bit polynomial value, low half first, as the integer bit order reads. */
typedef struct {
    uint64_t lo;
    uint64_t hi;
} poly128;

static uint64_t load_le64(const unsigned char *p)
{
    return (uint64_t)p[0] | (uint64_t)p[1] << 8 | (uint64_t)p[2] << 16 | (uint64_t)p[3] << 24 |
           (uint64_t)p[4] << 32 | (uint64_t)p[5] << 40 | (uint64_t)p[6] << 48 |
           (uint64_t)p[7] << 56;
}

static void store_le64(unsigned char *p, uint64_t v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
    p[4] = (unsigned char)(v >> 32);
    p[5] = (unsigned char)(v >> 40);
    p[6] = (unsigned char)(v >> 48);
    p[7] = (unsigned char)(v >> 56);
}

static uint64_t load_be64(const unsigned char *p)
{
    return (uint64_t)p[0] << 56 | (uint64_t)p[1] << 48 | (uint64_t)p[2] << 40 |
           (uint64_t)p[3] << 32 | (uint64_t)p[4] << 24 | (uint64_t)p[5] << 16 |
           (uint64_t)p[6] << 8 | (uint64_t)p[7];
}

static void store_be64(unsigned char *p, uint64_t v)
{
    p[0] = (unsigned char)(v >> 56);
    p[1] = (unsigned char)(v >> 48);
    p[2] = (unsigned char)(v >> 40);
    p[3] = (unsigned char)(v >> 32);
    p[4] = (unsigned char)(v >> 24);
    p[5] = (unsigned char)(v >> 16);
    p[6] = (unsigned char)(v >> 8);
    p[7] = (unsigned char)v;
}

/* Reverse the bits in one byte without a table, so the map between the spec's
 * MSB-first bit order and the integer order stays constant-time. */
static unsigned char bitrev8(unsigned char b)
{
    unsigned int v = b;

    v = ((v & 0x55u) << 1) | ((v >> 1) & 0x55u);
    v = ((v & 0x33u) << 2) | ((v >> 2) & 0x33u);
    return (unsigned char)((v << 4) | (v >> 4));
}

static void bitrev16(unsigned char out[16], const unsigned char in[16])
{
    for (size_t i = 0; i < 16; i++) {
        out[i] = bitrev8(in[i]);
    }
}

/* Carry-less 64 x 64 -> 128: `vclmul` is the low half, `vclmulh` the high. */
static poly128 clmul_u64(uint64_t a, uint64_t b)
{
    vuint64m1_t va = __riscv_vmv_v_x_u64m1(a, 1);
    vuint64m1_t vb = __riscv_vmv_v_x_u64m1(b, 1);
    poly128 r;

    r.lo = __riscv_vmv_x_s_u64m1_u64(__riscv_vclmul_vv_u64m1(va, vb, 1));
    r.hi = __riscv_vmv_x_s_u64m1_u64(__riscv_vclmulh_vv_u64m1(va, vb, 1));
    return r;
}

static poly128 xor128(poly128 a, poly128 b)
{
    a.lo ^= b.lo;
    a.hi ^= b.hi;
    return a;
}

static poly128 shift_left_8(poly128 v)
{
    poly128 r = {0, v.lo};

    return r;
}

static poly128 shift_right_8(poly128 v)
{
    poly128 r = {v.hi, 0};

    return r;
}

static poly128 gfmul(poly128 a, poly128 b)
{
    poly128 t0 = clmul_u64(a.lo, b.lo);
    poly128 t1 = clmul_u64(a.hi, b.hi);
    poly128 t2 = clmul_u64(a.lo ^ a.hi, b.lo ^ b.hi);
    poly128 mid = xor128(t2, xor128(t0, t1));
    poly128 lo = xor128(t0, shift_left_8(mid));
    poly128 hi = xor128(t1, shift_right_8(mid));
    poly128 u0 = clmul_u64(hi.lo, 0x87);
    poly128 u1 = clmul_u64(hi.hi, 0x87);
    poly128 c = xor128(u0, shift_left_8(u1));
    poly128 red = clmul_u64(u1.hi, 0x87);

    return xor128(lo, xor128(c, red));
}

/* The spec's big-endian block -> the polynomial domain. */
static poly128 load_rev(const unsigned char *be)
{
    unsigned char rev[CCGHASH_BLOCK_SIZE];
    poly128 r;

    bitrev16(rev, be);
    r.lo = load_le64(rev);
    r.hi = load_le64(rev + 8);
    return r;
}

static void store_rev(unsigned char *be, poly128 v)
{
    unsigned char buf[CCGHASH_BLOCK_SIZE];
    unsigned char rev[CCGHASH_BLOCK_SIZE];

    store_le64(buf, v.lo);
    store_le64(buf + 8, v.hi);
    bitrev16(rev, buf);
    for (size_t i = 0; i < CCGHASH_BLOCK_SIZE; i++) {
        be[i] = rev[i];
    }
}

void ccghash_zvbc_blocks(const uint64_t h[2], uint64_t y[2], size_t nblocks,
                         const unsigned char *data)
{
    unsigned char be[CCGHASH_BLOCK_SIZE];
    poly128 hv;
    poly128 yv;

    store_be64(be, h[0]);
    store_be64(be + 8, h[1]);
    hv = load_rev(be);
    store_be64(be, y[0]);
    store_be64(be + 8, y[1]);
    yv = load_rev(be);

    for (size_t i = 0; i < nblocks; i++) {
        yv = gfmul(xor128(yv, load_rev(data + 16 * i)), hv);
    }

    store_rev(be, yv);
    y[0] = load_be64(be);
    y[1] = load_be64(be + 8);
}

#else /* not (__riscv && __riscv_xlen == 64 && __riscv_zvbc) */

typedef int cc_ghash_zvbc_unused;

#endif
