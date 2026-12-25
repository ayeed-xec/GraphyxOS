/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The AES block cipher (FIPS 197): key expansion and one block at a time.
 *
 * Bitsliced and table-free. The 16-byte state lives in eight 32-bit words,
 * one per bit position: bit j of plane i is bit i of state byte j. SubBytes is
 * then a Boolean circuit: the Boyar-Peralta straight-line program of "A depth-16
 * circuit for the AES S-box" (eprint 2011/332), 115 gates over XOR/AND/XNOR,
 * also listed by the authors as AES_SBox.txt. It is implemented here from that
 * published program. ShiftRows,
 * MixColumns and AddRoundKey are shifts, XORs and masks over the same planes.
 * No branch and no memory address depends on the key or on the data; every loop
 * has a public bound (the round count and the key length).
 *
 * The key schedule is the FIPS 197 word recurrence with the S-box evaluated by
 * the same circuit, so expansion is constant time too. Decryption is the
 * inverse cipher: InvShiftRows, InvSubBytes, AddRoundKey, InvMixColumns over
 * the same round keys in reverse order, with the last round unmixed.
 *
 * The inverse S-box is not a second circuit: since S(x) = A(x^-1) with A the
 * affine map, InvSbox(y) = A^-1(S(A^-1(y))), and A^-1 is linear.
 */

#include <corecrypto/ccaes.h>
#include <corecrypto/ccmem.h>

#include "aes_priv.h"

#define PLANE_BITS 0xffffu

/* ---- the S-box circuit, over eight bit planes ---- */

static void sub_bytes(uint32_t p[8])
{
    uint32_t u0 = p[7], u1 = p[6], u2 = p[5], u3 = p[4];
    uint32_t u4 = p[3], u5 = p[2], u6 = p[1], u7 = p[0];
    uint32_t y1, y2, y3, y4, y5, y6, y7, y8, y9, y10, y11, y12, y13, y14;
    uint32_t y15, y16, y17, y18, y19, y20, y21;
    uint32_t t0, t1, t2, t3, t4, t5, t6, t7, t8, t9, t10, t11, t12, t13, t14;
    uint32_t t15, t16, t17, t18, t19, t20, t21, t22, t23, t24, t25, t26, t27;
    uint32_t t28, t29, t30, t31, t32, t33, t34, t35, t36, t37, t38, t39, t40;
    uint32_t t41, t42, t43, t44, t45;
    uint32_t z0, z1, z2, z3, z4, z5, z6, z7, z8, z9, z10, z11, z12, z13, z14;
    uint32_t z15, z16, z17;
    uint32_t c1, c2, c3, c4, c5, c6, c7, c8, c9, c10, c11, c12, c13, c14;
    uint32_t c16, c17, c18, c20, c21, c26;
    uint32_t s0, s1, s2, s3, s4, s5, s6, s7;

    y14 = u3 ^ u5;
    y13 = u0 ^ u6;
    y9 = u0 ^ u3;
    y8 = u0 ^ u5;
    t0 = u1 ^ u2;
    y1 = t0 ^ u7;
    y4 = y1 ^ u3;
    y12 = y13 ^ y14;
    y2 = y1 ^ u0;
    y5 = y1 ^ u6;
    y3 = y5 ^ y8;
    t1 = u4 ^ y12;
    y15 = t1 ^ u5;
    y20 = t1 ^ u1;
    y6 = y15 ^ u7;
    y10 = y15 ^ t0;
    y11 = y20 ^ y9;
    y7 = u7 ^ y11;
    y17 = y10 ^ y11;
    y19 = y10 ^ y8;
    y16 = t0 ^ y11;
    y21 = y13 ^ y16;
    y18 = u0 ^ y16;
    t2 = y12 & y15;
    t3 = y3 & y6;
    t4 = t3 ^ t2;
    t5 = y4 & u7;
    t6 = t5 ^ t2;
    t7 = y13 & y16;
    t8 = y5 & y1;
    t9 = t8 ^ t7;
    t10 = y2 & y7;
    t11 = t10 ^ t7;
    t12 = y9 & y11;
    t13 = y14 & y17;
    t14 = t13 ^ t12;
    t15 = y8 & y10;
    t16 = t15 ^ t12;
    t17 = t4 ^ y20;
    t18 = t6 ^ t16;
    t19 = t9 ^ t14;
    t20 = t11 ^ t16;
    t21 = t17 ^ t14;
    t22 = t18 ^ y19;
    t23 = t19 ^ y21;
    t24 = t20 ^ y18;
    t25 = t21 ^ t22;
    t26 = t21 & t23;
    t27 = t24 ^ t26;
    t28 = t25 & t27;
    t29 = t28 ^ t22;
    t30 = t23 ^ t24;
    t31 = t22 ^ t26;
    t32 = t31 & t30;
    t33 = t32 ^ t24;
    t34 = t23 ^ t33;
    t35 = t27 ^ t33;
    t36 = t24 & t35;
    t37 = t36 ^ t34;
    t38 = t27 ^ t36;
    t39 = t29 & t38;
    t40 = t25 ^ t39;
    t41 = t40 ^ t37;
    t42 = t29 ^ t33;
    t43 = t29 ^ t40;
    t44 = t33 ^ t37;
    t45 = t42 ^ t41;
    z0 = t44 & y15;
    z1 = t37 & y6;
    z2 = t33 & u7;
    z3 = t43 & y16;
    z4 = t40 & y1;
    z5 = t29 & y7;
    z6 = t42 & y11;
    z7 = t45 & y17;
    z8 = t41 & y10;
    z9 = t44 & y12;
    z10 = t37 & y3;
    z11 = t33 & y4;
    z12 = t43 & y13;
    z13 = t40 & y5;
    z14 = t29 & y2;
    z15 = t42 & y9;
    z16 = t45 & y14;
    z17 = t41 & y8;
    c1 = z15 ^ z16;
    c2 = z10 ^ c1;
    c3 = z9 ^ c2;
    c4 = z0 ^ z2;
    c5 = z1 ^ z0;
    c6 = z3 ^ z4;
    c7 = z12 ^ c4;
    c8 = z7 ^ c6;
    c9 = z8 ^ c7;
    c10 = c8 ^ c9;
    c11 = c6 ^ c5;
    c12 = z3 ^ z5;
    c13 = z13 ^ c1;
    c14 = c4 ^ c12;
    s3 = c3 ^ c11;
    c16 = z6 ^ c8;
    c17 = z14 ^ c10;
    c18 = c13 ^ c14;
    s7 = ~(z12 ^ c18) & PLANE_BITS;
    c20 = z15 ^ c16;
    c21 = c2 ^ z11;
    s0 = c3 ^ c16;
    s6 = ~(c10 ^ c18) & PLANE_BITS;
    s4 = c14 ^ s3;
    s1 = ~(s3 ^ c16) & PLANE_BITS;
    c26 = c17 ^ c20;
    s2 = ~(c26 ^ z17) & PLANE_BITS;
    s5 = c21 ^ c17;

    /* The published circuit numbers its outputs from the most significant
     * bit; our plane i is bit i, so the assignment is reversed. */
    p[0] = s7;
    p[1] = s6;
    p[2] = s5;
    p[3] = s4;
    p[4] = s3;
    p[5] = s2;
    p[6] = s1;
    p[7] = s0;
}

/* A^-1, the inverse affine transform, over planes: b = rotl(y,1) ^ rotl(y,3)
 * ^ rotl(y,6) ^ 0x05. Rotating a byte by k maps plane i to plane i-k. */
static void inv_affine(uint32_t p[8])
{
    uint32_t a[8];
    unsigned i;

    for (i = 0; i < 8; i++) {
        a[i] = p[i];
    }
    for (i = 0; i < 8; i++) {
        uint32_t v = a[(i + 7) & 7] ^ a[(i + 5) & 7] ^ a[(i + 2) & 7];

        if (i == 0 || i == 2) {
            v ^= PLANE_BITS; /* 0x05 */
        }
        p[i] = v & PLANE_BITS;
    }
}

static void inv_sub_bytes(uint32_t p[8])
{
    inv_affine(p);
    sub_bytes(p);
    inv_affine(p);
}

/* ---- state operations over the bit planes ---- */

static void add_round_key(uint32_t p[8], const uint32_t *rk)
{
    unsigned i;

    for (i = 0; i < 16; i++) {
        uint32_t word = rk[i >> 2];
        unsigned shift = 24u - 8u * (i & 3u);
        uint32_t b = (word >> shift) & 0xffu;
        unsigned bit;

        for (bit = 0; bit < 8; bit++) {
            p[bit] ^= ((b >> bit) & 1u) << i;
        }
    }
}

/* Row r is the four byte positions {r, 4+r, 8+r, 12+r}; rotating those bits by
 * 4r within the 16-bit plane is ShiftRows (right) or InvShiftRows (left). */
static void shift_rows_mask(uint32_t p[8], unsigned left)
{
    unsigned r;
    unsigned i;

    for (r = 1; r < 4; r++) {
        uint32_t mask = 0x1111u << r;
        unsigned k = 4u * r;

        for (i = 0; i < 8; i++) {
            uint32_t m = p[i] & mask;

            if (left) {
                p[i] = ((p[i] & ~mask) | ((m << k) | (m >> (16u - k)))) & PLANE_BITS;
            }
            else {
                p[i] = ((p[i] & ~mask) | ((m >> k) | (m << (16u - k)))) & PLANE_BITS;
            }
        }
    }
}

/* Multiplication by x in GF(2^8) over planes: shift the planes, then fold the
 * top bit back with the reduction polynomial 0x1b (bits 0, 1, 3 and 4). */
static void xtime_planes(const uint32_t in[8], uint32_t out[8])
{
    uint32_t top = in[7];
    unsigned i;

    out[0] = top;
    out[1] = in[0] ^ top;
    out[2] = in[1];
    out[3] = in[2] ^ top;
    out[4] = in[3] ^ top;
    out[5] = in[4];
    out[6] = in[5];
    out[7] = in[6];
    for (i = 0; i < 8; i++) {
        out[i] &= PLANE_BITS;
    }
}

/* Byte position j moves to its neighbour in the next column: rot_col(x) byte r
 * is x byte (r+1) of the same column. */
static uint32_t rot_col(uint32_t x)
{
    return ((x & 0xeeeeu) >> 1) | ((x & 0x1111u) << 3);
}

static void mix_columns(uint32_t p[8])
{
    uint32_t a1[8], a2[8], a3[8];
    uint32_t x[8], x1[8], x2[8], x3[8];
    unsigned i;

    for (i = 0; i < 8; i++) {
        p[i] &= PLANE_BITS;
        a1[i] = rot_col(p[i]);
        a2[i] = rot_col(a1[i]);
        a3[i] = rot_col(a2[i]);
    }
    xtime_planes(p, x);
    xtime_planes(a1, x1);
    xtime_planes(a2, x2);
    xtime_planes(a3, x3);
    /* out_r = 2*a_r ^ 3*a_(r+1) ^ a_(r+2) ^ a_(r+3) */
    for (i = 0; i < 8; i++) {
        p[i] = (x[i] ^ x1[i] ^ a1[i] ^ a2[i] ^ a3[i]) & PLANE_BITS;
    }
}

static void inv_mix_columns(uint32_t p[8])
{
    uint32_t x[8], x2[8], x4[8];
    uint32_t r0[8], r1[8], r2[8], r3[8];
    unsigned i;

    for (i = 0; i < 8; i++) {
        p[i] &= PLANE_BITS;
    }
    xtime_planes(p, x);   /* 2a */
    xtime_planes(x, x2);  /* 4a */
    xtime_planes(x2, x4); /* 8a */
    /* 9 = 8+1 (r0), 11 = 8+2+1 (r1), 13 = 8+4+1 (r2), 14 = 8+4+2 (r3) */
    for (i = 0; i < 8; i++) {
        r0[i] = x4[i] ^ p[i];
        r1[i] = x4[i] ^ x[i] ^ p[i];
        r2[i] = x4[i] ^ x2[i] ^ p[i];
        r3[i] = x4[i] ^ x2[i] ^ x[i];
    }
    /* out_r = 14*a_r ^ 11*a_(r+1) ^ 13*a_(r+2) ^ 9*a_(r+3) */
    for (i = 0; i < 8; i++) {
        uint32_t v =
            r3[i] ^ rot_col(r1[i]) ^ rot_col(rot_col(r2[i])) ^ rot_col(rot_col(rot_col(r0[i])));

        p[i] = v & PLANE_BITS;
    }
}

/* ---- bitslice helpers ---- */

static void load_state(uint32_t p[8], const uint8_t s[16])
{
    unsigned j;

    for (j = 0; j < 8; j++) {
        p[j] = 0;
    }
    for (j = 0; j < 16; j++) {
        unsigned bit;

        for (bit = 0; bit < 8; bit++) {
            p[bit] |= (uint32_t)((s[j] >> bit) & 1u) << j;
        }
    }
}

static void store_state(uint8_t s[16], const uint32_t p[8])
{
    unsigned j;

    for (j = 0; j < 16; j++) {
        uint8_t v = 0;
        unsigned bit;

        for (bit = 0; bit < 8; bit++) {
            v = (uint8_t)(v | (((p[bit] >> j) & 1u) << bit));
        }
        s[j] = v;
    }
}

/* Four bytes through one pass of the same circuit, for the key schedule: the
 * planes hold byte j in bit j, so a SubWord costs one circuit, not four. */
static uint32_t bitsliced_sub_word(uint32_t w)
{
    uint32_t p[8];
    uint32_t out = 0;
    unsigned bit;
    unsigned j;

    for (bit = 0; bit < 8; bit++) {
        p[bit] = 0;
    }
    for (j = 0; j < 4; j++) {
        unsigned byte = (unsigned)(w >> (24 - 8 * j)) & 0xffu;

        for (bit = 0; bit < 8; bit++) {
            p[bit] |= ((byte >> bit) & 1u) << j;
        }
    }
    sub_bytes(p);
    for (j = 0; j < 4; j++) {
        unsigned byte = 0;

        for (bit = 0; bit < 8; bit++) {
            byte |= ((p[bit] >> j) & 1u) << bit;
        }
        out = (out << 8) | byte;
    }
    return out;
}

uint32_t (*ccaes_sub_word)(uint32_t w) = bitsliced_sub_word;

static uint8_t xtime(uint8_t a)
{
    return (uint8_t)((unsigned)(a << 1) ^ (0x1bu & (uint8_t)(0u - (a >> 7))));
}

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* ---- public entry points ---- */

void ccaes_expand_key(struct ccaes_key *key, size_t key_len, const void *raw)
{
    const uint8_t *in = (const uint8_t *)raw;
    size_t nk = key_len / 4;
    unsigned total;
    uint8_t rcon = 1;
    unsigned pos = 0;
    unsigned i;

    if (key_len != 16 && key_len != 24 && key_len != 32) {
        cc_abort("aes: key length is not 16, 24 or 32 bytes");
    }
    (void)ccaes_impl();
    key->rounds = (unsigned)(nk + 6);

    for (i = 0; i < nk; i++) {
        key->rk[i] = be32(in + 4 * i);
    }
    total = 4 * (key->rounds + 1);
    for (i = (unsigned)nk; i < total; i++) {
        uint32_t t = key->rk[i - 1];

        if (pos == 0) {
            t = ccaes_sub_word((t << 8) | (t >> 24));
            t ^= (uint32_t)rcon << 24;
            rcon = xtime(rcon);
        }
        else if (nk > 6 && pos == 4) {
            t = ccaes_sub_word(t);
        }
        key->rk[i] = key->rk[i - (unsigned)nk] ^ t;
        pos = pos + 1 == (unsigned)nk ? 0 : pos + 1;
    }
}

void ccaes_raw_encrypt_block(const struct ccaes_key *key, const void *in, void *out)
{
    uint8_t s[16];
    uint32_t p[8];
    unsigned round;

    memcpy(s, in, sizeof(s));
    load_state(p, s);
    add_round_key(p, key->rk);
    for (round = 1; round < key->rounds; round++) {
        sub_bytes(p);
        shift_rows_mask(p, 0);
        mix_columns(p);
        add_round_key(p, key->rk + 4 * round);
    }
    sub_bytes(p);
    shift_rows_mask(p, 0);
    add_round_key(p, key->rk + 4 * key->rounds);
    store_state(s, p);
    memcpy(out, s, sizeof(s));
    cc_clear(sizeof(s), s);
    cc_clear(sizeof(p), p);
}

void ccaes_raw_decrypt_block(const struct ccaes_key *key, const void *in, void *out)
{
    uint8_t s[16];
    uint32_t p[8];
    unsigned round;

    memcpy(s, in, sizeof(s));
    load_state(p, s);
    add_round_key(p, key->rk + 4 * key->rounds);
    for (round = key->rounds - 1; round >= 1; round--) {
        shift_rows_mask(p, 1);
        inv_sub_bytes(p);
        add_round_key(p, key->rk + 4 * round);
        inv_mix_columns(p);
    }
    shift_rows_mask(p, 1);
    inv_sub_bytes(p);
    add_round_key(p, key->rk);
    store_state(s, p);
    memcpy(out, s, sizeof(s));
    cc_clear(sizeof(s), s);
    cc_clear(sizeof(p), p);
}
