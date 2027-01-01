/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* glibc's ut_tv is no struct timeval, as POSIX and the programs have it. */

#ifndef MODEL_UTMPX_H
#define MODEL_UTMPX_H

#include <sys/time.h>

#define SHUTDOWN_TIME 11

struct utmpx {
    short ut_type;
    struct timeval ut_tv;
};

struct utmpx *pututxline(const struct utmpx *entry);

#endif
