/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A small file system in memory with descriptors, events like EVFILT_VNODE with EV_ONESHOT,
 * mounts and a clock, and watch_paths.c on it.
 */

#ifndef LAUNCHD_WATCH_FILES_H
#define LAUNCHD_WATCH_FILES_H

#include "watch_paths.h"
#include "watch_wire.h"

#define FILES_INODES 160
#define FILES_ENTRIES 8
#define FILES_DESCRIPTORS 512
#define FILES_IDS 80
#define FILES_ROOT 0

#define MAY_READ 4u
#define MAY_SEARCH 1u

struct inode {
    enum watch_file_type type; /* 0: free */
    uint32_t mode;
    uint32_t device;
    uint32_t generation; /* not shown: only root sees it */
    uint32_t version;    /* one more for each change that has to be reported */
    uint32_t links;
    uint32_t opens;
    uint64_t size;
    unsigned char fill;
    int64_t modified_ns;
    int64_t changed_ns;
    char target[1024];
    int parent;  /* of a directory */
    int mounted; /* the root of what is mounted here, or -1 */
    int covers;  /* of the root of a mount, or -1 */
    struct {
        char name[4];
        int inode; /* -1: free */
    } entries[FILES_ENTRIES];
};

struct descriptor {
    bool used;
    bool readable;
    bool dead; /* its file system is gone */
    bool armed;
    bool fired;
    int inode;
};

struct heard { /* of one id */
    size_t count;
    size_t absences; /* of them */
    unsigned char stamp[WATCH_STAMP_BYTES];
    bool has_content;
    size_t length;
    unsigned char fill;
    size_t forgotten;
    size_t notes[3];
    size_t looked;     /* answers to files_look */
    bool looked_there; /* what the last of them said */
};

struct files {
    struct watch_ops ops;
    struct watch_paths *paths;
    struct inode inodes[FILES_INODES];
    struct descriptor descriptors[FILES_DESCRIPTORS];
    size_t nopen;
    size_t most_open;
    size_t limit;
    uint32_t next_device;
    int64_t now_ns;
    int64_t tick_ns;
    int fault; /* what stat, read and list return, when not 0 */
    bool remote;
    bool still; /* the times of a directory stay when its names change, as on FAT */

    uint32_t seed;
    uint32_t change_one_in; /* steps; 0: nothing changes by itself */
    size_t changes;
    void (*between)(struct files *f);

    size_t specials_opened;
    size_t looks[FILES_INODES]; /* stat_open of the inode */
    long live;                  /* allocations */
    long fail_at;
    int say_error;
    void (*said)(struct files *f, const unsigned char *bytes, size_t length);
    void *owner;
    struct heard heard[FILES_IDS];
    unsigned char pending[WATCH_WIRE_STATE_BYTES + WATCH_WIRE_CONTENT_MAX];
};

struct files *files_new(int64_t tick_ns, size_t limit);
void files_free(struct files *f);
/* A new program on the same files; what was heard before is forgotten. */
void files_restart(struct files *f);

/* The answer to a lookup: 0 and the inode, or an errno value. */
int files_resolve(const struct files *f, const char *path, bool follow, int *inode);

/* All that a path is, by files_resolve. Two that are equal are no change. */
struct files_truth {
    int error;
    int inode;
    uint32_t type;
    uint32_t generation;
    uint32_t version;
};
struct files_truth files_truth(const struct files *f, const char *path);
/* What was heard last of the path is so, as far as it can be seen without the times. */
bool files_right(const struct files *f, enum watch_kind kind, const char *path,
                 const struct heard *heard);

/* These take the path of what they change; its directory has to be there. */
int files_make(struct files *f, const char *path, enum watch_file_type type, const char *target);
int files_write(struct files *f, const char *path, uint64_t size, unsigned char fill);
int files_remove(struct files *f, const char *path);
int files_rename(struct files *f, const char *from, const char *to);
int files_hard_link(struct files *f, const char *from, const char *to);
int files_mode(struct files *f, const char *path, uint32_t mode);
int files_old_time(struct files *f, const char *path);
int files_mount(struct files *f, const char *path);
int files_unmount(struct files *f, const char *path);
/* One of those, or none when it cannot be done. */
void files_change_something(struct files *f);

int files_ask(struct files *f, uint32_t id, enum watch_kind kind, const char *path);
int files_forget(struct files *f, uint32_t id);
int files_look(struct files *f, uint32_t id);
/* Events and turns for that long; returns what the program returned. */
int files_run(struct files *f, uint64_t ms);
void files_pass(struct files *f, uint64_t ms);

#endif
