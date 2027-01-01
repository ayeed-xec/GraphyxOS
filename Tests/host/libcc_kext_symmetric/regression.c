/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Runs Apple's published CCRegression programs for the symmetric ciphers, as
 * they are, over the published CommonCryptor.c and our corecrypto.
 */

#include <stdio.h>
#include <string.h>

#include <CommonCrypto/CommonRandom.h>

#include "testmore.h"

/* A repeatable generator: a failure has to come back on the next run. */
CCRNGStatus CCRandomGenerateBytes(void *bytes, size_t count)
{
    static uint64_t state = 0x9e3779b97f4a7c15ULL;
    uint8_t *p = (uint8_t *)bytes;

    for (size_t i = 0; i < count; i++) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        p[i] = (uint8_t)(state >> 32);
    }
    return kCCSuccess;
}

int timingsafe_bcmp(const void *b1, const void *b2, size_t n)
{
    return cc_cmp_safe(n, b1, b2);
}

/* clang-format off */
#define PROGRAM(program)                                                                           \
    {                                                                                              \
        .name = #program, .entry = program                                                         \
    }
/* clang-format on */

static struct one_test_s programs[] = {
    PROGRAM(CommonCryptoSymECB),       PROGRAM(CommonCryptoSymCBC),
    PROGRAM(CommonCryptoSymOFB),       PROGRAM(CommonCryptoSymCFB),
    PROGRAM(CommonCryptoSymCTR),       PROGRAM(CommonCryptoSymGCM),
    PROGRAM(CommonCryptoSymCCM),       PROGRAM(CommonCryptoSymXTS),
    PROGRAM(CommonCryptoSymRC2),       PROGRAM(CommonCryptoSymRegression),
    PROGRAM(CommonCryptoSymOffset),    PROGRAM(CommonCryptoSymZeroLength),
    PROGRAM(CommonCryptoOutputLength), PROGRAM(CommonCryptoNoPad),
    PROGRAM(CommonCryptoCTSPadding),   PROGRAM(CommonCryptoReset),
    PROGRAM(CommonCryptoWithData),     PROGRAM(CommonCryptoBlowfish),
};

int main(int argc, char *const *argv)
{
    int ran = 0, failed = 0, short_of_plan = 0;

    for (size_t i = 0; i < sizeof(programs) / sizeof(programs[0]); i++) {
        struct one_test_s *program = &programs[i];

        run_one_test(program, argc, argv);
        printf("%-28s %6d ran %6d planned %4d failed\n", program->name, program->actual_tests,
               program->planned_tests, program->failed_tests);
        ran += program->actual_tests;
        failed += program->failed_tests;
        short_of_plan += program->actual_tests < program->planned_tests;
    }
    printf("commoncrypto regression: %d passed, %d failed, %d programs short of their plan\n",
           ran - failed, failed, short_of_plan);
    return failed != 0 || short_of_plan != 0;
}
