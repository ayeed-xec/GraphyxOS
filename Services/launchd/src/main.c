/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /sbin/launchd: process 1. Loads the system launch daemons, tells the kernel
 * it reached main (sysctl kern.initproc_spawned, Kernel/xnu/bsd/kern/
 * kern_exit.c), then runs the serial event loop until asked to shut down.
 */

#include "launchd.h"
#include "platform.h"

const struct platform *posix_platform(void);

static const char *const system_load_paths[] = {
    "/System/Library/LaunchDaemons",
    "/Library/LaunchDaemons",
};

int main(void)
{
    const struct platform *platform = posix_platform();
    struct runtime rt;
    int status;

    (void)runtime_init(&rt, platform, system_load_paths,
                       sizeof(system_load_paths) / sizeof(system_load_paths[0]));
    (void)runtime_load(&rt);
    (void)platform->sysctl_initproc_spawned(platform->ctx);
    runtime_run(&rt, 0);
    status = rt.shutting_down ? 0 : 1;
    runtime_free(&rt);
    platform->exit(platform->ctx, status);
    return status;
}
