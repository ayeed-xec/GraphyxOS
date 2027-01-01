/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* How the jobs that test launchd report, wait and run programs. */

#ifndef LAUNCHD_TEST_H
#define LAUNCHD_TEST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* No check needs this long; it only turns a hang into a line of the log. */
#define WAIT_SECONDS 300

/* Stands at the front of each line. */
extern const char *test_name;

void say(const char *format, ...) __attribute__((format(printf, 1, 2)));
/* Unless ok: a line that ends in FAIL, the marker that ends the whole test, and exit. */
void check(bool ok, const char *format, ...) __attribute__((format(printf, 2, 3)));
void wait_marker(const char *marker);
uint64_t now_us(void);
/* Starts a program with its output in a pipe; read_and_reap reads that to the end. */
pid_t spawn_piped(const char *path, char *const *arguments, char *const *environment, int *from);
/* The status of waitpid. */
int read_and_reap(pid_t pid, int from, char *text, size_t size);

#endif
