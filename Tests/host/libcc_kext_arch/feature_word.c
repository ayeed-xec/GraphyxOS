/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Hosted aarch64 only: asks the shared CPU probe (src/cpu/probe.c) what this
 * machine offers and fails when it finds nothing. A zero feature word turns
 * every accelerator in the library back into the scalar oracle, which is the
 * defect this driver exists to catch; the value is printed so a failure names
 * the word it saw.
 */

#include <stdio.h>

#include "cc_cpu.h"

int main(void)
{
    uint32_t have = cc_cpu_features()->have;

    if (have == 0) {
        printf("feature word 0x%08x\n", (unsigned)have);
        return 1;
    }
    return 0;
}
