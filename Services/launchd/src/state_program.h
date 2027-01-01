/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * One run of /usr/libexec/launchd_state (its arguments and exit status are in
 * launchd_state.c), without waiting for it: part of posix.c's platform.
 */

#ifndef LAUNCHD_STATE_PROGRAM_H
#define LAUNCHD_STATE_PROGRAM_H

#include "platform.h"

#include <sys/event.h>

int state_program_start(int kq, const struct alloc *mem, const struct state_request *request);
/* These two return true when the event or the process was the program's. */
bool state_program_event(const struct kevent *event);
bool state_program_reaped(pid_t pid, int status);
int state_program_result(struct state_result *result);
void state_program_cancel(void);

#endif
