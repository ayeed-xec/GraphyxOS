/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /usr/libexec/launchd_unmount: writes and unmounts the disks before launchd calls reboot(2),
 * so that process 1 never waits for one that hangs (Docs/spec/launchd.md, "The disks",
 * ADR-431). launchd starts it as root when no job runs any more:
 *
 *   launchd_unmount 0
 *
 * Descriptor 3 is a socket to launchd, which gets one record (shutdown.h, unmount_plan.h) for
 * each step and for each thing that did not work. The program has no deadline of its own;
 * launchd ends it. The exit status is 0 when everything is written, and unmounted or
 * read-only, else an errno value.
 */

#include "unmount_plan.h"

#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define CHANNEL 3 /* HELPER_DESCRIPTOR of helper.h */

#ifdef __APPLE__
#define system_mounts getfsstat
#define system_unmount unmount
#define system_mount mount
#define system_sync sync
#else
/*
 * Without a definition here, so that a build for another system cannot touch the one it runs
 * on: the host suite brings its own.
 */
int system_mounts(mount_entry *mounts, int bytes, int flags);
int system_unmount(const char *path, int flags);
int system_mount(const char *type, const char *path, int flags, void *data);
void system_sync(void);
#endif

/* No mount has its kind in more bytes than that; the first is the path of a device. */
#define MOUNT_DATA_BYTES 1024

static int list_mounts(void *ctx, mount_entry *mounts, int room)
{
    int count;

    (void)ctx;
    /* MNT_NOWAIT: what the kernel knows, without a question to a file system. */
    count = system_mounts(mounts, mounts != NULL ? room * (int)sizeof(*mounts) : 0, MNT_NOWAIT);
    return count < 0 ? -errno : count;
}

static int unmount_path(void *ctx, const char *path, int flags)
{
    (void)ctx;
    return system_unmount(path, flags) != 0 ? errno : 0;
}

static int update_mount(void *ctx, const mount_entry *m, int flags)
{
    /* The kernel reads it even for an update. All zero names no device, so it keeps its own. */
    static _Alignas(16) unsigned char data[MOUNT_DATA_BYTES];

    (void)ctx;
    memset(data, 0, sizeof(data));
    return system_mount(m->f_fstypename, m->f_mntonname, flags, data) != 0 ? errno : 0;
}

static void write_disks(void *ctx)
{
    (void)ctx;
    system_sync();
}

static void say(void *ctx, const unsigned char record[UNMOUNT_RECORD_BYTES])
{
    bool *deaf = ctx;
    size_t sent = 0;

    while (!*deaf && sent < UNMOUNT_RECORD_BYTES) {
        ssize_t n = write(CHANNEL, record + sent, UNMOUNT_RECORD_BYTES - sent);

        if (n > 0) {
            sent += (size_t)n;
        }
        else if (n == 0 || errno != EINTR) {
            *deaf = true;
        }
    }
}

static void *memory_get(void *ctx, size_t size)
{
    (void)ctx;
    return malloc(size);
}

static void memory_put(void *ctx, void *memory)
{
    (void)ctx;
    free(memory);
}

int main(int argc, char **argv)
{
    bool deaf = false;
    const struct unmount_ops ops = {
        .ctx = &deaf,
        .list = list_mounts,
        .unmount = unmount_path,
        .update = update_mount,
        .sync = write_disks,
        .say = say,
        .alloc = memory_get,
        .free = memory_put,
    };
    int type = 0;
    socklen_t size = sizeof(type);

    /* Nobody but launchd has a use for this, and by hand it would do harm. */
    if (argc != 2 || strcmp(argv[1], "0") != 0 ||
        getsockopt(CHANNEL, SOL_SOCKET, SO_TYPE, &type, &size) != 0) {
        return EINVAL;
    }
    (void)signal(SIGPIPE, SIG_IGN);
    if (chdir("/") != 0) {
        /* Then its own directory may be busy, and that is reported. */
    }
    return unmount_everything(&ops);
}
