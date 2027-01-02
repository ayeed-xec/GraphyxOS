/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The operations of the random test in events_check.c, chosen by libFuzzer: jobs that come, go,
 * start and end, and their requests, some with an allocation that fails. Each is compared with
 * the model there.
 */

#include "check.h"

#include <stdint.h>
#include <stdlib.h>

int checks;
int failures;

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    /* Counted for each input: over a long run the sum does not fit. */
    checks = 0;
    run_events_input(data, size);
    if (failures != 0) {
        fflush(stdout);
        abort();
    }
    return 0;
}
