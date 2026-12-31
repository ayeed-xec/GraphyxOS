/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Deadlines, earliest first. A timer lives inside the object it belongs to, so
 * arming one never allocates and cannot fail: a job that waits for its throttle
 * or a stop that waits for its SIGKILL is never forgotten for want of memory.
 */

#ifndef LAUNCHD_TIMER_H
#define LAUNCHD_TIMER_H

#include <stdbool.h>
#include <stdint.h>

/* All zero is a timer that is not armed. */
struct timer {
    struct timer *child;    /* the first of the timers due no earlier */
    struct timer *next;     /* the next with the same parent */
    struct timer *previous; /* the one before it, or the parent */
    uint64_t deadline_ms;
    int event; /* what the owner makes of it */
    bool armed;
};

/* A pairing heap. All zero is an empty one. */
struct timer_heap {
    struct timer *first; /* the earliest, or NULL */
};

/* Arms the timer, or moves one that is armed. */
void timer_arm(struct timer_heap *heap, struct timer *timer, uint64_t deadline_ms);
void timer_disarm(struct timer_heap *heap, struct timer *timer);

#endif
