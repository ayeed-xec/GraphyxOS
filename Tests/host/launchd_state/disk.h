/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A directory on a disk that can lose its power, behind struct state_files.
 *
 * Until a sync each write call, the size, the mode and each name of the directory
 * reaches the disk or does not, one apart from the other. That is worse than any real
 * file system. With ordered set the names go to the disk in the order of the calls, as
 * a journal keeps them.
 */

#ifndef LAUNCHD_STATE_DISK_H
#define LAUNCHD_STATE_DISK_H

#include "state_file_ops.h"

#define DISK_NODES 32
#define DISK_NAMES 32
#define DISK_BYTES 64
#define DISK_CHUNKS 10
#define DISK_CHANGES 8
#define DISK_FDS 4
#define DISK_DIRECTORY 1000
#define DISK_SNAPSHOTS 640
#define DISK_OWNER 0
#define NO_NODE (-1)

enum disk_call {
    CALL_OPEN,
    CALL_STAT,
    CALL_CHMOD,
    CALL_READ,
    CALL_WRITE,
    CALL_SYNC,
    CALL_LINK,
    CALL_RENAME,
    CALL_UNLINK,
    CALL_LIST,
    CALL_RANDOM,
    CALL_KINDS,
};

struct disk_node {
    bool used;
    bool lost; /* a sync failed: the next one says 0 and saves nothing */
    uid_t uid;
    mode_t mode;
    unsigned char bytes[DISK_BYTES];
    size_t size;
    mode_t kept_mode;
    unsigned char kept[DISK_BYTES];
    size_t kept_size;
    struct {
        size_t at, length;
    } chunks[DISK_CHUNKS];
    size_t nchunks;
    unsigned counted; /* a link count that is not that of the names; 0: count them */
};

struct disk_name {
    char text[80];
    int node[DISK_CHANGES]; /* [0] is on the disk, the last one is seen */
    unsigned when[DISK_CHANGES];
    size_t n;
};

struct disk {
    struct disk_node nodes[DISK_NODES];
    struct disk_name names[DISK_NAMES];
    mode_t mode; /* of the directory */
    uid_t uid;
    unsigned changes;
    bool ordered;
    bool no_medium; /* sync_medium is not supported and sync is enough */
    bool no_links;
    const char *busy; /* no rename of or to this name works, as for a mount point */
    struct {
        bool used;
        int node;
        size_t at;
        bool write;
    } fds[DISK_FDS];

    /* Faults: calls that match kinds are counted, and fail_at (from 1) fails. */
    unsigned kinds;
    int calls;
    int fail_at;
    bool sticky;    /* and all after it */
    bool done_also; /* does it and then says it failed */
    int error;
    enum disk_call failed; /* the kind of the last call that failed */
    unsigned failed_kinds; /* those of all */
    bool no_memory;
    int more; /* what stat says beyond the true size */
    int bad_calls;
    unsigned random;

    struct disk_record *record; /* what the disk was after each call, or NULL */
};

struct disk_record {
    size_t n;
    struct disk at[DISK_SNAPSHOTS];
};

void disk_init(struct disk *disk);
struct state_files disk_files(struct disk *disk);
/* A file that is on the disk. */
int disk_put(struct disk *disk, const char *name, mode_t mode, const char *text);
/* What the program sees under the name, or NO_NODE. */
int disk_find(const struct disk *disk, const char *name);
/* What a sync has put under the name, or NO_NODE. */
int disk_synced(const struct disk *disk, const char *name);
size_t disk_count(const struct disk *disk, const char *part);
bool disk_open_files(const struct disk *disk);
/* The disk after a power cut, in the index-th way; false when there are not so many. */
bool disk_cut(const struct disk *disk, unsigned long index, struct disk *after);

#endif
