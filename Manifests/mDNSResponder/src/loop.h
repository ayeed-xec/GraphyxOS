/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * One queue of events for the whole program: descriptors, signals and deadlines. All of it
 * happens on one thread, and nothing called from here may wait.
 */

#ifndef LOOP_H
#define LOOP_H

#include <stdbool.h>
#include <stdint.h>

#include "system.h"

struct watch;

bool loop_open(void);
/* Forgets all that is still watched; the descriptors stay open. */
void loop_close(void);

/* Calls <ready> while there is something to read, or room to write, at <fd>. NULL: no room. */
struct watch *loop_watch(int fd, unsigned what, void (*ready)(int fd, void *context),
                         void *context);
bool loop_change(struct watch *watch, unsigned what);
/* <ready> is not called again, also not for what has happened already. Before the close of fd. */
void loop_forget(struct watch *watch);

bool loop_signal(int signal, void (*arrived)(int signal));

/* One deadline. It lives with its owner; all zeros is one that is not set. */
struct timer {
    struct timer *next;
    int64_t at;
    void (*due)(void *context);
    void *context;
    bool set;
};

void timer_set(struct timer *timer, int64_t at);
void timer_clear(struct timer *timer);

/* Waits for the next event or deadline, at most <ms>, and does all that is there. */
void loop_turn(int64_t ms);

#endif
