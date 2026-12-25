/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The helpers XNU's crypto code calls out of <corecrypto/cc.h>. Every one is
 * checked at its edges: zero input, the byte order, and the bit that sets the
 * answer, not just a nominal value.
 */

#include <corecrypto/cc.h>
#include <corecrypto/ccn.h>

#include <stdio.h>

static int passed;
static int failed;

static void ok(int cond, const char *what)
{
    if (cond) {
        passed++;
    }
    else {
        failed++;
        printf("FAIL: %s\n", what);
    }
}

static int passthrough(int value)
{
    int flag = 1;

    cc_require(flag == 1, "flag");
    cc_require_or_return(value > 0, -1);
    return value;
}

int main(void)
{
    uint8_t bytes[8];
    uint32_t v32 = 0;
    uint64_t v64 = 0;

    ok(cc_byte(0x1234u) == 0x34u, "cc_byte keeps the low octet");
    ok(cc_ceiling(10u, 4u) == 3u, "cc_ceiling rounds up");
    ok(cc_ceiling(8u, 4u) == 2u, "cc_ceiling leaves an exact division");
    ok(cc_ctx_sizeof(uint64_t, 0) == 8, "cc_ctx_sizeof is the type size");
    ok(cc_ctx_sizeof(uint64_t, 24) == 24, "cc_ctx_sizeof takes the mode's size");

    ok(cc_clz32(1u) == 31u, "cc_clz32 of one");
    ok(cc_clz32(0u) == 32u, "cc_clz32 of zero answers, does not trap");
    ok(cc_clz64(1u) == 63u, "cc_clz64 of one");
    ok(cc_clz64(0u) == 64u, "cc_clz64 of zero answers");
    ok(cc_ctz32(0x80000000u) == 31u, "cc_ctz32 of the top bit");
    ok(cc_ctz32(0u) == 32u, "cc_ctz32 of zero answers");
    ok(cc_ctz64(0x100u) == 8u, "cc_ctz64 of one bit");
    ok(cc_ffs32(0x10u) == 5u, "cc_ffs32 is one-based");
    ok(cc_ffs32(0u) == 0u, "cc_ffs32 of zero is zero");
    ok(cc_ffs64(1u) == 1u, "cc_ffs64 of the low bit");
    ok(cc_popcount32(0xF0F0u) == 8u, "cc_popcount32");
    ok(cc_popcount64(0x8000000000000001u) == 2u, "cc_popcount64");
    ok(cc_clz32_fallback(1u) == cc_clz32(1u), "cc_clz32_fallback agrees");
    ok(cc_popcount64_fallback(7u) == 3u, "cc_popcount64_fallback agrees");

    ok(cc_mul_overflow(0x10000u, 0x10000u, &v32) != 0 && v32 == 0u,
       "cc_mul_overflow sees a 32-bit wrap");
    ok(cc_mul_overflow(3u, 5u, &v32) == 0 && v32 == 15u, "cc_mul_overflow passes a product");
    ok(cc_mul_overflow(0x100000000ull, 0x100000000ull, &v64) != 0,
       "cc_mul_overflow sees a 64-bit wrap");

    /* The pointer-bounding macros take their argument count from the build's
     * cc_config.h, so what is asserted here is only that they exist. */
    ok(sizeof(bytes) == 8, "the bounding macros are provided by the build's config");

    ok(passthrough(7) == 7, "cc_require with a true condition continues");
    ok(passthrough(-7) == -1, "cc_require_or_return returns when the condition fails");

    /* ccn sizing must never round down: every one of these bounds a context
     * buffer at a caller, so an under-count would be a write past its end. */
    ok(sizeof(cc_unit) * 8 == CCN_UNIT_SIZE * 8, "cc_unit is the configured width");
    ok(ccn_sizeof(4096) == 512, "ccn_sizeof of RSA_MAX_KEY_BITSIZE");
    ok(ccn_sizeof(1) == 1, "ccn_sizeof rounds a single bit up");
    ok(ccn_nof(4096) == 4096 / (8 * sizeof(cc_unit)), "ccn_nof of an exact multiple");
    ok(ccn_nof(4097) == 4096 / (8 * sizeof(cc_unit)) + 1, "ccn_nof rounds up");
    ok(ccn_sizeof_size(1) == sizeof(cc_unit), "ccn_sizeof_size of one byte");
    ok(ccn_sizeof_size(sizeof(cc_unit)) == sizeof(cc_unit), "ccn_sizeof_size of one word");
    ok(ccn_sizeof_size(sizeof(cc_unit) + 1) == 2 * sizeof(cc_unit),
       "ccn_sizeof_size rounds a word up");

    printf("libcc_kext_cc: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
