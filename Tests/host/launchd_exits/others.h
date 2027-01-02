/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LAUNCHD_EXITS_OTHERS_H
#define LAUNCHD_EXITS_OTHERS_H

#include <sys/types.h>

struct log;

struct others {
    pid_t state_program;  /* launchd_state: its end is no job's */
    struct log *mach_log; /* what the Mach part was given */
};

extern struct others others;

#endif
