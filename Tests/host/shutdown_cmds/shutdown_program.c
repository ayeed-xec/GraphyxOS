/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* shutdown.c of system_cmds with its patches, and with the calls of fakes.h. */

#include "fakes.h"

#define main shutdown_main
#include "shutdown/shutdown.c"

void shutdown_parse_time(char *argument, time_t *found, time_t *when)
{
    getoffset(argument);
    *found = offset;
    *when = shuttime;
}
