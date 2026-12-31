// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "testing.h"

#include <stdio.h>
#include <stdlib.h>

unsigned long checks;
unsigned long failures;
long alloc_countdown = -1;
bool alloc_failed;

void check_failed(const char *file, int line, const char *what)
{
    failures++;
    fprintf(stderr, "FAIL %s:%d: %s\n", file, line, what);
#ifdef STOP_AT_FAILURE
    abort();
#endif
}

static bool alloc_refused(void)
{
    if (alloc_countdown < 0)
        return false;
    if (alloc_countdown > 0 && --alloc_countdown > 0)
        return false;
    alloc_countdown = -1;
    alloc_failed = true;
    return true;
}

void *__real_calloc(size_t count, size_t size);
void *__wrap_malloc(size_t size);
void *__wrap_calloc(size_t count, size_t size);
void *__wrap_realloc(void *old, size_t size);

void *__wrap_malloc(size_t size)
{
    return alloc_refused() ? NULL : __real_malloc(size);
}

void *__wrap_calloc(size_t count, size_t size)
{
    return alloc_refused() ? NULL : __real_calloc(count, size);
}

void *__wrap_realloc(void *old, size_t size)
{
    return alloc_refused() ? NULL : __real_realloc(old, size);
}
