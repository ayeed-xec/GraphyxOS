// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Allocations that fail when the suite says so. The linker sends every malloc, calloc and
// realloc of the program's own objects through these (--wrap); the C library's own
// allocations, such as the buffer of stdout, do not pass here.

#ifndef APPKIT_PASTEBOARD_FAILING_H
#define APPKIT_PASTEBOARD_FAILING_H

#include <stdbool.h>
#include <stddef.h>

extern long failing_countdown; // the allocation that brings it to 0 fails; below 1: none does
extern bool failing_happened;  // one did, since the suite last set this to false

void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);
void *__real_realloc(void *old, size_t size);
void *__wrap_malloc(size_t size);
void *__wrap_calloc(size_t count, size_t size);
void *__wrap_realloc(void *old, size_t size);

#endif
