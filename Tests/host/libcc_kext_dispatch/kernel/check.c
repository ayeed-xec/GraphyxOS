/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "cc_cpu.h"

#include <stdio.h>

int main(void)
{
    if (cc_cpu_features()->have != 0) {
        printf("FAIL: a kernel build reports vector features\n");
        return 1;
    }
    printf("kernel build: no vector features\n");
    return 0;
}
