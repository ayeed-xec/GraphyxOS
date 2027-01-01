/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host suite for the enabled and disabled state of launchd: overrides.c against a
 * model, state_file.c on a disk in memory whose power is cut, and launchd_state as a
 * process on real files. Arguments: launchd_state and the directory it was built for.
 */

#include "check.h"

int checks;
int failures;

void check_failed(const char *file, int line, const char *what)
{
    if (++failures <= FAILURES_SHOWN) {
        printf("%s:%d: failed: %s\n", file, line, what);
    }
}

uint32_t next_random(uint32_t *seed)
{
    *seed ^= *seed << 13;
    *seed ^= *seed >> 17;
    *seed ^= *seed << 5;
    return *seed;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: check <launchd_state> <directory>\n");
        return 2;
    }
    run_overrides_tests();
    printf("overrides: %d checks, %d failed\n", checks, failures);
    run_file_tests();
    printf("with state_file: %d checks, %d failed\n", checks, failures);
    run_program_tests(argv[1], argv[2]);
    printf("launchd_state: %d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
