/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Watched paths (Docs/spec/launchd.md, "The watcher"). launchd opens none of them: a
 * program for each uid does and says what they are.
 */

#ifndef LAUNCHD_WATCH_H
#define LAUNCHD_WATCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "launchd.h"

#define WATCH_STAMP_BYTES 16
#define WATCH_PATH_MAX 1024u
#define USER_WATCHES_MAX 1024u

/* Also the number in a message. */
enum watch_kind {
    WATCH_CHANGE = 1,    /* the stamp is another one whenever the file or directory is */
    WATCH_EXISTS = 2,    /* the path is there */
    WATCH_NOT_EMPTY = 3, /* a directory with something in it */
    WATCH_CONTENT = 4,   /* like WATCH_CHANGE, and what is in the file, for launchd itself */
};

struct watcher;
struct watch;

/*
 * What the path is now. bytes is for WATCH_CONTENT and NULL when there is no such file.
 * The function may remove this watch and any other one.
 */
struct watch_state {
    bool first; /* nothing was known before: the start of the comparison, not a change */
    bool fresh; /* the answer to watch_look, which may say the same as before */
    bool holds; /* of WATCH_EXISTS and WATCH_NOT_EMPTY */
    const unsigned char *bytes;
    size_t length;
};
typedef void watch_changed(struct runtime *rt, struct watch *watch,
                           const struct watch_state *state);

/* Lives in the object that wants to know. All zero is one that is not there. */
struct watch {
    struct map_node by_id;
    uint32_t id; /* 0: not added */
    struct watcher *watcher;
    struct watch *next; /* of the same watcher */
    struct watch **link;
    enum watch_kind kind;
    const char *path;        /* absolute; borrowed until watch_remove */
    bool known;              /* stamp holds what was reported last */
    unsigned char look;      /* an enum watch_look (watch.c) */
    struct watch *next_look; /* of those to ask for */
    struct watch **link_look;
    unsigned char stamp[WATCH_STAMP_BYTES];
    watch_changed *changed;
    void *owner;
};

/*
 * From now on changed is called with what the path is, first and whenever that is
 * another. The program runs as uid and is started when it is needed; one that ends is
 * started again. 0, ENOMEM, ENOSPC when the uid has too many, or EINVAL for a watch that was
 * added already and for a path that is not absolute or has WATCH_PATH_MAX bytes or more.
 * changed is never called within the call.
 */
int watch_add(struct runtime *rt, struct watch *watch, uid_t uid, enum watch_kind kind,
              const char *path, watch_changed *changed, void *owner);
/* Allowed for one that was not added. */
void watch_remove(struct runtime *rt, struct watch *watch);
/*
 * What launchd knows of a path is what the program saw some time ago. After this, changed is
 * called once with fresh set, for what the path was at a moment after the call. For
 * WATCH_EXISTS and WATCH_NOT_EMPTY that were added; any number of calls before the answer
 * are one. It needs no memory and cannot fail.
 */
void watch_look(struct runtime *rt, struct watch *watch);

/* ---- for runtime.c ---- */

/* The channel is ready; false when it is not one of a watcher. Handles a bounded amount. */
bool watch_ready(struct runtime *rt, int channel, uint64_t now_ms);
/* TIMER_WATCH: starts the program again. */
void watch_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms);
/* The process of a watcher was reaped; false when it is none. */
bool watch_reaped(struct runtime *rt, pid_t pid, uint64_t now_ms);
/* Ends all programs: launchd is stopping. Nothing is reported afterwards. */
void watch_stop(struct runtime *rt);
void watch_free(struct runtime *rt);

#endif
