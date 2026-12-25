/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * GHASH: the accelerator against the standard. Two independent expectations
 * meet here — SP 800-38D section 6.4's bit-at-a-time definition, transcribed
 * below and used as the oracle for every data shape the accelerator takes,
 * and values that come from the published GCM test vectors.
 *
 * The point of the suite is that the PCLMULQDQ path is not trusted because it
 * is fast: on a CPU with PCLMULQDQ every case here runs through it, and the
 * oracle never does.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ghash.h"

static int checks;
static int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failures++;                                                                            \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                 \
        }                                                                                          \
    } while (0)

static uint64_t load_be64(const unsigned char *p)
{
    uint64_t v = 0;

    for (int i = 0; i < 8; i++) {
        v = (v << 8) | p[i];
    }
    return v;
}

/* SP 800-38D algorithm 1: Z = X * H in GF(2^128), MSB-first, reduction 0xe1. */
static void spec_mul(uint64_t z[2], const uint64_t x[2], const uint64_t h[2])
{
    uint64_t zh = 0;
    uint64_t zl = 0;
    uint64_t vh = h[0];
    uint64_t vl = h[1];

    for (unsigned i = 0; i < 128; i++) {
        uint64_t xi = (i < 64) ? (x[0] >> (63 - i)) : (x[1] >> (127 - i));
        uint64_t mask = (uint64_t)0 - (xi & 1u);
        uint64_t carry;

        zh ^= vh & mask;
        zl ^= vl & mask;
        carry = (uint64_t)0 - (vl & 1u);
        vl = (vl >> 1) | (vh << 63);
        vh = (vh >> 1) ^ (0xe100000000000000ULL & carry);
    }
    z[0] = zh;
    z[1] = zl;
}

/* The same fold, one block at a time, straight from Y_0 = 0. */
static void spec_blocks(const unsigned char hbytes[16], unsigned char out[16], size_t nblocks,
                        const unsigned char *data)
{
    uint64_t h[2] = {load_be64(hbytes), load_be64(hbytes + 8)};
    uint64_t y[2] = {0, 0};

    for (size_t i = 0; i < nblocks; i++) {
        uint64_t x[2];

        x[0] = y[0] ^ load_be64(data + i * 16);
        x[1] = y[1] ^ load_be64(data + i * 16 + 8);
        spec_mul(y, x, h);
    }
    for (int i = 0; i < 8; i++) {
        out[i] = (unsigned char)(y[0] >> (56 - 8 * i));
        out[8 + i] = (unsigned char)(y[1] >> (56 - 8 * i));
    }
}

static void unhex(const char *s, unsigned char *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned v = 0;

        sscanf(s + 2 * i, "%2x", &v);
        out[i] = (unsigned char)v;
    }
}

static int same(const unsigned char *a, const unsigned char *b, size_t n)
{
    return memcmp(a, b, n) == 0;
}

/* GCM test case 1's H, test case 2's ciphertext block. */
static const char *TC1_H = "66e94bd4ef8a2c3b884cfa59ca342b2e";
static const char *TC2_C = "0388dace60b6a392f328c2b971b2fe78";
/* GHASH_H(tc2 C): the standard's definition applied to those published blocks. */
static const char *TC2_GHASH = "5e2ec746917062882c85b0685353deb7";
/* tc2's tag with E(K, J0) removed: GHASH over C || len(A) || len(C). */
static const char *TC2_GHASH_FINAL = "f38cbb1ad69223dcc3457ae5b6b0f885";

int main(void)
{
    unsigned char h[16], c[16], got[16], want[16];

    /* Published blocks. */
    unhex(TC1_H, h, 16);
    unhex(TC2_C, c, 16);
    unhex(TC2_GHASH, want, 16);
    {
        uint64_t hh[2];
        uint64_t y[2] = {0, 0};

        ccghash_init(hh, y, h);
        ccghash_blocks(hh, y, 1, c);
        ccghash_output(y, got);
        CHECK(same(got, want, 16));
    }

    /* Zero data leaves Y at zero: no multiply happens behind the caller's back. */
    {
        uint64_t hh[2];
        uint64_t y[2] = {0xffffffffffffffffULL, 0xffffffffffffffffULL};

        ccghash_init(hh, y, h);
        y[0] = 0xffffffffffffffffULL;
        y[1] = 0xffffffffffffffffULL;
        ccghash_blocks(hh, y, 0, c);
        CHECK(y[0] == 0xffffffffffffffffULL);
    }

    /* Every data shape against the specification: block counts 1..17 (past one
     * batch of eight), and the same data as one bulk call. */
    for (size_t n = 1; n <= 17; n++) {
        unsigned char data[17 * 16];

        for (size_t i = 0; i < sizeof(data); i++) {
            data[i] = (unsigned char)(i * 37u + n * 11u);
        }
        spec_blocks(h, want, n, data);
        {
            uint64_t hh[2];
            uint64_t y[2] = {0, 0};

            ccghash_init(hh, y, h);
            ccghash_blocks(hh, y, n, data);
            ccghash_output(y, got);
            CHECK(same(got, want, 16));
        }
        /* And one block at a time must give the same answer as the bulk call. */
        {
            uint64_t hh[2];
            uint64_t y[2] = {0, 0};

            ccghash_init(hh, y, h);
            for (size_t i = 0; i < n; i++) {
                ccghash_block(hh, y, data + i * 16);
            }
            ccghash_output(y, got);
            CHECK(same(got, want, 16));
        }
    }

    /* A pseudo-random sweep: H, Y and data vary together, so a mistake in the
     * shared representation cannot cancel out on both sides. */
    {
        uint32_t s = 0x12345678u;

        for (int t = 0; t < 200; t++) {
            unsigned char data[9 * 16];
            uint64_t hh[2];
            uint64_t y[2];

            for (int i = 0; i < 16; i++) {
                s = s * 1664525u + 1013904223u;
                h[i] = (unsigned char)(s >> 24);
            }
            y[0] = ((uint64_t)s << 32) ^ (uint64_t)t;
            y[1] = ((uint64_t)s << 16) ^ 0x9e3779b97f4a7c15ULL;
            for (size_t i = 0; i < sizeof(data); i++) {
                s = s * 1664525u + 1013904223u;
                data[i] = (unsigned char)(s >> 24);
            }
            {
                size_t n = (size_t)(t % 9) + 1;
                uint64_t start[2] = {y[0], y[1]};

                /* Oracle from the same starting Y. */
                {
                    uint64_t hwant[2] = {load_be64(h), load_be64(h + 8)};
                    uint64_t yy[2] = {start[0], start[1]};

                    for (size_t i = 0; i < n; i++) {
                        uint64_t x[2];

                        x[0] = yy[0] ^ load_be64(data + i * 16);
                        x[1] = yy[1] ^ load_be64(data + i * 16 + 8);
                        spec_mul(yy, x, hwant);
                    }
                    for (int i = 0; i < 8; i++) {
                        want[i] = (unsigned char)(yy[0] >> (56 - 8 * i));
                        want[8 + i] = (unsigned char)(yy[1] >> (56 - 8 * i));
                    }
                }
                ccghash_init(hh, y, h);
                y[0] = start[0];
                y[1] = start[1];
                ccghash_blocks(hh, y, n, data);
                ccghash_output(y, got);
                CHECK(same(got, want, 16));
            }
        }
    }

    /* The published final GHASH: C || len(A) || len(C), both as one bulk call. */
    {
        unsigned char data[32];
        uint64_t hh[2];
        uint64_t y[2] = {0, 0};

        unhex(TC1_H, h, 16);
        unhex(TC2_C, data, 16);
        memset(data + 16, 0, 16); /* len(A) = 0 */
        data[31] = 0x80;          /* len(C) = 128 bits */
        ccghash_init(hh, y, h);
        ccghash_blocks(hh, y, 2, data);
        ccghash_output(y, got);
        unhex(TC2_GHASH_FINAL, want, 16);
        CHECK(same(got, want, 16));
    }

    printf("libcc_kext_ghash: %d passed, %d failed\n", checks - failures, failures);
    return failures != 0;
}
