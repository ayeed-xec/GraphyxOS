/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * sandbox_check() for GRAPHYX, which has no sandbox subsystem: nothing is
 * blocked, so every check returns 0 (allowed). Docs/spec/sandbox-private.md.
 */
#include <sandbox/private.h>

int sandbox_check(int pid, const char *operation, enum sandbox_filter_type type, ...)
{
    (void)pid;
    (void)operation;
    (void)type;
    return 0;
}
