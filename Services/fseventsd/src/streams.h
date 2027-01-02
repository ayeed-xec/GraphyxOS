/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The streams of all clients: which event goes to whom, and when. Kernel-free and for one thread;
 * time is in microseconds and comes from the caller.
 *
 * A stream has one batch on its way at most, and the next one leaves after the client's answer.
 * What happens until then is joined by directory in a store of fixed size. When that is full, the
 * store is emptied and the client is told to scan its paths, so a client that does not answer
 * costs the others nothing.
 */

#ifndef FSEVENTSD_STREAMS_H
#define FSEVENTSD_STREAMS_H

#include "ids.h"
#include "routes.h"
#include "wire.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* From Apple's documentation of FSEventStreamCreateFlags and FSEventStreamEventFlags. */
#define CREATE_NO_DEFER 0x2U
#define CREATE_WATCH_ROOT 0x4U
#define CREATE_IGNORE_SELF 0x8U
#define CREATE_FILE_EVENTS 0x10U
#define CREATE_MARK_SELF 0x20U
#define CREATE_FULL_HISTORY 0x80U
#define EVENT_MUST_SCAN 0x1U
#define EVENT_USER_DROPPED 0x2U
#define EVENT_KERNEL_DROPPED 0x4U
#define EVENT_HISTORY_DONE 0x10U
#define EVENT_ROOT_CHANGED 0x20U
#define EVENT_CREATED 0x100U
#define EVENT_REMOVED 0x200U
#define EVENT_INODE_META 0x400U
#define EVENT_RENAMED 0x800U
#define EVENT_MODIFIED 0x1000U
#define EVENT_FINDER_INFO 0x2000U
#define EVENT_CHANGE_OWNER 0x4000U
#define EVENT_XATTR 0x8000U
#define EVENT_IS_FILE 0x10000U
#define EVENT_IS_DIR 0x20000U
#define EVENT_IS_SYMLINK 0x40000U
#define EVENT_OWN 0x80000U
#define EVENT_HARD_LINK 0x100000U
#define EVENT_LAST_HARD_LINK 0x200000U
#define EVENT_CLONED 0x400000U

#define SINCE_NOW UINT64_MAX

#define STREAMS_MAX 4096
/* Of one user. */
#define STREAMS_USER_MAX 512
#define ROUTES_USER_MAX 8192 /* paths, without those that lie in another one of their stream */
#define ROOTS_USER_MAX 4096  /* paths of streams with CREATE_WATCH_ROOT */
#define MEMORY_USER_MAX 0x2000000U /* bytes for streams, their paths and the events that wait */
/* Of one stream. */
#define STORE_EVENTS 1024   /* a power of 2 */
#define STORE_TEXT 49152    /* bytes of their paths */
#define CONFIRM_MAX 1000000 /* microseconds that events wait for the kernel's latest one */
#define RETRY_TIME 1000000  /* until a client whose port was full is tried again */

struct alloc;
struct device_event;
struct stream;
struct store;
struct changes;

/* Who a client is, from the audit token of its latest message. */
struct client {
    int32_t pid;
    uint32_t uid;
    uint32_t gid;
};

enum sight {
    SIGHT_YES,
    SIGHT_NO,
    SIGHT_GONE, /* there is no such directory */
};

struct stream_ops {
    void *context;
    /* Whether the client may look up names in the directory, and list it if `list`. */
    enum sight (*look)(void *context, const struct client *client, const char *directory,
                       bool list);
    /* The time of the kernel's latest event: what happened until now is not later than it. */
    uint64_t (*latest)(void *context);
    /* Never waits. False: the message was not taken. */
    bool (*send)(void *context, void *port, const void *batch, size_t length);
    /* Everything from before the flush is in the batches up to this number. */
    void (*flushed)(void *context, void *port, uint64_t sequence);
};

/* Those with the same user id share its limits. */
struct user {
    struct user *next, **link;
    uint32_t uid;
    uint32_t streams, routes, roots;
    size_t memory;
};

struct streams {
    const struct alloc *mem;
    const struct stream_ops *ops;
    struct ids *ids;
    struct routes routes;
    struct stream *all;
    struct stream *active; /* those with something to send */
    struct user *users;
    struct changes *changes; /* of directories */
    uint64_t read_time; /* the caller's: all events up to it have been given to streams_event */
    size_t count;
    unsigned char *out; /* WIRE_BATCH_MAX bytes: the batch that is being sent */
};

/* ids is started. Returns 0 or ENOMEM. */
int streams_init(struct streams *all, const struct alloc *mem, const struct stream_ops *ops,
                 struct ids *ids);

/*
 * head and paths are from wire_read_request. port is the caller's. Returns 0, ENOTSUP for
 * what is not built, EAGAIN over a limit, EINVAL for a path that cannot be watched, or ENOMEM.
 */
int stream_add(struct streams *all, const struct client *client, const struct wire_request *head,
               const char *paths, void *port, uint64_t now, struct stream **stream);
void stream_remove(struct streams *all, struct stream *stream);

/* The client has dealt with a batch. False for a number that is not the one on its way. */
bool stream_answer(struct stream *stream, const struct client *client, uint64_t sequence);
/* Sends what there is without the latency, and then calls flushed, once for several calls. */
void stream_flush(struct streams *all, struct stream *stream, const struct client *client);

/* The number of the latest event that was put into it, 0 for none. */
uint64_t stream_latest(const struct stream *stream);

void streams_event(struct streams *all, const struct device_event *event, uint64_t now);
/* Events were lost before they came here. */
void streams_dropped(struct streams *all);

/* Sends what is due. Returns when to call it again, UINT64_MAX for never. */
uint64_t streams_run(struct streams *all, uint64_t now);

#endif
