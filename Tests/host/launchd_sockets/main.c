/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "check.h"

#include <signal.h>

int checks;
int failures;

int main(int argc, char **argv)
{
    if (argc != 3) {
        (void)fprintf(stderr, "usage: check <launchd_sockets> <directory>\n");
        return 2;
    }
    (void)signal(SIGPIPE, SIG_IGN);
    run_wire_tests();
    run_parse_tests();
    run_engine_tests();
    run_program_tests(argv[1], argv[2]);
    run_place_tests(argv[2]);
    run_helper_tests(argv[2]);
    printf("launchd_sockets: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
