/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "watch.h"

#include <errno.h>

int watch_add(struct runtime *rt, struct watch *watch, uid_t uid, enum watch_kind kind,
              const char *path, watch_changed *changed, void *owner)
{
    (void)rt;
    (void)watch;
    (void)uid;
    (void)kind;
    (void)path;
    (void)changed;
    (void)owner;
    return ENOTSUP;
}

void watch_remove(struct runtime *rt, struct watch *watch)
{
    (void)rt;
    (void)watch;
}

bool watch_ready(struct runtime *rt, int channel, uint64_t now_ms)
{
    (void)rt;
    (void)channel;
    (void)now_ms;
    return false;
}

void watch_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms)
{
    (void)rt;
    (void)timer;
    (void)now_ms;
}

bool watch_reaped(struct runtime *rt, pid_t pid, uint64_t now_ms)
{
    (void)rt;
    (void)pid;
    (void)now_ms;
    return false;
}

void watch_stop(struct runtime *rt)
{
    (void)rt;
}

void watch_free(struct runtime *rt)
{
    (void)rt;
}
