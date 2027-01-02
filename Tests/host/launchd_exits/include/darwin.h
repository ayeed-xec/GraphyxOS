/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Names that Linux does not have, with values that it takes and that change nothing. */

#ifndef MODEL_DARWIN_H
#define MODEL_DARWIN_H

#include <fcntl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define CLOCK_UPTIME_RAW CLOCK_MONOTONIC
#define SO_NOSIGPIPE SO_KEEPALIVE
#define VQ_MOUNT 0x0008

/* No test may signal, reap or look at a process of the machine that it runs on. */
#define kill model_kill
#define waitid model_waitid
#define waitpid model_waitpid
/* Nor may launchd take the test's output for its console. */
#define open(...) model_open(__VA_ARGS__)
#define dup2 model_dup2

int model_open(const char *path, int flags, ...);
int model_dup2(int from, int to);

#endif
