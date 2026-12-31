// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What the suites of both ends of the protocol share: checks that are counted, and allocations
// that fail when a test says so.

#ifndef TESTING_H
#define TESTING_H

#include <stdbool.h>
#include <stddef.h>

extern unsigned long checks;
extern unsigned long failures;
void check_failed(const char *file, int line, const char *what);

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition))                                                                          \
            check_failed(__FILE__, __LINE__, #condition);                                          \
    } while (0)

// The linker sends every allocation of the server through these (--wrap).
void *__real_malloc(size_t size);
void *__real_realloc(void *old, size_t size);
extern long alloc_countdown; // the allocation that brings it to 0 fails; negative: none does
extern bool alloc_failed;    // one did

#endif
