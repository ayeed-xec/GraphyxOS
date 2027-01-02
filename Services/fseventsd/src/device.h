/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The records that a read of /dev/fsevents gives (bsd/sys/fsevents.h), in the compact form
 * (FSEVENTS_WANT_COMPACT_EVENTS) with extended information. Kernel-free, no state.
 */

#ifndef FSEVENTSD_DEVICE_H
#define FSEVENTSD_DEVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* MAXPATHLEN, with the 0 at the end. */
#define DEVICE_PATH_MAX 1024

/* From <sys/fsevents.h>, which the host does not have. */
enum {
    DEVICE_CREATE_FILE = 0,
    DEVICE_DELETE = 1,
    DEVICE_STAT_CHANGED = 2,
    DEVICE_RENAME = 3,
    DEVICE_CONTENT_MODIFIED = 4,
    DEVICE_EXCHANGE = 5,
    DEVICE_FINDER_INFO_CHANGED = 6,
    DEVICE_CREATE_DIR = 7,
    DEVICE_CHOWN = 8, /* chmod too */
    DEVICE_XATTR_MODIFIED = 9,
    DEVICE_XATTR_REMOVED = 10,
    DEVICE_CLONE = 14,          /* file[0] is the source */
    DEVICE_DROPPED = 999,       /* type: FSE_EVENTS_DROPPED */
    DEVICE_DROPPED_BELOW = 0x2, /* flag: FSE_CONTAINS_DROPPED_EVENTS */
};
#define DEVICE_HARD_LINK 0x80000000U /* in mode: FSE_MODE_HLINK */
#define DEVICE_LAST_LINK 0x40000000U /* in mode: FSE_MODE_LAST_HLINK */
#define DEVICE_TRUNCATED 0x10000000U /* in mode: FSE_TRUNCATED_PATH */

/* The kernel gives no information of a place that a rename takes for the first time. */
struct device_file {
    const char *path; /* in the buffer that was parsed; ends with 0 and begins with / */
    size_t length;    /* without the 0 */
    bool known;       /* the fields below were given */
    uint64_t ino;
    int32_t dev;
    uint32_t mode; /* with the FSE_MODE_ bits above those of a mode_t */
    uint32_t uid;
};

struct device_event {
    uint32_t type;  /* FSE_... */
    uint32_t flags; /* FSE_COMBINED_EVENTS, FSE_CONTAINS_DROPPED_EVENTS */
    int32_t pid;
    uint64_t time; /* mach_absolute_time */
    unsigned files;
    struct device_file file[2]; /* of a rename: from and to */
};

enum device_result {
    DEVICE_END,
    DEVICE_EVENT,
    DEVICE_MALFORMED, /* where the next record begins is not known */
};

/*
 * Reads the record at *at and moves *at behind it. Arguments of a kind it does not know are
 * skipped, as each has its length. After DEVICE_MALFORMED the rest of the buffer is lost, which the
 * caller treats like events that the kernel dropped.
 */
enum device_result device_next(const void *buffer, size_t length, size_t *at,
                               struct device_event *event);

#endif
