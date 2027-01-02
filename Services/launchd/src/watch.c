/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * launchd's side of the watched paths: the programs that watch, one for each uid, what is
 * sent to them and what they say (watch_wire.h). A program runs with the rights of its user,
 * so nothing that it says is trusted, and nothing here waits for it.
 */

#include "watch.h"

#include "platform.h"
#include "usage.h"
#include "watch_wire.h"

#include <errno.h>
#include <signal.h>
#include <string.h>

#define WATCH_PROGRAM "launchd_watch"
#define RETRY_FIRST_MS 1000u
#define RETRY_LAST_MS 60000u
#define RAN_WELL_MS 60000u

/* What waits to be sent in one call and one turn, and what is read in one call: 64 states. */
#define OUT_BYTES 4096u
#define SEND_TURN_BYTES 65536u
#define RECEIVE_BYTES (64u * WATCH_WIRE_STATE_BYTES)

#define QUEUED_BYTES_MAX (1024u * 1024u)
#define FORGETS_MAX (QUEUED_BYTES_MAX / WATCH_WIRE_HEADER)

/* The program looks at a path ten times in a second at most. The first number is for what
 * it said while launchd did not listen. */
#define MESSAGES_BURST 1024u
#define MESSAGES_PER_WATCH 20u

/* The host suite sets a smaller one. */
#ifndef WATCH_ID_MAX
#define WATCH_ID_MAX UINT32_MAX
#endif

/* Of a watch whose owner called watch_look and has no answer yet. */
enum watch_look {
    LOOK_NONE = 0,
    LOOK_FIRST,  /* the first state that a program says is the answer */
    LOOK_UNSENT, /* in the list of the watcher */
    LOOK_SENT,
    LOOK_AGAIN, /* sent, and asked for once more since: that answer is not one */
};

struct watcher {
    struct map_node by_uid;
    struct map_node by_channel;
    struct map_node by_pid;
    struct watcher *next;
    struct watcher **link;
    uid_t uid;

    /* In the order of their ids. The program knows those before unsent. */
    struct watch *first;
    struct watch **end;
    struct watch *unsent;
    struct watch *looks; /* LOOK_UNSENT, in the order they were asked for */
    struct watch **looks_end;
    struct map by_id;
    size_t count;
    uint32_t last_id;

    int channel;        /* -1: no program is to run */
    pid_t pid;          /* 0: none; one that was killed is kept until it is reaped */
    uint32_t run;       /* another one after each end */
    bool start_on_reap; /* two at once would let hung ones pile up */
    uint64_t started_ms;
    uint64_t retry_ms;
    struct timer timer; /* without a program: start one; else: there is more to send */

    uint32_t *forgets; /* ids to send, in any order */
    size_t nforgets;
    size_t forgets_cap;
    size_t unanswered; /* forgets without their answer, sent or not */
    unsigned char out[OUT_BYTES];
    size_t out_from;
    size_t out_to;

    unsigned char in[WATCH_WIRE_STATE_BYTES]; /* the message without its content */
    size_t in_have;
    unsigned char *content; /* NULL while it is of no use to anybody */
    size_t content_have;
    uint64_t window_ms;
    size_t window_messages;
};

struct watchers {
    struct watcher *first;
    struct map by_uid;
    struct map by_channel;
    struct map by_pid;
    bool stopped;
};

static uint64_t clock_of(const struct runtime *rt)
{
    return rt->platform->clock_monotonic_ms(rt->platform->ctx);
}

/* All watches of a uid have the same watcher, so its count is the user's. */
static void count_changed(struct runtime *rt, const struct watcher *w)
{
    struct usage *usage = usage_find(rt, w->uid);

    if (usage != NULL) {
        usage->watches = w->count;
    }
}

/* ---- one run of the program ---- */

static void run_end(struct runtime *rt, struct watcher *w)
{
    const struct platform *p = rt->platform;

    timer_disarm(&rt->timers, &w->timer);
    if (w->channel < 0) {
        return;
    }
    map_remove(&rt->watchers->by_channel, &w->by_channel);
    p->helper_close(p->ctx, w->channel);
    w->channel = -1;
    w->run++;
    if (w->pid > 0) {
        /* It has nothing to save, and may hang in a system call. */
        (void)p->kill_pid(p->ctx, w->pid, SIGKILL);
    }
    rt->mem.free(rt->mem.ctx, w->forgets);
    w->forgets = NULL;
    w->nforgets = 0;
    w->forgets_cap = 0;
    w->unanswered = 0;
    rt->mem.free(rt->mem.ctx, w->content);
    w->content = NULL;
    w->content_have = 0;
    w->in_have = 0;
    w->out_from = 0;
    w->out_to = 0;
    w->unsent = NULL;
    /* The next program looks at all of them when it starts, which is later than any request. */
    w->looks = NULL;
    w->looks_end = &w->looks;
    for (struct watch *watch = w->first; watch != NULL; watch = watch->next) {
        if (watch->look != LOOK_NONE) {
            watch->look = LOOK_FIRST;
            watch->next_look = NULL;
            watch->link_look = NULL;
        }
    }
}

static void retry_later(struct runtime *rt, struct watcher *w, const char *why, uint64_t now_ms)
{
    w->retry_ms = w->retry_ms == 0 ? RETRY_FIRST_MS : w->retry_ms * 2;
    if (w->retry_ms > RETRY_LAST_MS) {
        w->retry_ms = RETRY_LAST_MS;
    }
    w->timer.event = TIMER_WATCH;
    timer_arm(&rt->timers, &w->timer, now_ms + w->retry_ms);
    log_message_for(&rt->log, w->uid, LOG_ERROR,
                    "watched paths of user %u: %s; tries again in %u s", (unsigned)w->uid, why,
                    (unsigned)(w->retry_ms / 1000));
}

static void run_failed(struct runtime *rt, struct watcher *w, const char *why, uint64_t now_ms)
{
    if (now_ms - w->started_ms >= RAN_WELL_MS) {
        w->retry_ms = 0;
    }
    run_end(rt, w);
    retry_later(rt, w, why, now_ms);
}

static void look_link(struct watcher *w, struct watch *watch)
{
    watch->look = LOOK_UNSENT;
    watch->next_look = NULL;
    watch->link_look = w->looks_end;
    *w->looks_end = watch;
    w->looks_end = &watch->next_look;
}

static void look_unlink(struct watcher *w, struct watch *watch)
{
    *watch->link_look = watch->next_look;
    if (watch->next_look != NULL) {
        watch->next_look->link_look = watch->link_look;
    }
    else {
        w->looks_end = watch->link_look;
    }
    watch->next_look = NULL;
    watch->link_look = NULL;
}

/* Moves requests to the buffer; they are in no other queue, so many paths need no memory. */
static void out_fill(struct watcher *w)
{
    w->out_from = 0;
    w->out_to = 0;
    while (sizeof(w->out) - w->out_to >= WATCH_WIRE_REQUEST_MAX) {
        unsigned char *to = w->out + w->out_to;

        if (w->nforgets != 0) {
            watch_wire_header(to, WATCH_WIRE_HEADER, WATCH_WIRE_FORGET, w->forgets[--w->nforgets]);
            w->out_to += WATCH_WIRE_HEADER;
        }
        else if (w->unsent != NULL) {
            const struct watch *watch = w->unsent;
            size_t length = strlen(watch->path);
            size_t size = WATCH_WIRE_HEADER + 4 + length;

            watch_wire_header(to, (uint32_t)size, WATCH_WIRE_WATCH, watch->id);
            watch_wire_put(to + WATCH_WIRE_HEADER, watch->kind);
            memcpy(to + WATCH_WIRE_HEADER + 4, watch->path, length);
            w->out_to += size;
            w->unsent = watch->next;
        }
        else if (w->looks != NULL) {
            struct watch *watch = w->looks;

            watch_wire_header(to, WATCH_WIRE_HEADER, WATCH_WIRE_LOOK, watch->id);
            w->out_to += WATCH_WIRE_HEADER;
            look_unlink(w, watch);
            watch->look = LOOK_SENT;
        }
        else {
            return;
        }
    }
}

/* Sends until the program takes no more, for now. */
static void run_send(struct runtime *rt, struct watcher *w, uint64_t now_ms)
{
    const struct platform *p = rt->platform;
    size_t total = 0;

    for (;;) {
        size_t sent = 0;

        if (w->out_from == w->out_to) {
            out_fill(w);
            if (w->out_to == 0) {
                return;
            }
        }
        if (total >= SEND_TURN_BYTES) {
            timer_arm(&rt->timers, &w->timer, now_ms);
            return;
        }
        if (p->helper_send(p->ctx, w->channel, w->out + w->out_from, w->out_to - w->out_from,
                           &sent) != 0) {
            run_failed(rt, w, "the program ended", now_ms);
            return;
        }
        if (sent == 0) {
            return;
        }
        w->out_from += sent;
        total += sent;
    }
}

static void run_start(struct runtime *rt, struct watcher *w, uint64_t now_ms)
{
    const struct platform *p = rt->platform;
    int channel = -1;
    pid_t pid = 0;
    int error = p->helper_start != NULL
                    ? p->helper_start(p->ctx, WATCH_PROGRAM, w->uid, &channel, &pid)
                    : ENOTSUP;

    if (error != 0) {
        retry_later(rt, w, "cannot start " WATCH_PROGRAM, now_ms);
        return;
    }
    w->channel = channel;
    w->pid = pid;
    map_insert(&rt->watchers->by_channel, &rt->mem, &w->by_channel, (uint64_t)channel);
    map_insert(&rt->watchers->by_pid, &rt->mem, &w->by_pid, (uint64_t)pid);
    w->started_ms = now_ms;
    w->window_ms = now_ms;
    w->window_messages = 0;
    w->timer.event = TIMER_WATCH;
    w->unsent = w->first;
    run_send(rt, w, now_ms);
}

/* ---- watchers ---- */

static struct watcher *watcher_make(struct runtime *rt, uid_t uid)
{
    struct watchers *all = rt->watchers;
    struct watcher *w = rt->mem.alloc(rt->mem.ctx, sizeof(*w));

    if (w == NULL) {
        return NULL;
    }
    memset(w, 0, sizeof(*w));
    w->uid = uid;
    w->channel = -1;
    w->end = &w->first;
    w->looks_end = &w->looks;
    w->next = all->first;
    w->link = &all->first;
    if (w->next != NULL) {
        w->next->link = &w->next;
    }
    all->first = w;
    map_insert(&all->by_uid, &rt->mem, &w->by_uid, uid);
    return w;
}

static void watcher_free(struct runtime *rt, struct watcher *w)
{
    timer_disarm(&rt->timers, &w->timer);
    if (w->pid > 0) {
        map_remove(&rt->watchers->by_pid, &w->by_pid);
    }
    map_remove(&rt->watchers->by_uid, &w->by_uid);
    *w->link = w->next;
    if (w->next != NULL) {
        w->next->link = w->link;
    }
    map_free(&w->by_id, &rt->mem);
    rt->mem.free(rt->mem.ctx, w);
}

static void watcher_free_unused(struct runtime *rt, struct watcher *w)
{
    if (w->count == 0 && w->pid == 0 && w->channel < 0) {
        watcher_free(rt, w);
    }
}

/* Starts the program, unless one runs, one is not gone yet, or one failed just now. */
static void watcher_need(struct runtime *rt, struct watcher *w, uint64_t now_ms)
{
    if (rt->watchers->stopped || rt->shutting_down || w->timer.armed) {
        return;
    }
    if (w->pid > 0) {
        w->start_on_reap = true;
        return;
    }
    run_start(rt, w, now_ms);
}

/* The ids are used up, once in four thousand million: a new program gets new ones. */
static void ids_renew(struct runtime *rt, struct watcher *w, uint64_t now_ms)
{
    if (w->channel >= 0) {
        run_failed(rt, w, "too many requests for one run", now_ms);
    }
    w->last_id = 0;
    for (struct watch *watch = w->first; watch != NULL; watch = watch->next) {
        map_remove(&w->by_id, &watch->by_id);
        watch->id = 0;
    }
    for (struct watch *watch = w->first; watch != NULL; watch = watch->next) {
        watch->id = ++w->last_id;
        map_insert(&w->by_id, &rt->mem, &watch->by_id, watch->id);
    }
}

int watch_add(struct runtime *rt, struct watch *watch, uid_t uid, enum watch_kind kind,
              const char *path, watch_changed *changed, void *owner)
{
    struct watchers *all = rt->watchers;
    const struct usage *usage = uid != 0 ? usage_find(rt, uid) : NULL;
    uint64_t now_ms = clock_of(rt);
    struct watcher *w;

    if (watch->watcher != NULL || path[0] != '/' || strlen(path) >= WATCH_PATH_MAX) {
        return EINVAL;
    }
    if (all == NULL) {
        all = rt->mem.alloc(rt->mem.ctx, sizeof(*all));
        if (all == NULL) {
            return ENOMEM;
        }
        memset(all, 0, sizeof(*all));
        rt->watchers = all;
    }
    w = MAP_ENTRY(map_first(&all->by_uid, uid), struct watcher, by_uid);
    if (usage != NULL && w != NULL && w->count >= USER_WATCHES_MAX) {
        return ENOSPC;
    }
    if (w == NULL) {
        w = watcher_make(rt, uid);
        if (w == NULL) {
            return ENOMEM;
        }
    }
    if (w->last_id == WATCH_ID_MAX) {
        ids_renew(rt, w, now_ms);
    }
    memset(watch, 0, sizeof(*watch));
    watch->id = ++w->last_id;
    watch->watcher = w;
    watch->kind = kind;
    watch->path = path;
    watch->changed = changed;
    watch->owner = owner;
    watch->link = w->end;
    *w->end = watch;
    w->end = &watch->next;
    map_insert(&w->by_id, &rt->mem, &watch->by_id, watch->id);
    w->count++;
    count_changed(rt, w);
    if (w->channel < 0) {
        watcher_need(rt, w, now_ms);
        return 0;
    }
    if (w->unsent == NULL) {
        w->unsent = watch;
    }
    run_send(rt, w, now_ms);
    return 0;
}

/* The program has to be told; without the memory for that, a new one is. */
static void forget(struct runtime *rt, struct watcher *w, uint32_t id)
{
    uint64_t now_ms = clock_of(rt);

    if (w->nforgets == w->forgets_cap) {
        size_t cap = w->forgets_cap != 0 ? w->forgets_cap * 2 : 16;
        uint32_t *grown = NULL;

        if (cap > FORGETS_MAX) {
            cap = FORGETS_MAX;
        }
        if (cap > w->nforgets) {
            grown = rt->mem.realloc(rt->mem.ctx, w->forgets, cap * sizeof(*grown));
        }
        if (grown == NULL) {
            run_failed(rt, w, cap > w->nforgets ? "out of memory" : "the program reads no requests",
                       now_ms);
            return;
        }
        w->forgets = grown;
        w->forgets_cap = cap;
    }
    w->forgets[w->nforgets++] = id;
    w->unanswered++;
    run_send(rt, w, now_ms);
}

void watch_remove(struct runtime *rt, struct watch *watch)
{
    struct watcher *w = watch->watcher;
    uint32_t id = watch->id;
    bool sent;

    if (w == NULL) {
        return;
    }
    sent = w->channel >= 0 && (w->unsent == NULL || id < w->unsent->id);
    if (w->unsent == watch) {
        w->unsent = watch->next;
    }
    if (watch->look == LOOK_UNSENT) {
        look_unlink(w, watch);
    }
    *watch->link = watch->next;
    if (watch->next != NULL) {
        watch->next->link = watch->link;
    }
    else {
        w->end = watch->link;
    }
    map_remove(&w->by_id, &watch->by_id);
    memset(watch, 0, sizeof(*watch));
    w->count--;
    count_changed(rt, w);
    if (w->count == 0) {
        w->start_on_reap = false;
        run_end(rt, w);
        watcher_free_unused(rt, w);
    }
    else if (sent) {
        forget(rt, w, id);
    }
}

void watch_look(struct runtime *rt, struct watch *watch)
{
    struct watcher *w = watch->watcher;

    if (w == NULL || (watch->kind != WATCH_EXISTS && watch->kind != WATCH_NOT_EMPTY)) {
        return;
    }
    switch ((enum watch_look)watch->look) {
    case LOOK_NONE:
        if (w->channel < 0 || (w->unsent != NULL && watch->id >= w->unsent->id)) {
            /* The program has not heard of the path: what it says first is later than now. */
            watch->look = LOOK_FIRST;
            return;
        }
        look_link(w, watch);
        run_send(rt, w, clock_of(rt));
        return;
    case LOOK_SENT:
        watch->look = LOOK_AGAIN;
        return;
    case LOOK_FIRST:
    case LOOK_UNSENT:
    case LOOK_AGAIN:
        return;
    }
}

/* ---- what the program says; NULL, or what is wrong with it ---- */

static const char *take_state(struct runtime *rt, struct watcher *w, const unsigned char *bytes,
                              size_t length, bool looked)
{
    static const unsigned char absent[WATCH_STAMP_BYTES];
    static const unsigned char there[WATCH_STAMP_BYTES] = {1};
    const unsigned char *stamp = w->in + WATCH_WIRE_HEADER;
    struct watch *watch =
        MAP_ENTRY(map_first(&w->by_id, watch_wire_get(w->in + 8)), struct watch, by_id);
    struct watch_state state = {.bytes = bytes, .length = length};

    if (watch == NULL) {
        /* It is on the way while the program has not answered forget. */
        return w->unanswered != 0 ? NULL : "a state for an unknown path";
    }
    if (w->unsent != NULL && watch->id >= w->unsent->id) {
        return "a state for a path that it was not asked for";
    }
    if (bytes != NULL && watch->kind != WATCH_CONTENT) {
        return "content that nobody asked for";
    }
    if (watch->kind == WATCH_EXISTS || watch->kind == WATCH_NOT_EMPTY) {
        state.holds = memcmp(stamp, there, sizeof(there)) == 0;
        if (!state.holds && memcmp(stamp, absent, sizeof(absent)) != 0) {
            return "a wrong stamp";
        }
    }
    if (looked) {
        if (watch->look == LOOK_AGAIN) {
            look_link(w, watch); /* sent by the caller */
        }
        else if (watch->look == LOOK_SENT) {
            watch->look = LOOK_NONE;
            state.fresh = true;
        }
        else {
            return "an answer without a request";
        }
    }
    else if (watch->look == LOOK_FIRST) {
        watch->look = LOOK_NONE;
        state.fresh = true;
    }
    if (!state.fresh && watch->known && memcmp(watch->stamp, stamp, WATCH_STAMP_BYTES) == 0) {
        return NULL;
    }
    state.first = !watch->known;
    watch->known = true;
    memcpy(watch->stamp, stamp, WATCH_STAMP_BYTES);
    watch->changed(rt, watch, &state);
    return NULL;
}

static const char *take_header(struct watcher *w, uint64_t now_ms)
{
    uint32_t length = watch_wire_get(w->in);
    uint32_t type = watch_wire_get(w->in + 4);
    bool right = false;

    switch (type) {
    case WATCH_WIRE_STATE:
        right = length == WATCH_WIRE_STATE_BYTES - 4;
        break;
    case WATCH_WIRE_LOOKED:
        /* Each one has its request, which take_state looks for: they are no flood. */
        return length == WATCH_WIRE_STATE_BYTES - 4 ? NULL : "a malformed message";
    case WATCH_WIRE_CONTENT:
        right = length >= WATCH_WIRE_STATE_BYTES - 4 &&
                length <= WATCH_WIRE_STATE_BYTES - 4 + WATCH_WIRE_CONTENT_MAX;
        break;
    case WATCH_WIRE_FORGOTTEN:
        /* Those are counted by unanswered. */
        if (length != WATCH_WIRE_HEADER - 4 || w->unanswered <= w->nforgets) {
            return "an answer without a request";
        }
        return NULL;
    case WATCH_WIRE_NOTE:
        right = length == WATCH_WIRE_HEADER;
        break;
    default:
        break;
    }
    if (!right) {
        return "a malformed message";
    }
    if (now_ms - w->window_ms >= 1000) {
        w->window_ms = now_ms;
        w->window_messages = 0;
    }
    if (++w->window_messages > MESSAGES_BURST + MESSAGES_PER_WATCH * w->count) {
        return "messages without an end";
    }
    return NULL;
}

static void take_note(struct runtime *rt, const struct watcher *w)
{
    const struct watch *watch =
        MAP_ENTRY(map_first(&w->by_id, watch_wire_get(w->in + 8)), struct watch, by_id);
    const char *path = watch != NULL ? watch->path : "(removed)";

    switch (watch_wire_get(w->in + WATCH_WIRE_HEADER)) {
    case WATCH_NOTE_DESCRIPTORS:
        log_message_for(
            &rt->log, w->uid, LOG_NOTE,
            "watched paths of user %u: too few descriptors; looks every few seconds at %s",
            (unsigned)w->uid, path);
        break;
    case WATCH_NOTE_TOO_LARGE:
        log_message_for(&rt->log, w->uid, LOG_NOTE, "%s: larger than %u bytes; not used", path,
                        WATCH_WIRE_CONTENT_MAX);
        break;
    default:
        break;
    }
}

/* A content begins: makes room for it when somebody wants it. */
static const char *content_begin(struct runtime *rt, struct watcher *w, size_t length)
{
    const struct watch *watch =
        MAP_ENTRY(map_first(&w->by_id, watch_wire_get(w->in + 8)), struct watch, by_id);

    if (watch == NULL) {
        return w->unanswered != 0 ? NULL : "a state for an unknown path";
    }
    if (watch->kind != WATCH_CONTENT) {
        return "content that nobody asked for";
    }
    w->content = rt->mem.alloc(rt->mem.ctx, length);
    return w->content != NULL ? NULL : "out of memory";
}

/*
 * Calls the owners of the watches, who may end this run. The watcher stays all the same: its
 * process is not reaped yet.
 */
static const char *take(struct runtime *rt, struct watcher *w, const unsigned char *bytes,
                        size_t count, uint64_t now_ms)
{
    const uint32_t run = w->run;
    const char *wrong = NULL;

    while (count != 0 && wrong == NULL && w->run == run) {
        uint32_t type = 0;
        size_t need = WATCH_WIRE_HEADER;
        size_t length = 0; /* of the content */
        size_t n;

        if (w->in_have >= WATCH_WIRE_HEADER) {
            type = watch_wire_get(w->in + 4);
            need = 4 + (size_t)watch_wire_get(w->in);
            if (type == WATCH_WIRE_CONTENT) {
                length = need - WATCH_WIRE_STATE_BYTES;
                need = WATCH_WIRE_STATE_BYTES;
            }
        }
        if (w->in_have < need) {
            n = need - w->in_have < count ? need - w->in_have : count;
            memcpy(w->in + w->in_have, bytes, n);
            w->in_have += n;
            bytes += n;
            count -= n;
            if (w->in_have < need) {
                break;
            }
            if (type == 0) {
                wrong = take_header(w, now_ms);
                if (wrong != NULL || watch_wire_get(w->in + 4) != WATCH_WIRE_FORGOTTEN) {
                    continue;
                }
                w->unanswered--;
                w->in_have = 0;
                continue;
            }
            if (length != 0) {
                wrong = content_begin(rt, w, length);
                continue;
            }
        }
        if (length != 0) {
            n = length - w->content_have < count ? length - w->content_have : count;
            if (w->content != NULL) {
                memcpy(w->content + w->content_have, bytes, n);
            }
            w->content_have += n;
            bytes += n;
            count -= n;
            if (w->content_have < length) {
                break;
            }
        }
        if (type == WATCH_WIRE_NOTE) {
            take_note(rt, w);
        }
        else if (type == WATCH_WIRE_STATE || type == WATCH_WIRE_LOOKED) {
            wrong = take_state(rt, w, NULL, 0, type == WATCH_WIRE_LOOKED);
        }
        else if (length == 0) {
            wrong = take_state(rt, w, (const unsigned char *)"", 0, false);
        }
        else if (w->content != NULL) {
            unsigned char *content = w->content;

            /* The owner may end the run, which frees what the watcher has. */
            w->content = NULL;
            wrong = take_state(rt, w, content, length, false);
            rt->mem.free(rt->mem.ctx, content);
        }
        if (w->run == run) {
            w->in_have = 0;
            w->content_have = 0;
        }
    }
    return wrong;
}

/* ---- for runtime.c ---- */

bool watch_ready(struct runtime *rt, int channel, uint64_t now_ms)
{
    const struct platform *p = rt->platform;
    unsigned char bytes[RECEIVE_BYTES];
    struct watcher *w;
    const char *wrong = NULL;
    size_t length = 0;
    size_t ndescriptors = 0;
    int descriptor = -1;
    uint32_t run;
    int error;

    if (rt->watchers == NULL || channel < 0) {
        return false;
    }
    w = MAP_ENTRY(map_first(&rt->watchers->by_channel, (uint64_t)channel), struct watcher,
                  by_channel);
    if (w == NULL) {
        return false;
    }
    run = w->run;
    error = p->helper_receive(p->ctx, channel, bytes, sizeof(bytes), &length, &descriptor,
                              &ndescriptors);
    if (error == 0) {
        wrong = take(rt, w, bytes, length, now_ms);
    }
    else if (error != EAGAIN) {
        wrong = error == EPROTO ? "descriptors" : "the program ended";
    }
    if (w->run == run) {
        if (wrong != NULL) {
            run_failed(rt, w, wrong, now_ms);
        }
        else {
            run_send(rt, w, now_ms);
        }
    }
    watcher_free_unused(rt, w);
    return true;
}

void watch_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms)
{
    struct watcher *w = MAP_ENTRY(timer, struct watcher, timer);

    if (w->channel >= 0) {
        run_send(rt, w, now_ms);
    }
    else {
        watcher_need(rt, w, now_ms);
    }
}

bool watch_reaped(struct runtime *rt, pid_t pid, uint64_t now_ms)
{
    struct watcher *w;

    if (rt->watchers == NULL || pid <= 0) {
        return false;
    }
    w = MAP_ENTRY(map_first(&rt->watchers->by_pid, (uint64_t)pid), struct watcher, by_pid);
    if (w == NULL) {
        return false;
    }
    map_remove(&rt->watchers->by_pid, &w->by_pid);
    w->pid = 0;
    if (w->channel >= 0) {
        run_failed(rt, w, "the program ended", now_ms);
    }
    else if (w->start_on_reap) {
        w->start_on_reap = false;
        watcher_need(rt, w, now_ms);
    }
    watcher_free_unused(rt, w);
    return true;
}

void watch_stop(struct runtime *rt)
{
    if (rt->watchers == NULL) {
        return;
    }
    rt->watchers->stopped = true;
    for (struct watcher *w = rt->watchers->first; w != NULL; w = w->next) {
        w->start_on_reap = false;
        run_end(rt, w);
    }
}

void watch_free(struct runtime *rt)
{
    struct watchers *all = rt->watchers;

    if (all == NULL) {
        return;
    }
    watch_stop(rt);
    while (all->first != NULL) {
        struct watcher *w = all->first;
        struct watch *next;

        /* Their owners may still call watch_remove. */
        for (struct watch *watch = w->first; watch != NULL; watch = next) {
            next = watch->next;
            memset(watch, 0, sizeof(*watch));
        }
        watcher_free(rt, w);
    }
    map_free(&all->by_uid, &rt->mem);
    map_free(&all->by_channel, &rt->mem);
    map_free(&all->by_pid, &rt->mem);
    rt->mem.free(rt->mem.ctx, all);
    rt->watchers = NULL;
}
