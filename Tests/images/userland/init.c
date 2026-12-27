/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /sbin/launchd of the test root. It gives the console to the programs of /bin, starts each with
 * fork and exec, and tells how it ended.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static const char *const programs[] = {
    "hello",     "hello-cli", "memory", "threads",    "queues",   "images",
    "processes", "tmpfs",     "sh",     "shell-edit", "sh-suite", "locale",
    "commands",
};

static int run(const char *name)
{
    char path[64];
    char *const sh_arguments[] = {path, "-c", "echo sh-ok", NULL};
    char *const arguments[] = {path, "one", "two", NULL};
    char *const *argv = strcmp(name, "sh") == 0 ? sh_arguments : arguments;
    char *const environment[] = {"PATH=/usr/bin:/bin", "HOME=/", NULL};
    int status = 0;
    pid_t child;

    snprintf(path, sizeof(path), "/bin/%s", name);
    fflush(stdout);
    child = fork();
    if (child == 0) {
        execve(path, argv, environment);
        fprintf(stderr, "init: %s: %s\n", path, strerror(errno));
        _exit(127);
    }
    if (child < 0 || waitpid(child, &status, 0) != child) {
        printf("init: %s: %s\n", name, strerror(errno));
        return 1;
    }
    if (WIFSIGNALED(status))
        printf("init: %s was ended by signal %d\n", name, WTERMSIG(status));
    else
        printf("init: %s exited with %d\n", name, WEXITSTATUS(status));
    return status != 0;
}

int main(void)
{
    int failed = 0;

    if (open("/dev/console", O_RDWR) != 0 || dup(0) != 1 || dup(0) != 2)
        return 43;
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("init: begin, process %d\n", getpid());
    for (size_t i = 0; i < sizeof(programs) / sizeof(programs[0]); i++)
        failed += run(programs[i]);
    printf("init: %d of %zu programs failed\n", failed, sizeof(programs) / sizeof(programs[0]));
    fflush(stdout);
    return failed == 0 ? 42 : 44;
}
