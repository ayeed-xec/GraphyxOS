/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "activity.h"

#include <errno.h>

int activity_set(struct runtime *rt, const struct activity_caller *caller, const char *name,
                 const struct activity_criteria *criteria)
{
    (void)rt;
    (void)caller;
    (void)name;
    (void)criteria;
    return ENOTSUP;
}

int activity_unset(struct runtime *rt, const struct activity_caller *caller, const char *name)
{
    (void)rt;
    (void)caller;
    (void)name;
    return ENOTSUP;
}

int activity_report(struct runtime *rt, const struct activity_caller *caller, const char *name,
                    enum activity_state state)
{
    (void)rt;
    (void)caller;
    (void)name;
    (void)state;
    return ENOTSUP;
}

int activity_get(struct runtime *rt, const struct activity_caller *caller, const char *name,
                 struct activity_criteria *criteria, enum activity_state *state)
{
    (void)rt;
    (void)caller;
    (void)name;
    (void)criteria;
    (void)state;
    return ENOTSUP;
}

int activity_wait(struct runtime *rt, const struct activity_caller *caller,
                  struct activity_waiter *waiter)
{
    (void)rt;
    (void)caller;
    (void)waiter;
    return ENOTSUP;
}

void activity_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms)
{
    (void)rt;
    (void)timer;
    (void)now_ms;
}

void activity_clock_changed(struct runtime *rt)
{
    (void)rt;
}

void activity_service_changed(struct runtime *rt, struct service *svc)
{
    (void)rt;
    (void)svc;
}

void activity_service_gone(struct runtime *rt, struct service *svc)
{
    (void)rt;
    (void)svc;
}

void activity_process_gone(struct runtime *rt, pid_t pid)
{
    (void)rt;
    (void)pid;
}

void activity_free(struct runtime *rt)
{
    (void)rt;
}
