/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "launchd.h"

#include <errno.h>

int shutdown_begin(struct runtime *rt, enum shutdown_mode mode, uint64_t now_ms)
{
    (void)rt;
    (void)mode;
    (void)now_ms;
    return ENOTSUP;
}

void shutdown_turn(struct runtime *rt, uint64_t now_ms)
{
    (void)rt;
    (void)now_ms;
}

void shutdown_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms)
{
    (void)rt;
    (void)timer;
    (void)now_ms;
}

bool shutdown_reaped(struct runtime *rt, pid_t pid, int status, uint64_t now_ms)
{
    (void)rt;
    (void)pid;
    (void)status;
    (void)now_ms;
    return false;
}

bool shutdown_helper_ready(struct runtime *rt, int channel, uint64_t now_ms)
{
    (void)rt;
    (void)channel;
    (void)now_ms;
    return false;
}

const char *shutdown_state_name(enum shutdown_state state)
{
    (void)state;
    return "";
}
