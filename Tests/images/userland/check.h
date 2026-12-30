/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef CHECK_H
#define CHECK_H

#include <stdio.h>

static int checks;
static int failures;

/* The condition may have commas outside parentheses, as a message with several arguments has. */
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(__VA_ARGS__)) {                                                                      \
            failures++;                                                                            \
            printf("%s:%d: failed: %s\n", __FILE_NAME__, __LINE__, #__VA_ARGS__);                  \
        }                                                                                          \
    } while (0)

static inline int finish(const char *name)
{
    printf("%s: %d checks, %d failed\n", name, checks, failures);
    return failures != 0;
}

#endif
