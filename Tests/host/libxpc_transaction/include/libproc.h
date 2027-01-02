/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef TRANSACTION_LIBPROC_H
#define TRANSACTION_LIBPROC_H

#include_next <libproc.h>

#include <stdbool.h>
#include <sys/types.h>

int proc_track_dirty(pid_t pid, uint32_t flags);
int proc_set_dirty(pid_t pid, bool dirty);
/* Of <unistd.h> on a Mac. */
int issetugid(void);

#endif
