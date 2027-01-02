/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host suite for the watched paths of launchd: watch_paths.c on a file system in memory that
 * changes between any two of its steps, watch.c on the fake platform, the two together, and
 * launchd_watch as a process on real files. Arguments: launchd_watch and an empty directory.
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
        fprintf(stderr, "usage: check <launchd_watch> <directory>\n");
        return 2;
    }
    run_paths_tests();
    printf("watch_paths: %d checks, %d failed\n", checks, failures);
    run_model_tests();
    printf("with the model: %d checks, %d failed\n", checks, failures);
    run_side_tests();
    printf("with watch: %d checks, %d failed\n", checks, failures);
    run_both_tests();
    printf("with both: %d checks, %d failed\n", checks, failures);
    run_program_tests(argv[1], argv[2]);
    printf("launchd_watch: %d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
