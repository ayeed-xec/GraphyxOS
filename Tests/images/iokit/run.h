// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Runs a command-line tool and keeps what it printed.

#ifndef RUN_H
#define RUN_H

#include <stddef.h>
#include <sys/types.h>

struct ran {
    char *out; // ends with a zero
    size_t length;
    int status; // exit status, or -1 if a signal ended it
};

pid_t start(const char *const argv[], int *from); // from: the other end of its output
struct ran finish(pid_t child, int from);
struct ran run(const char *const argv[]);
int occurrences(const char *in, const char *of);
#define RUN(...) run((const char *const[]){__VA_ARGS__, NULL})

#endif
