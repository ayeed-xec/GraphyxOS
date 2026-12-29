/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /sbin/launchd of the test root. It gives the console to the programs of /bin, starts each with
 * fork and exec, and tells how it ended. The root is read-only, so the shell and what follows it
 * get a tmpfs at /tmp.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static const char *const programs[] = {
    "hello",          "hello-cli", "memory",     "threads",     "queues",   "images", "processes",
    "tmpfs",          "sh",        "shell-edit", "job-control", "sh-suite", "locale", "commands",
    "corefoundation", "objc",      "bridge",
};

/* Descriptors 0 to 2. A program that had the console as the terminal of its session
 * takes it away from everyone else when it ends, so each program gets it anew. */
static int open_console(void)
{
    for (int fd = 0; fd <= 2; fd++)
        close(fd);
    return open("/dev/console", O_RDWR | O_NOCTTY) == 0 && dup(0) == 1 && dup(0) == 2;
}

static int run(const char *path, const char *name, char *const argv[])
{
    char *const environment[] = {"PATH=/usr/bin:/bin", "HOME=/", NULL};
    int status = 0;
    pid_t child;

    fflush(stdout);
    child = fork();
    if (child == 0) {
        execve(path, argv, environment);
        fprintf(stderr, "init: %s: %s\n", path, strerror(errno));
        _exit(127);
    }
    if (child < 0 || waitpid(child, &status, 0) != child || !open_console()) {
        printf("init: %s: %s\n", name, strerror(errno));
        return 1;
    }
    if (WIFSIGNALED(status))
        printf("init: %s was ended by signal %d\n", name, WTERMSIG(status));
    else
        printf("init: %s exited with %d\n", name, WEXITSTATUS(status));
    return status != 0;
}

static int console_init(void)
{
    int fd;

    fd = open("/dev/console", O_RDWR | O_NOCTTY);
    if (fd < 0)
        return -1;
    if (fd != STDOUT_FILENO && dup2(fd, STDOUT_FILENO) < 0)
        return -1;
    if (fd != STDERR_FILENO && dup2(fd, STDERR_FILENO) < 0)
        return -1;
    if (fd > STDERR_FILENO)
        close(fd);
    return 0;
}

int main(void)
{
    static char *const mount_arguments[] = {"mount_tmpfs", "/private/tmp", NULL};
    static char *const sh_arguments[] = {"sh", "-c", "echo sh-ok", NULL};
    int failed = 0;

    if (!open_console())
        return 43;
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("init: begin, process %d\n", getpid());
    failed += run("/sbin/mount_tmpfs", "mount_tmpfs", mount_arguments);
    for (size_t i = 0; i < sizeof(programs) / sizeof(programs[0]); i++) {
        char path[64];
        char *const arguments[] = {path, "one", "two", NULL};
        int shell = strcmp(programs[i], "sh") == 0;

        snprintf(path, sizeof(path), "/bin/%s", programs[i]);
        failed += run(path, programs[i], shell ? sh_arguments : arguments);
    }
    printf("init: %d of %zu programs failed\n", failed, sizeof(programs) / sizeof(programs[0]));
    fflush(stdout);
    return failed == 0 ? 42 : 44;
}
