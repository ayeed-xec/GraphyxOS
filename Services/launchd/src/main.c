/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /sbin/launchd: process 1. Loads the system launch daemons, tells the kernel
 * it reached main (sysctl kern.initproc_spawned, Kernel/xnu/bsd/kern/
 * kern_exit.c), then runs the serial event loop until asked to shut down.
 * Process 1 never exits: after shutdown, and on any startup failure, it keeps
 * reaping its children and parks once none are left.
 */

#include "launchd.h"
#include "platform.h"

#include <errno.h>
#include <sys/wait.h>
#include <unistd.h>

const struct platform *posix_platform(void);

static const char *const system_load_paths[] = {
    "/System/Library/LaunchDaemons",
    "/Library/LaunchDaemons",
};

static void __attribute__((noreturn)) park_forever(void)
{
    for (;;) {
        int status;
        pid_t pid = waitpid(-1, &status, 0);

        if (pid < 0 && errno == ECHILD) {
            pause();
        }
    }
}

int main(void)
{
    const struct platform *platform = posix_platform();
    struct runtime rt;
    int error;

    if (platform == NULL) {
        static const char message[] = "[E] launchd: platform init failed; process 1 stays alive\n";

        (void)write(STDERR_FILENO, message, sizeof(message) - 1);
        park_forever();
    }
    error = runtime_init(&rt, platform, system_load_paths,
                         sizeof(system_load_paths) / sizeof(system_load_paths[0]));
    if (error != 0) {
        static const char message[] = "[E] launchd: runtime init failed; process 1 stays alive\n";

        (void)write(STDERR_FILENO, message, sizeof(message) - 1);
        park_forever();
    }
    (void)runtime_load(&rt);
    (void)platform->sysctl_initproc_spawned(platform->ctx);
    runtime_run(&rt, 0);
    log_message(&rt.log, LOG_NOTE, "shutdown complete; process 1 stays alive");
    runtime_free(&rt);
    park_forever();
}
