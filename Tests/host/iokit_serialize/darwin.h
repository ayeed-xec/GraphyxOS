// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What Apple's files expect of Darwin's headers and glibc's lack.
#pragma once
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define FALSE 0
#define TRUE 1
#define __unused __attribute__((unused))

static inline void *reallocf(void *p, size_t size)
{
    void *grown = realloc(p, size);
    if (!grown)
        free(p);
    return grown;
}
