/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The library's heap, counted: run.sh compiles the library with these names. */

#ifndef COUNTED_H
#define COUNTED_H

#include <stdbool.h>
#include <stddef.h>

void *counted_malloc(size_t size);
void *counted_calloc(size_t count, size_t size);
void *counted_realloc(void *memory, size_t size);
char *counted_strdup(const char *string);
int counted_posix_memalign(void **memory, size_t alignment, size_t size);
void counted_free(void *memory);
/* In this thread no allocation fails, and none counts towards the one that is to fail. */
void counted_exempt(bool is);
/* Blocks that the library has and has not freed. */
long counted_live(void);

#endif /* COUNTED_H */
