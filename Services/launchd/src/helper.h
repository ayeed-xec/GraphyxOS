/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The programs that launchd talks to without waiting for them: the helper functions of
 * posix.c's platform (platform.h has what they do). A channel is launchd's end of a pair of
 * sockets.
 */

#ifndef LAUNCHD_HELPER_H
#define LAUNCHD_HELPER_H

#include "alloc.h"

#include <stdbool.h>
#include <stddef.h>
#include <sys/event.h>
#include <sys/types.h>

#define HELPER_DESCRIPTOR 3 /* of the program */

/* The kqueue is that of every later call, too. */
int helper_start(int kq, const struct alloc *mem, const char *name, uid_t uid, int *channel,
                 pid_t *pid);
/* True when the event was of a channel: then helper_next_ready may have something. */
bool helper_event(const struct kevent *event);

/* These four go into struct platform as they are; ctx is not used. */
int helper_send(void *ctx, int channel, const void *bytes, size_t length, size_t *sent);
int helper_receive(void *ctx, int channel, void *bytes, size_t cap, size_t *length,
                   int *descriptors, size_t *count);
void helper_close(void *ctx, int channel);
int helper_next_ready(void *ctx, int *channel);

#endif
