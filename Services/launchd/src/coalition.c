/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * An id that is forgotten is a coalition that the kernel keeps until the machine ends. So the
 * place for it among the ones that wait is made before the coalition is, and the end of a job
 * needs no memory.
 */

#include "launchd.h"
#include "platform.h"

#include <errno.h>
#include <string.h>

#define FIRST_DELAY_MS 1000u
#define LAST_DELAY_MS 60000u
#define TURN_BUDGET 16u
#define FIRST_ROOM 16u
/*
 * Each one that waits has a living process, so there are never more than processes; but a
 * user can make many. Above this a new run shares the coalition of all jobs, and nothing is
 * lost but its own count.
 */
#define WAITING_MAX 1024u

struct waiting {
    uint64_t id;
    uint64_t due_ms;
    uint32_t delay_ms;
    bool closed;
};

/* The one block that rt->coalitions.first points to. */
struct coalition {
    size_t room;    /* for the ones that wait and those of running jobs */
    size_t running; /* services with a coalition */
    bool shared_logged;
    struct waiting waiting[]; /* a heap, the first is due first */
};

static void swap(struct waiting *a, struct waiting *b)
{
    struct waiting kept = *a;

    *a = *b;
    *b = kept;
}

static void move_down(struct waiting *heap, size_t count)
{
    size_t at = 0;

    for (;;) {
        size_t least = at;

        for (size_t child = 2 * at + 1; child <= 2 * at + 2 && child < count; child++) {
            if (heap[child].due_ms < heap[least].due_ms) {
                least = child;
            }
        }
        if (least == at) {
            return;
        }
        swap(&heap[at], &heap[least]);
        at = least;
    }
}

static void move_up(struct waiting *heap, size_t at)
{
    while (at > 0 && heap[at].due_ms < heap[(at - 1) / 2].due_ms) {
        swap(&heap[at], &heap[(at - 1) / 2]);
        at = (at - 1) / 2;
    }
}

/* Room for one more run and for its wait after it. */
static bool make_room(struct runtime *rt)
{
    struct coalition *all = rt->coalitions.first;
    size_t used = all != NULL ? all->running + rt->coalitions.count : 0;
    size_t room = all != NULL ? 2 * all->room : FIRST_ROOM;

    if (all != NULL && used < all->room) {
        return true;
    }
    all = rt->mem.realloc(rt->mem.ctx, all, sizeof(*all) + room * sizeof(all->waiting[0]));
    if (all == NULL) {
        return false;
    }
    if (rt->coalitions.first == NULL) {
        memset(all, 0, sizeof(*all));
    }
    all->room = room;
    rt->coalitions.first = all;
    return true;
}

void coalition_begin(struct runtime *rt, struct service *svc)
{
    const struct platform *p = rt->platform;
    struct coalitions *c = &rt->coalitions;
    uint64_t id = 0;
    int error;

    if (c->unsupported || svc->coalition != 0) {
        return;
    }
    if (p->coalition_create == NULL || p->coalition_close == NULL || p->coalition_reap == NULL) {
        error = ENOTSUP;
    }
    else if (!make_room(rt)) {
        error = ENOMEM;
    }
    else if (c->count >= WAITING_MAX) {
        error = EAGAIN;
    }
    else {
        error = p->coalition_create(p->ctx, &id);
    }
    if (error == 0 && id != 0) {
        svc->coalition = id;
        c->first->running++;
        return;
    }
    /* EPERM: launchd is in no privileged coalition, and that does not change. */
    c->unsupported = error == ENOTSUP || error == ENOSYS || error == EPERM;
    if (c->first == NULL || !c->first->shared_logged) {
        log_message(&rt->log, LOG_NOTE, "%s: no coalition of its own: %d", svc->def.label, error);
    }
    if (c->first != NULL) {
        c->first->shared_logged = true;
    }
}

/* False when it has to be tried again. */
static bool give_back(struct runtime *rt, struct waiting *w)
{
    const struct platform *p = rt->platform;
    int error = 0;

    if (!w->closed) {
        error = p->coalition_close(p->ctx, w->id);
        w->closed = error == 0 || error == EALREADY;
    }
    if (w->closed) {
        error = p->coalition_reap(p->ctx, w->id);
    }
    if (error == 0 || error == ESRCH) {
        return true;
    }
    if (error != EBUSY && w->delay_ms == FIRST_DELAY_MS) {
        log_message(&rt->log, LOG_ERROR, "coalition %llu cannot be given back: %d",
                    (unsigned long long)w->id, error);
    }
    return false;
}

static void arm(struct runtime *rt, uint64_t earliest_ms)
{
    struct coalitions *c = &rt->coalitions;

    if (c->count > 0) {
        uint64_t due_ms = c->first->waiting[0].due_ms;

        c->timer.event = TIMER_COALITION;
        timer_arm(&rt->timers, &c->timer, due_ms > earliest_ms ? due_ms : earliest_ms);
    }
}

void coalition_end(struct runtime *rt, struct service *svc, uint64_t now_ms)
{
    struct coalitions *c = &rt->coalitions;
    struct waiting w = {svc->coalition, now_ms + FIRST_DELAY_MS, FIRST_DELAY_MS, false};

    if (svc->coalition == 0) {
        return;
    }
    svc->coalition = 0;
    c->first->running--;
    if (give_back(rt, &w)) {
        return;
    }
    c->first->waiting[c->count] = w;
    move_up(c->first->waiting, c->count++);
    /* The rest of a full turn may be due already, and has its own time. */
    if (!c->timer.armed || c->first->waiting[0].due_ms < c->timer.deadline_ms) {
        arm(rt, now_ms + 1);
    }
}

void coalition_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms)
{
    struct coalitions *c = &rt->coalitions;

    (void)timer;
    for (unsigned n = 0; n < TURN_BUDGET && c->count > 0; n++) {
        struct waiting *w = &c->first->waiting[0];

        if (w->due_ms > now_ms) {
            break;
        }
        if (give_back(rt, w)) {
            *w = c->first->waiting[--c->count];
        }
        else {
            w->delay_ms = w->delay_ms < LAST_DELAY_MS / 2 ? 2 * w->delay_ms : LAST_DELAY_MS;
            w->due_ms = now_ms + w->delay_ms;
        }
        move_down(c->first->waiting, c->count);
    }
    /* Never at once again: the other work of the loop has its turn first. */
    arm(rt, now_ms + 1);
}

void coalition_free(struct runtime *rt)
{
    struct coalitions *c = &rt->coalitions;

    timer_disarm(&rt->timers, &c->timer);
    for (size_t i = 0; i < c->count; i++) {
        (void)give_back(rt, &c->first->waiting[i]);
    }
    rt->mem.free(rt->mem.ctx, c->first);
    memset(c, 0, sizeof(*c));
}
