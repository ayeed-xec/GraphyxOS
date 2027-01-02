/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Not a reader and not a test of one: an example that fails on purpose. It is the target
 * selftest-finding of Tests/host/fuzz-targets.txt, with which the fuzz workflow is tried on the
 * runner: a finding must reach neither the log nor an artifact, and must come back in a replay
 * (ADR-881). It gives up on an input that begins with the four letters below, which a fuzzer
 * finds within seconds.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size >= 4 && memcmp(data, "FUZZ", 4) == 0)
        abort();
    return 0;
}
