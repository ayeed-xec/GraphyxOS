/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What launchd_watch.c uses of macOS and Linux names in another way; comes before the file. */

#ifndef LAUNCHD_WATCH_MAC_H
#define LAUNCHD_WATCH_MAC_H

#include <fcntl.h>
#include <stdint.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <time.h>
#include <unistd.h>

#define O_EVTONLY 0
/* Linux has no O_SEARCH; this one can be looked into and not be read, like it. */
#define O_SEARCH (O_PATH | O_DIRECTORY)
#define st_gen st_uid
#define st_mtimespec st_mtim
#define st_ctimespec st_ctim
#define CLOCK_UPTIME_RAW CLOCK_MONOTONIC
#define MNT_LOCAL 0x20 /* ST_VALID, which is always there */

static inline uint64_t clock_gettime_nsec_np(clockid_t clock)
{
    struct timespec now;

    clock_gettime(clock, &now);
    return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}

/* A process that gave up root is closed to its own user on Linux, and so to the leak
 * checker in it, unless it says otherwise. */
static inline int set_user_id(uid_t uid)
{
    int error = setuid(uid);

    return error != 0 ? error : prctl(PR_SET_DUMPABLE, 1, 0, 0, 0);
}
#define setuid set_user_id

#endif
