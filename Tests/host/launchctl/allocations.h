/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Included before each source of launchctl, so that each of its allocations can fail. */

#ifndef ALLOCATIONS_H
#define ALLOCATIONS_H

#include <stdlib.h>
#include <string.h>

void *test_malloc(size_t size);
void *test_calloc(size_t count, size_t size);
void *test_realloc(void *memory, size_t size);
char *test_strdup(const char *string);

#undef strdup
#define malloc test_malloc
#define calloc test_calloc
#define realloc test_realloc
#define strdup test_strdup

#endif
