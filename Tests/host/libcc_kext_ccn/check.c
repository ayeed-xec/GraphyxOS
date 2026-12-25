/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ccn arithmetic. Every expected limb array below was produced by a short
 * Python script over arbitrary-precision integers (limb i is bits 64*i..64*i+63
 * of the value); the byte strings likewise were taken from int.to_bytes(..,
 * "big"). The cases deliberately cross limb boundaries: add carries through two
 * limbs, sub borrows through two, and one read/write value has the top bit of
 * its top limb set and exactly fills n limbs.
 */

#include <corecrypto/ccn.h>

#include <stdio.h>
#include <string.h>

_Static_assert(sizeof(cc_unit) == 8, "these vectors assume 64-bit cc_unit limbs");

static int passed;
static int failed;

static void ok(int cond, const char *what)
{
    if (cond) {
        passed++;
    }
    else {
        printf("FAIL %s\n", what);
        failed++;
    }
}

static int limbs_eq(const cc_unit *a, const cc_unit *b, size_t n)
{
    return memcmp(a, b, n * sizeof(cc_unit)) == 0;
}

int main(void)
{
    static cc_unit zero4[4] = {0, 0, 0, 0};
    static cc_unit one4[4] = {1, 0, 0, 0};
    static cc_unit low3[4] = {0, 0, 3, 0};
    static const cc_unit full4[4] = {1, 2, 3, 4};

    static const cc_unit add_a[4] = {0xffffffffffffffffULL, 0, 0xffffffffffffffffULL, 0};
    static const cc_unit add_b[4] = {1, 0, 0, 0};
    static const cc_unit add_r[4] = {0, 1, 0xffffffffffffffffULL, 0};
    static const cc_unit add2_a[2] = {0xffffffffffffffffULL, 0xffffffffffffffffULL};
    static const cc_unit add2_b[2] = {1, 0};
    static const cc_unit add2_r[2] = {0, 0};

    static const cc_unit sub_a[4] = {0, 0, 1, 0}; /* 2**128 */
    static const cc_unit sub_b[4] = {1, 0, 0, 0};
    static const cc_unit sub_r[4] = {0xffffffffffffffffULL, 0xffffffffffffffffULL, 0, 0};
    static const cc_unit sub2_a[4] = {0, 2, 0, 0};
    static const cc_unit sub2_r[4] = {0xffffffffffffffffULL, 1, 0, 0};
    static const cc_unit sub3_a[2] = {0, 0};
    static const cc_unit sub3_b[2] = {1, 0};
    static const cc_unit sub3_r[2] = {0xffffffffffffffffULL, 0xffffffffffffffffULL};

    static const cc_unit cmp_lo[3] = {1, 2, 3};
    static const cc_unit cmp_hi[3] = {1, 2, 4};
    static const cc_unit cmp_low[3] = {0, 2, 3};

    static const cc_unit cmp_n4[4] = {1, 0, 0, 0};
    static const cc_unit cmp_m2[2] = {2, 0};
    static const cc_unit cmp_w1[1] = {5};
    static const cc_unit cmp_w4[4] = {5, 0, 0, 0};

    /* 0x80 00 .. 00 00 01, 24 bytes, exactly three limbs, top bit set. */
    static const uint8_t rw_bytes[24] = {0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                         0,    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01};
    static const cc_unit rw_limbs[3] = {1, 0, 0x8000000000000000ULL};
    static const uint8_t rw_pad32[32] = {0, 0, 0, 0, 0, 0, 0, 0, 0x80, 0, 0, 0, 0, 0, 0, 0,
                                         0, 0, 0, 0, 0, 0, 0, 0, 0,    0, 0, 0, 0, 0, 0, 0x01};
    static const uint8_t short_bytes[3] = {0x01, 0x02, 0x03};
    static const cc_unit short_limbs[3] = {0x010203, 0, 0};
    static const uint8_t big_bytes[25] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09,
                                          0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12,
                                          0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19};

    static const cc_unit w1[1] = {0x1122334455667788ULL};
    static const uint8_t w1_bytes[8] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    static const uint8_t w1_low4[4] = {0x55, 0x66, 0x77, 0x88};

    static const cc_size nof_in[6] = {
        0, 1, sizeof(cc_unit), sizeof(cc_unit) + 1, 2 * sizeof(cc_unit), 2 * sizeof(cc_unit) + 1};
    static const cc_size nof_want[6] = {0, 1, 1, 2, 2, 3};

    static cc_unit r[4];
    static cc_unit bits[2];
    uint8_t out[32];
    cc_unit back[3];

    ok(ccn_n(4, zero4) == 0, "ccn_n zero");
    ok(ccn_n(4, one4) == 1, "ccn_n one limb");
    ok(ccn_n(4, low3) == 3, "ccn_n ignores the zero top limb");
    ok(ccn_n(4, full4) == 4, "ccn_n full");

    ccn_add(4, r, add_a, add_b);
    ok(limbs_eq(r, add_r, 4), "ccn_add carry across two limbs");
    ccn_add(2, r, add2_a, add2_b);
    ok(limbs_eq(r, add2_r, 2), "ccn_add drops the carry out of the top limb");

    ccn_sub(4, r, sub_a, sub_b);
    ok(limbs_eq(r, sub_r, 4), "ccn_sub borrow across two limbs");
    ccn_sub(4, r, sub2_a, sub_b);
    ok(limbs_eq(r, sub2_r, 4), "ccn_sub borrow from the next limb");
    ccn_sub(2, r, sub3_a, sub3_b);
    ok(limbs_eq(r, sub3_r, 2), "ccn_sub wraps below zero");
    ccn_sub(3, r, cmp_lo, cmp_lo);
    ok(ccn_zero(3, r), "ccn_sub equal values is zero");

    ok(ccn_cmp(3, cmp_lo, cmp_lo) == 0, "ccn_cmp equal");
    ok(ccn_cmp(3, cmp_lo, cmp_hi) == -1, "ccn_cmp differs in the top limb");
    ok(ccn_cmp(3, cmp_lo, cmp_low) == 1, "ccn_cmp differs in the low limb");

    ok(ccn_cmpn(4, cmp_n4, 2, cmp_m2) == -1, "ccn_cmpn wider and smaller");
    ok(ccn_cmpn(2, cmp_m2, 4, cmp_n4) == 1, "ccn_cmpn narrower and larger");
    ok(ccn_cmpn(4, cmp_w4, 1, cmp_w1) == 0, "ccn_cmpn ignores zero high limbs");

    ok(ccn_zero(4, zero4) == 1, "ccn_zero all zero");
    ok(ccn_zero(4, one4) == 0, "ccn_zero low limb");
    ok(ccn_zero(4, low3) == 0, "ccn_zero high limb");

    ccn_clear(4, r);
    r[0] = 0xffffffffffffffffULL;
    r[1] = 0xffffffffffffffffULL;
    ccn_clear(2, r);
    ok(r[0] == 0 && r[1] == 0, "ccn_clear");

    ok(ccn_read_uint(3, r, sizeof(rw_bytes), rw_bytes) == 0, "ccn_read_uint exact limbs");
    ok(limbs_eq(r, rw_limbs, 3), "ccn_read_uint value");
    ok(ccn_read_uint(3, r, sizeof(short_bytes), short_bytes) == 0, "ccn_read_uint short");
    ok(limbs_eq(r, short_limbs, 3), "ccn_read_uint zero-fills high limbs");
    ok(ccn_read_uint(3, r, 0, big_bytes) == 0 && ccn_zero(3, r), "ccn_read_uint empty");
    ok(ccn_read_uint(3, r, sizeof(big_bytes), big_bytes) == -1, "ccn_read_uint too wide");

    ccn_write_uint(3, rw_limbs, sizeof(rw_bytes), out);
    ok(memcmp(out, rw_bytes, sizeof(rw_bytes)) == 0, "ccn_write_uint exact");
    ccn_write_uint(3, rw_limbs, sizeof(rw_pad32), out);
    ok(memcmp(out, rw_pad32, sizeof(rw_pad32)) == 0, "ccn_write_uint pads on the left");
    ccn_write_uint(1, w1, sizeof(w1_bytes), out);
    ok(memcmp(out, w1_bytes, sizeof(w1_bytes)) == 0, "ccn_write_uint one limb");
    ccn_write_uint(1, w1, sizeof(w1_low4), out);
    ok(memcmp(out, w1_low4, sizeof(w1_low4)) == 0, "ccn_write_uint truncates to low bytes");
    ccn_write_uint(3, rw_limbs, sizeof(rw_bytes), out);
    ok(ccn_read_uint(3, back, sizeof(rw_bytes), out) == 0 && limbs_eq(back, rw_limbs, 3),
       "read/write round trip");

    for (size_t i = 0; i < 6; i++) {
        ok(ccn_nof_size(nof_in[i]) == nof_want[i], "ccn_nof_size");
        ok(ccn_nof_sizeof(nof_in[i]) == nof_want[i], "ccn_nof_sizeof");
    }

    bits[0] = 0;
    bits[1] = 0;
    ccn_set_bit(bits, 0);
    ccn_set_bit(bits, 63);
    ccn_set_bit(bits, 64);
    ccn_set_bit(bits, 127);
    ok(bits[0] == 0x8000000000000001ULL, "ccn_set_bit low limb");
    ok(bits[1] == 0x8000000000000001ULL, "ccn_set_bit high limb");

    printf("libcc_kext_ccn: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
