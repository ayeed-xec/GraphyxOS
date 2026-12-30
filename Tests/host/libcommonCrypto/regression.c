/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Runs Apple's published CCRegression programs, as they are, over the whole
 * published CommonCrypto and our corecrypto. CommonCollabKeyGen is the one that
 * is missing: it needs ccckg2, which has no public specification.
 */

#include <stdio.h>
#include <string.h>

#include "testmore.h"

#define ONE_TEST(program) int program(int argc, char *const *argv);
#define CommonCollabKeyGen(...) not_built(void)
#include "testlistInc.h"
#undef CommonCollabKeyGen
#undef ONE_TEST

#define ONE_TEST(program) {.name = #program, .entry = program},
#define CommonCollabKeyGen NULL
static struct one_test_s programs[] = {
#include "testlistInc.h"
};

int main(int argc, char *const *argv)
{
    int ran = 0, failed = 0, off_plan = 0;

    for (size_t i = 0; i < sizeof(programs) / sizeof(programs[0]); i++) {
        struct one_test_s *program = &programs[i];

        if (program->entry == NULL || (argc > 1 && strcmp(argv[1], program->name) != 0)) {
            continue;
        }
        run_one_test(program, argc, argv);
        printf("%-32s %8d ran %8d planned %4d failed\n", program->name, program->actual_tests,
               program->planned_tests, program->failed_tests);
        ran += program->actual_tests;
        failed += program->failed_tests;
        off_plan += program->actual_tests != program->planned_tests;
    }
    printf("regression: %d passed, %d failed, %d programs off their plan\n", ran - failed, failed,
           off_plan);
    return failed != 0;
}
