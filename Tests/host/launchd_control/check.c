/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* check [--seeds <directory>] */

#include "control_check.h"

#include <string.h>

int checks;
int failures;

int main(int argc, char **argv)
{
    if (argc == 3 && strcmp(argv[1], "--seeds") == 0) {
        write_seeds(argv[2]);
        return 0;
    }
    run_wire_tests();
    run_request_tests();
    run_waiting_tests();
    printf("launchd_control: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
