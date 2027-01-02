/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "loop.h"

#include <signal.h>
#include <stdlib.h>
#include <unistd.h>

struct watch {
    void (*ready)(int fd, void *context); /* NULL once it is forgotten */
    void *context;
    struct watch *next, **place; /* in the list of all, or of the forgotten ones */
    int fd;
    unsigned what;
};

enum { EVENTS = 64 };

static int queue = -1;
static struct watch *watches, *forgotten;
static struct timer *timers; /* the next one first */
static void (*signals[NSIG])(int signal);

bool loop_open(void)
{
    queue = system_events();
    return queue >= 0;
}

static void put(struct watch **list, struct watch *watch)
{
    watch->next = *list;
    watch->place = list;
    if (*list != NULL)
        (*list)->place = &watch->next;
    *list = watch;
}

static void free_forgotten(void)
{
    while (forgotten != NULL) {
        struct watch *watch = forgotten;

        forgotten = watch->next;
        free(watch);
    }
}

void loop_close(void)
{
    while (watches != NULL)
        loop_forget(watches);
    free_forgotten();
    close(queue);
    queue = -1;
}

/* ---- descriptors ---- */

struct watch *loop_watch(int fd, unsigned what, void (*ready)(int fd, void *context), void *context)
{
    struct watch *watch = malloc(sizeof(*watch));

    if (watch == NULL)
        return NULL;
    *watch = (struct watch){.ready = ready, .context = context, .fd = fd, .what = what};
    if (!system_watch(queue, fd, 0, what, watch)) {
        free(watch);
        return NULL;
    }
    put(&watches, watch);
    return watch;
}

bool loop_change(struct watch *watch, unsigned what)
{
    if (!system_watch(queue, watch->fd, watch->what, what, watch))
        return false;
    watch->what = what;
    return true;
}

void loop_forget(struct watch *watch)
{
    system_watch(queue, watch->fd, watch->what, 0, watch);
    /* An event of this turn may still point to it. */
    watch->ready = NULL;
    *watch->place = watch->next;
    if (watch->next != NULL)
        watch->next->place = watch->place;
    put(&forgotten, watch);
}

/* ---- signals ---- */

bool loop_signal(int signal, void (*arrived)(int signal))
{
    signals[signal] = arrived;
    return system_watch_signal(queue, signal);
}

/* ---- deadlines ---- */

void timer_clear(struct timer *timer)
{
    struct timer **place = &timers;

    if (!timer->set)
        return;
    while (*place != timer)
        place = &(*place)->next;
    *place = timer->next;
    timer->set = false;
}

void timer_set(struct timer *timer, int64_t at)
{
    struct timer **place = &timers;

    timer_clear(timer);
    while (*place != NULL && (*place)->at <= at)
        place = &(*place)->next;
    timer->at = at;
    timer->next = *place;
    timer->set = true;
    *place = timer;
}

static void run_timers(void)
{
    const int64_t now = system_running();

    while (timers != NULL && timers->at <= now) {
        struct timer *timer = timers;

        timer_clear(timer);
        timer->due(timer->context);
    }
}

/* ---- a turn ---- */

void loop_turn(int64_t ms)
{
    struct system_event events[EVENTS];
    size_t count;

    if (timers != NULL) {
        int64_t left = timers->at - system_running();

        if (left < 0)
            left = 0;
        if (ms < 0 || left < ms)
            ms = left;
    }
    count = system_wait(queue, events, EVENTS, ms);
    for (size_t i = 0; i < count; i++) {
        struct watch *watch = events[i].object;

        if (watch == NULL)
            signals[events[i].signal](events[i].signal);
        else if (watch->ready != NULL)
            watch->ready(watch->fd, watch->context);
    }
    free_forgotten();
    run_timers();
}
