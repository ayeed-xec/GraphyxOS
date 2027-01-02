/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What /usr/libexec/launchd_watch does (Docs/spec/launchd.md, "The watcher"), over a few
 * operations on files, so that the host suite can run it on a file system of its own.
 *
 * Every directory on the way to a path is watched before the next name is looked up in it,
 * and the file itself before it is looked at. So whatever happens after a look is an event,
 * and the look is made again.
 */

#ifndef LAUNCHD_WATCH_PATHS_H
#define LAUNCHD_WATCH_PATHS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "alloc.h"

#define WATCH_PATH_DESCRIPTORS_MAX 64u /* for one path */
#define WATCH_LINKS_MAX 32u            /* MAXSYMLINKS */
#define WATCH_NAMES_MAX 16384u         /* of a directory, that are looked at */
#define WATCH_TOGETHER_MS 100u         /* changes within that are one look */
#define WATCH_POLL_MS 5000u            /* where the kernel cannot tell */
/* Descriptors that no path keeps: standard ones, the socket, the kqueue, one to read with. */
#define WATCH_DESCRIPTORS_SPARE 16u

enum watch_file_type {
    WATCH_FILE_REGULAR = 1,
    WATCH_FILE_DIRECTORY = 2,
    WATCH_FILE_LINK = 3,
    WATCH_FILE_OTHER = 4, /* a FIFO, socket or device: is never opened */
};

struct watch_file {
    enum watch_file_type type;
    uint32_t mode;
    uint64_t device;
    uint64_t inode;
    uint64_t generation;
    uint64_t size;
    int64_t modified_s;
    int64_t changed_s;
    uint32_t modified_ns;
    uint32_t changed_ns;
};

/* All return 0 or an errno value. directory is a descriptor, or -1 for an absolute path. */
struct watch_ops {
    void *ctx;
    struct alloc mem;
    uint64_t (*clock_ms)(void *ctx);
    /* The clock that files get their times from. */
    void (*clock_real)(void *ctx, int64_t *seconds, uint32_t *nanoseconds);
    int (*stat_at)(void *ctx, int directory, const char *path, bool follow,
                   struct watch_file *file);
    int (*stat_open)(void *ctx, int fd, struct watch_file *file);
    int (*read_link)(void *ctx, int directory, const char *name, char *to, size_t cap,
                     size_t *length);
    /* For events, and for list and read as far as the rights allow. Never waits, and does
     * not hold up an unmount. ELOOP for a link that is not to be followed. */
    int (*open)(void *ctx, int directory, const char *path, enum watch_file_type type, bool follow,
                int *fd);
    void (*close)(void *ctx, int fd);
    /* Asks for one event of a descriptor that was just opened. */
    int (*arm)(void *ctx, int fd);
    /* The kernel does not hear of all changes: a file system of another machine. */
    bool (*remote)(void *ctx, int fd);
    /* From the start of the file. */
    int (*read)(void *ctx, int fd, unsigned char *bytes, size_t cap, size_t *length);
    /* Each name but "." and "..", max of them at most. */
    int (*list)(void *ctx, int fd, size_t max, void (*each)(void *arg, const char *name),
                void *arg);
    /* Sends all of it to launchd. */
    int (*say)(void *ctx, const unsigned char *bytes, size_t length);
};

struct watch_paths;

/* ops is borrowed. descriptors is how many the process may have open. NULL: no memory. */
struct watch_paths *watch_paths_make(const struct watch_ops *ops, size_t descriptors);
void watch_paths_free(struct watch_paths *all);

/* Bytes from launchd (watch_wire.h). 0, or an errno value: the program has to end. */
int watch_paths_take(struct watch_paths *all, const unsigned char *bytes, size_t length);
/* The event that arm asked for came. May close the descriptor. */
void watch_paths_event(struct watch_paths *all, int fd);
/*
 * Says what the looks of the last turn found and looks at some paths that are due. All events
 * that are there must have been given first. *wait_ms is how long the program may wait for
 * the next event, or -1. 0, or an errno value: the program has to end.
 */
int watch_paths_turn(struct watch_paths *all, int *wait_ms);

#endif
