/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef CHECK_H
#define CHECK_H

#include <stdbool.h>
#include <stdio.h>

static unsigned long checks, failures;

#define CHECK(condition) check((condition), __FILE__, __LINE__, #condition)

static void check(bool good, const char *file, int line, const char *what)
{
    checks++;
    if (!good && ++failures <= 20)
        fprintf(stderr, "FAIL %s:%d: %s\n", file, line, what);
}

static int finish(const char *name)
{
    printf("%s: %lu checks, %lu failed\n", name, checks, failures);
    return failures > 0;
}

#endif
