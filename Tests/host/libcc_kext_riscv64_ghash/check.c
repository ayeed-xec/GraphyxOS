/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The riscv64 GHASH backend (Zvbc) against the specification.
 *
 * Two independent expectations meet here: the published GCM test vectors, and
 * `ccghash_blocks_spec` in ghash.c — SP 800-38D's bit-at-a-time definition,
 * which never runs through the accelerator. The backend is cross-compiled for
 * riscv64 and run under qemu, which is the only riscv64 available to this
 * machine: a pass here is a pass on qemu's model of Zvbc, not on silicon.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ghash.h"

extern void ccghash_zvbc_blocks(const uint64_t h[2], uint64_t y[2], size_t nblocks,
                                const unsigned char *data);

static unsigned passed;
static unsigned failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (cond) {                                                                                \
            passed++;                                                                              \
        }                                                                                          \
        else {                                                                                     \
            failed++;                                                                              \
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

static void from_hex(const char *s, unsigned char *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned v;

        if (sscanf(s + 2 * i, "%2x", &v) != 1) {
            printf("FAIL bad test constant\n");
            failed++;
            return;
        }
        out[i] = (unsigned char)v;
    }
}

static int same(const unsigned char *a, const unsigned char *b, size_t n)
{
    return memcmp(a, b, n) == 0;
}

/* Run the accelerator from a fresh Y and hand back its two words. */
static void run_zvbc(const unsigned char hbytes[16], const uint64_t start[2], size_t nblocks,
                     const unsigned char *data, uint64_t out[2])
{
    uint64_t h[2];

    ccghash_init(h, out, hbytes);
    ccghash_reset(out);
    out[0] = start[0];
    out[1] = start[1];
    ccghash_zvbc_blocks(h, out, nblocks, data);
}

/* The oracle: the specification's fold, from the same starting Y. */
static void run_spec(const unsigned char hbytes[16], const uint64_t start[2], size_t nblocks,
                     const unsigned char *data, uint64_t out[2])
{
    uint64_t h[2] = {load_be64(hbytes), load_be64(hbytes + 8)};

    out[0] = start[0];
    out[1] = start[1];
    ccghash_blocks_spec(h, out, nblocks, data);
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
    unsigned char h[16], block[16], data[17 * 16], got[16], want[16];
    const uint64_t zero[2] = {0, 0};

    /* The published single-block value. */
    from_hex(TC1_H, h, 16);
    from_hex(TC2_C, block, 16);
    from_hex(TC2_GHASH, want, 16);
    {
        uint64_t y[2];

        run_zvbc(h, zero, 1, block, y);
        ccghash_output(y, got);
        CHECK(same(got, want, 16));
    }

    /* The published final GHASH: C || len(A) || len(C). */
    from_hex(TC1_H, h, 16);
    from_hex(TC2_C, data, 16);
    memset(data + 16, 0, 16); /* len(A) = 0 */
    data[31] = 0x80;          /* len(C) = 128 bits */
    from_hex(TC2_GHASH_FINAL, want, 16);
    {
        uint64_t y[2];

        run_zvbc(h, zero, 2, data, y);
        ccghash_output(y, got);
        CHECK(same(got, want, 16));
    }

    /* Zero blocks leave Y exactly as the caller left it. */
    {
        const uint64_t y0[2] = {0xffffffffffffffffULL, 0xffffffffffffffffULL};
        uint64_t y[2] = {y0[0], y0[1]};

        run_zvbc(h, y0, 0, block, y);
        CHECK(y[0] == y0[0] && y[1] == y0[1]);
    }

    /* Every block count from 1 to 17 against the specification. */
    for (size_t n = 1; n <= 17; n++) {
        uint64_t yv[2], ys[2];

        for (size_t i = 0; i < sizeof(data); i++) {
            data[i] = (unsigned char)(i * 37u + n * 11u);
        }
        run_zvbc(h, zero, n, data, yv);
        run_spec(h, zero, n, data, ys);
        CHECK(yv[0] == ys[0] && yv[1] == ys[1]);
    }

    /* A pseudo-random sweep: H, Y and data vary together, so a mistake in the
     * shared representation cannot cancel out on both sides. */
    {
        uint32_t s = 0x12345678u;

        for (unsigned int t = 0; t < 200; t++) {
            unsigned char rdata[9 * 16];
            uint64_t start[2];
            uint64_t yv[2], ys[2];

            for (int i = 0; i < 16; i++) {
                s = s * 1664525u + 1013904223u;
                h[i] = (unsigned char)(s >> 24);
            }
            start[0] = ((uint64_t)s << 32) ^ (uint64_t)t;
            start[1] = ((uint64_t)s << 16) ^ 0x9e3779b97f4a7c15ULL;
            for (size_t i = 0; i < sizeof(rdata); i++) {
                s = s * 1664525u + 1013904223u;
                rdata[i] = (unsigned char)(s >> 24);
            }

            size_t n = (size_t)(t % 9) + 1;

            run_zvbc(h, start, n, rdata, yv);
            run_spec(h, start, n, rdata, ys);
            CHECK(yv[0] == ys[0] && yv[1] == ys[1]);
        }
    }

    printf("libcc_kext_riscv64_ghash: %u passed, %u failed\n", passed, failed);

    return failed == 0 ? 0 : 1;
}
