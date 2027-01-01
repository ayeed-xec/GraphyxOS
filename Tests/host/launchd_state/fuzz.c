/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* libFuzzer entry for the file that overrides_loaded takes; run.sh says how to run it. */

#include "check.h"

#include <stdlib.h>

int checks;
int failures;

void check_failed(const char *file, int line, const char *what)
{
    fprintf(stderr, "%s:%d: failed: %s\n", file, line, what);
    abort();
}

uint32_t next_random(uint32_t *seed)
{
    return ++*seed;
}

int LLVMFuzzerTestOneInput(const unsigned char *bytes, size_t length);

int LLVMFuzzerTestOneInput(const unsigned char *bytes, size_t length)
{
    overrides_round_trip(bytes, length);
    return 0;
}
