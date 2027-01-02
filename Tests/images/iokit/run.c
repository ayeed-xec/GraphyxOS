// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "run.h"

#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "check.h"

extern char **environ;

pid_t start(const char *const argv[], int *from)
{
    posix_spawn_file_actions_t actions;
    int ends[2];
    pid_t child = -1;

    if (pipe(ends) != 0)
        return -1;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, ends[1], STDERR_FILENO);
    posix_spawn_file_actions_addclose(&actions, ends[0]);
    posix_spawn_file_actions_addclose(&actions, ends[1]);
    if (posix_spawn(&child, argv[0], &actions, NULL, (char *const *)argv, environ) != 0)
        child = -1;
    posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    *from = ends[0];
    return child;
}

struct ran finish(pid_t child, int from)
{
    struct ran ran = {calloc(1, 1), 0, -1};
    char some[4096];
    ssize_t count;
    int status;

    while ((count = read(from, some, sizeof(some))) > 0) {
        ran.out = reallocf(ran.out, ran.length + (size_t)count + 1);
        if (ran.out == NULL)
            abort();
        memcpy(ran.out + ran.length, some, (size_t)count);
        ran.length += (size_t)count;
        ran.out[ran.length] = 0;
    }
    close(from);
    if (waitpid(child, &status, 0) == child && WIFEXITED(status))
        ran.status = WEXITSTATUS(status);
    return ran;
}

struct ran run(const char *const argv[])
{
    int from = -1;
    pid_t child = start(argv, &from);

    CHECK(child > 0);
    if (child <= 0)
        return (struct ran){calloc(1, 1), 0, -1};
    return finish(child, from);
}

int occurrences(const char *in, const char *of)
{
    int count = 0;

    for (const char *at = in; (at = strstr(at, of)) != NULL; at += strlen(of))
        count++;
    return count;
}
