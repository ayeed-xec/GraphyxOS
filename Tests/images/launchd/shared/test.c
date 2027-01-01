/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "test.h"

#include "guest.h"

#include <errno.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

const char *test_name = "test";

/* One write for a line, so that lines of two jobs do not mix. */
static void print_line(const char *format, va_list arguments, const char *end)
{
    char line[1024];

    vsnprintf(line, sizeof(line), format, arguments);
    printf("%s: %s%s\n", test_name, line, end);
    fflush(stdout);
}

void say(const char *format, ...)
{
    va_list arguments;

    va_start(arguments, format);
    print_line(format, arguments, "");
    va_end(arguments);
}

void check(bool ok, const char *format, ...)
{
    va_list arguments;

    if (ok) {
        return;
    }
    va_start(arguments, format);
    print_line(format, arguments, "; FAIL");
    va_end(arguments);
    mark_done("xpc-failed");
    _exit(1);
}

void wait_marker(const char *marker)
{
    int tries;

    for (tries = 0; tries < WAIT_SECONDS * 10; tries++) {
        if (marker_exists(marker)) {
            return;
        }
        usleep(100000);
    }
    check(false, "waited too long for %s", marker);
}

uint64_t now_us(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000 + (uint64_t)now.tv_nsec / 1000;
}

pid_t spawn_piped(const char *path, char *const *arguments, char *const *environment, int *from)
{
    posix_spawn_file_actions_t actions;
    int pipes[2];
    pid_t pid = 0;
    int error;

    check(pipe(pipes) == 0, "pipe: %d", errno);
    check(posix_spawn_file_actions_init(&actions) == 0, "no memory for a spawn");
    posix_spawn_file_actions_adddup2(&actions, pipes[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, pipes[1], STDERR_FILENO);
    posix_spawn_file_actions_addclose(&actions, pipes[0]);
    posix_spawn_file_actions_addclose(&actions, pipes[1]);
    error = posix_spawn(&pid, path, &actions, NULL, arguments, environment);
    check(error == 0, "cannot run %s: %d", path, error);
    posix_spawn_file_actions_destroy(&actions);
    close(pipes[1]);
    *from = pipes[0];
    return pid;
}

int read_and_reap(pid_t pid, int from, char *text, size_t size)
{
    size_t used = 0;
    ssize_t n;
    int status = 0;

    while (used < size - 1 && (n = read(from, text + used, size - 1 - used)) != 0) {
        if (n < 0) {
            check(errno == EINTR, "read: %d", errno);
            continue;
        }
        used += (size_t)n;
    }
    text[used] = '\0';
    close(from);
    while (waitpid(pid, &status, 0) < 0) {
        check(errno == EINTR, "waitpid: %d", errno);
    }
    return status;
}
