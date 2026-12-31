/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What launchd_unmount does with the list of mounts, without any system call
 * (Docs/spec/launchd.md, "The disks", ADR-431).
 */

#ifndef LAUNCHD_UNMOUNT_PLAN_H
#define LAUNCHD_UNMOUNT_PLAN_H

#include "shutdown.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __APPLE__
#include <sys/param.h>
/* After sys/param.h. */
#include <sys/mount.h>

typedef struct statfs mount_entry;
#else
/* The part of xnu's struct statfs and of its flags that is used here, for the host suite. */
#define MNT_RDONLY 0x00000001
#define MNT_SYNCHRONOUS 0x00000002
#define MNT_NOEXEC 0x00000004
#define MNT_NOSUID 0x00000008
#define MNT_NODEV 0x00000010
#define MNT_UNION 0x00000020
#define MNT_ASYNC 0x00000040
#define MNT_CPROTECT 0x00000080
#define MNT_REMOVABLE 0x00000200
#define MNT_QUARANTINE 0x00000400
#define MNT_ROOTFS 0x00004000
#define MNT_UPDATE 0x00010000
#define MNT_NOBLOCK 0x00020000
#define MNT_FORCE 0x00080000
#define MNT_DONTBROWSE 0x00100000
#define MNT_IGNORE_OWNERSHIP 0x00200000
#define MNT_AUTOMOUNTED 0x00400000
#define MNT_DEFWRITE 0x02000000
#define MNT_NOATIME 0x10000000
#define MNT_STRICTATIME 0x80000000
#define MNT_NOWAIT 2

typedef struct {
    struct {
        int32_t val[2];
    } f_fsid;
    uint32_t f_flags;
    char f_fstypename[16];
    char f_mntonname[1024];
    char f_mntfromname[1024];
} mount_entry;
#endif

/*
 * One more kind of record beside those of shutdown.h: the program begins with this path, and
 * the next call may never come back. An empty path is sync(2). The error is 0.
 */
#define UNMOUNT_AT 4

struct unmount_ops {
    void *ctx;
    /*
     * The mounts, the oldest first, as many as there is room for: their number, or all there
     * are when `mounts` is NULL, or the negative of an errno value. It must not ask the file
     * systems, as one of them may hang.
     */
    int (*list)(void *ctx, mount_entry *mounts, int room);
    /* 0 or an errno value. */
    int (*unmount)(void *ctx, const char *path, int flags);
    int (*update)(void *ctx, const mount_entry *mount, int flags);
    void (*sync)(void *ctx);
    /* What cannot be said is lost: the work goes on. */
    void (*say)(void *ctx, const unsigned char record[UNMOUNT_RECORD_BYTES]);
    void *(*alloc)(void *ctx, size_t size);
    void (*free)(void *ctx, void *memory);
};

/* 0 when all is written, and unmounted or read-only; else an errno value. */
int unmount_everything(const struct unmount_ops *ops);

#endif
