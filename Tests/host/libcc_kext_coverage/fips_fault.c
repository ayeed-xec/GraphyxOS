/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Coverage-only driver for the FIPS self-tests' failure branches. The
 * CCFIPS_FAULT_INJECTION seam counts every expected-output comparison as the
 * POSTs run, then makes each one report a mismatch in turn: a comparison that
 * stops being reachable, or a POST that does not report the fault, fails here.
 */

#include "cc_fips_fault.h"
#include <corecrypto/cc_fips.h>
#include <stdio.h>

int main(void)
{
    int sites, i;

    if (ccfips_post() != 0 || ccfips_last_failure() != NULL) {
        fprintf(stderr, "fips_fault: the clean POST already fails: %s\n",
                ccfips_last_failure() ? ccfips_last_failure() : "?");
        return 1;
    }

    /* Discover the reachable comparisons: target i breaks comparison i, and a
     * target past the last one leaves the POST clean. */
    sites = 0;
    for (;;) {
        ccfips_fault_reset(sites + 1);
        if (ccfips_post() == 0) {
            break;
        }
        sites++;
    }
    if (sites < 10) {
        fprintf(stderr, "fips_fault: only %d comparisons counted, the seam is not wired\n", sites);
        return 1;
    }
    ccfips_fault_reset(0);

    /* The malformed inputs each verdict helper has to reject. */
    {
        static const char *len_bad[] = {"", "0", "abc"};
        static const char *hex_bad[] = {"0011zz", "0G1122", "00112-"};
        static const unsigned char good[4] = {0x01, 0x23, 0x45, 0x67};
        static const unsigned char bad[4] = {0x01, 0x23, 0x45, 0x68};
        char out[16];
        size_t k;
        int ok;

        ok = ccfips_test_decode_hex(out, "00112233445566778899aabbccddeeff", 16) == 0;
        ok = ok && ccfips_test_decode_hex(out, "0123ABCD", 4) == 0;
        for (k = 0; k < sizeof len_bad / sizeof len_bad[0]; k++) {
            ok = ok && ccfips_test_decode_hex(out, len_bad[k], 3) == -1;
        }
        for (k = 0; k < sizeof hex_bad / sizeof hex_bad[0]; k++) {
            ok = ok && ccfips_test_decode_hex(out, hex_bad[k], 3) == -1;
            ok = ok && ccfips_test_matches_hex(good, hex_bad[k]) == 0;
        }
        ok = ok && ccfips_test_matches_hex(good, "0") == 0;
        ok = ok && ccfips_test_matches_hex(good, "01234567") == 1;
        ok = ok && ccfips_test_matches_hex(bad, "01234567") == 0;
        if (!ok) {
            fprintf(stderr, "fips_fault: a verdict helper accepted a malformed input\n");
            return 1;
        }
    }

    /* One fault per comparison, in run order. */
    for (i = 1; i <= sites; i++) {
        ccfips_fault_reset(i);
        if (ccfips_post() == 0 || ccfips_last_failure() == NULL) {
            fprintf(stderr, "fips_fault: fault %d of %d was not reported\n", i, sites);
            return 1;
        }
        if (ccfips_fault_sites() < i) {
            fprintf(stderr, "fips_fault: fault %d stopped the count early\n", i);
            return 1;
        }
    }

    printf("fips_fault: %d comparisons, each reports its fault\n", sites);
    return 0;
}
