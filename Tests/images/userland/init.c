/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /sbin/launchd of the test root. It tells the kernel the system version, gives the console to the
 * programs of /bin, starts each with fork and exec, and tells how it ended. The root is read-only,
 * so the shell and what follows it get a tmpfs at /tmp, and the log socket one at /var/run.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

static const char *const programs[] = {
    "hello",          "hello-cli",
    "memory",         "vectors",
    "threads",        "queues",
    "images",         "processes",
    "tmpfs",          "sh",
    "shell-edit",     "job-control",
    "sh-suite",       "locale",
    "commands",       "commoncrypto",
    "corefoundation", "objc",
    "bridge",         "foundation-cf",
    "foundation",     "en0",
    "en0-denied",     "collections",
    "security",       "system-version",
    "signposts",      "kernel-version",
    "quartzcore",
};

/* The word "stress" in the boot-args asks for that program instead of the others
 * (Tests/boot/smoke-xnu-smp.sh). */
static int stress_requested(void)
{
    char args[1024];
    size_t size = sizeof(args);

    if (sysctlbyname("kern.bootargs", args, &size, NULL, 0) != 0 || size == 0)
        return 0;
    args[size < sizeof(args) ? size : sizeof(args) - 1] = '\0';
    for (const char *p = args; *p != '\0';) {
        while (*p == ' ' || *p == '\t')
            p++;
        const char *start = p;
        while (*p != '\0' && *p != ' ' && *p != '\t')
            p++;
        size_t length = (size_t)(p - start);
        if (length == strlen("stress") && memcmp(start, "stress", length) == 0)
            return 1;
    }
    return 0;
}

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

int main(void)
{
    static char *const mount_arguments[] = {"mount_tmpfs", "/private/tmp", NULL};
    static char *const run_arguments[] = {"mount_tmpfs", "/private/var/run", NULL};
    static char version[] = "26.5";
    static char *const sh_arguments[] = {"sh", "-c", "echo sh-ok", NULL};
    int failed = 0;
    static char *const stress_arguments[] = {"stress", NULL};
    const int stress = stress_requested();
    const size_t count = stress ? 1 : sizeof(programs) / sizeof(programs[0]);

    if (!open_console())
        return 43;
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("init: begin, process %d\n", getpid());
    if (stress) {
        failed += run("/bin/stress", "stress", stress_arguments);
    }
    else {
        /* What the system's launchd does. In the launchd image this program is an ordinary job:
         * the kernel takes the version from process 1 only, and /var/run is launchd's. */
        if (getpid() == 1) {
            if (sysctlbyname("kern.osproductversion", NULL, NULL, version, sizeof(version)) != 0) {
                printf("init: kern.osproductversion: %s\n", strerror(errno));
                failed++;
            }
            failed += run("/sbin/mount_tmpfs", "mount_tmpfs", run_arguments);
        }
        failed += run("/sbin/mount_tmpfs", "mount_tmpfs", mount_arguments);
    }
    for (size_t i = 0; !stress && i < count; i++) {
        char path[64];
        char *const arguments[] = {path, "one", "two", NULL};
        int shell = strcmp(programs[i], "sh") == 0;

        snprintf(path, sizeof(path), "/bin/%s", programs[i]);
        failed += run(path, programs[i], shell ? sh_arguments : arguments);
    }
    printf("init: %d of %zu programs failed\n", failed, count);
    fflush(stdout);
    return failed == 0 ? 42 : 44;
}
