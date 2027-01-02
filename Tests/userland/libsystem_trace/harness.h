/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 The GRAPHYX Authors
 *
 * What harness.c records of each message, and the check both files use.
 */

#ifndef HARNESS_H
#define HARNESS_H

#include <os/log.h>
#include <stdio.h>

extern char last_subsystem[256];
extern char last_message[4096];
extern int last_subsystem_null;
extern int sent;
extern int last_type;
extern int failures;

void reset(void);
void signposts(os_log_t log);

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

#endif /* HARNESS_H */
