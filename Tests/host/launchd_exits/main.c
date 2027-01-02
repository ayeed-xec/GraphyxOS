/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "suite.h"

#include <unistd.h>

int checks;
int failures;

int main(void)
{
    (void)alarm(60); /* a read that nobody answers */
    run_exits_tests();
    run_coalition_tests();
    run_posix_tests();
    printf("launchd_exits: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
