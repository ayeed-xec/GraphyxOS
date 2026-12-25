/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room definition of the os/thread_self_restrict.h API (ADR-102). No
 * pinned tree carries Apple's implementation; GRAPHYX does not implement
 * per-thread RWX restriction, so support is reported as false and the to_rx
 * and to_rw transitions do nothing. pthread.c is the only caller and is
 * force-included with this file, so the symbols are defined once.
 */
int os_thread_self_restrict_rwx_is_supported(void)
{
    return 0;
}

void os_thread_self_restrict_rwx_to_rx(void) {}

void os_thread_self_restrict_rwx_to_rw(void) {}
