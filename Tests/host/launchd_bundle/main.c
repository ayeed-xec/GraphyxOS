/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* check <fuzz ms> <fuzz seed> [<empty directory> <service program>] */

#include "suite.h"

#include <stdlib.h>

int checks;
int failures;

int main(int argc, char **argv)
{
    if (argc != 3 && argc != 5) {
        fprintf(stderr, "usage: check <fuzz ms> <fuzz seed> [<directory> <service>]\n");
        return 2;
    }
    run_bundle_tests();
    run_bundle_fuzzer((unsigned)strtoul(argv[1], NULL, 10), (unsigned)strtoul(argv[2], NULL, 10));
    if (argc == 5) {
        run_proxy_tests(argv[3], argv[4]);
    }
    printf("launchd_bundle: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
