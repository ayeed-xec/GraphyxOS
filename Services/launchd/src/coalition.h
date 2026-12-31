/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * One resource coalition for each run of a job, so that the kernel counts its processes
 * together and launchd can find what the job left behind (Docs/spec/launchd.md, "Coalitions").
 */

#ifndef LAUNCHD_COALITION_H
#define LAUNCHD_COALITION_H

#include "map.h"
#include "timer.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

struct runtime;
struct service;

/* Those of ended jobs whose last process is still there. */
struct coalitions {
    struct coalition *first;
    struct coalition **end;
    size_t count;
    struct timer timer;
    bool unsupported; /* the kernel said so once: never asked again */
};

/*
 * Before the spawn: makes one and puts its id into svc->coalition. Without one (no memory,
 * no support) the job runs in launchd's own, id 0, and that is logged once.
 */
void coalition_begin(struct runtime *rt, struct service *svc);
/* After the process of the job ended, or its spawn failed: closes it and gives it back when
 * it is empty. Never fails: what cannot be given back now is tried again. */
void coalition_end(struct runtime *rt, struct service *svc, uint64_t now_ms);
void coalition_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms);
void coalition_free(struct runtime *rt);

#endif /* LAUNCHD_COALITION_H */
