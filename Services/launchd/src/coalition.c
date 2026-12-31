/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "launchd.h"

void coalition_begin(struct runtime *rt, struct service *svc)
{
    (void)rt;
    svc->coalition = 0;
}

void coalition_end(struct runtime *rt, struct service *svc, uint64_t now_ms)
{
    (void)rt;
    (void)now_ms;
    svc->coalition = 0;
}

void coalition_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms)
{
    (void)rt;
    (void)timer;
    (void)now_ms;
}

void coalition_free(struct runtime *rt)
{
    (void)rt;
}
