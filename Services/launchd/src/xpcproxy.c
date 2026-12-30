/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /usr/libexec/xpcproxy: the child-side half of launchd's job setup.
 * launchd spawns xpcproxy as root with the job's descriptor inherited at
 * JOBWIRE_FD (close-on-exec) and with the coalition, ports, process type,
 * session and process group and signal attributes of the job already
 * applied. xpcproxy
 * reads the request, applies the attributes that xnu does not expose to
 * posix_spawn, and replaces itself with the job through
 * POSIX_SPAWN_SETEXEC so the process id never changes.
 *
 * Setup order (Docs/spec/launchd.md): things that need root first, the user
 * drop last:
 *   RootDirectory, WorkingDirectory, resource limits, Nice, Umask, standard
 *   streams, groups, user, then exec.
 * A failed step writes "JOBFAIL <step> <errno>\n" to the descriptor and exits
 * without running the job. On a successful exec the descriptor is still
 * close-on-exec, so launchd sees EOF and no record: the exit status launchd
 * later reaps is the job's own.
 */

#include "jobwire.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef POSIX_SPAWN_SETEXEC
#define POSIX_SPAWN_SETEXEC 0x0040
#endif

static void *proxy_alloc(void *ctx, size_t size)
{
    (void)ctx;
    return malloc(size);
}

static void *proxy_realloc(void *ctx, void *ptr, size_t size)
{
    (void)ctx;
    return realloc(ptr, size);
}

static void proxy_free(void *ctx, void *ptr)
{
    (void)ctx;
    free(ptr);
}

static const struct jobwire_alloc proxy_mem = {
    NULL,
    proxy_alloc,
    proxy_realloc,
    proxy_free,
};

static void __attribute__((noreturn)) report_failure(int fd, enum jobwire_step step, int error)
{
    char record[64];
    int n = jobwire_format_failure(step, error, record, sizeof(record));

    if (n > 0) {
        (void)jobwire_write_all(fd, (const unsigned char *)record, (size_t)n);
    }
    _exit(127);
}

static int limit_resource(int key)
{
    switch (key) {
    case JOBWIRE_LIMIT_CORE:
        return RLIMIT_CORE;
    case JOBWIRE_LIMIT_CPU:
        return RLIMIT_CPU;
    case JOBWIRE_LIMIT_DATA:
        return RLIMIT_DATA;
    case JOBWIRE_LIMIT_FSIZE:
        return RLIMIT_FSIZE;
    case JOBWIRE_LIMIT_MEMLOCK:
        return RLIMIT_MEMLOCK;
    case JOBWIRE_LIMIT_NOFILE:
        return RLIMIT_NOFILE;
    case JOBWIRE_LIMIT_NPROC:
        return RLIMIT_NPROC;
    case JOBWIRE_LIMIT_RSS:
        return RLIMIT_RSS;
    case JOBWIRE_LIMIT_STACK:
        return RLIMIT_STACK;
    default:
        return -1;
    }
}

static void apply_limits(int fd, const struct jobwire_spec *spec)
{
    int i;

    for (i = 0; i < JOBWIRE_LIMIT_COUNT; i++) {
        const struct jobwire_limit *limit = &spec->limits[i];
        int resource;
        struct rlimit current;
        struct rlimit wanted;

        if (!limit->have_soft && !limit->have_hard) {
            continue;
        }
        resource = limit_resource(i);
        if (resource < 0) {
            report_failure(fd, JOBWIRE_STEP_LIMITS, EINVAL);
        }
        if (limit->have_hard) {
            rlim_t hard = limit->hard < 0 ? RLIM_INFINITY : (rlim_t)limit->hard;

            if (getrlimit(resource, &current) != 0) {
                report_failure(fd, JOBWIRE_STEP_LIMITS, errno);
            }
            wanted.rlim_max = hard;
            wanted.rlim_cur = current.rlim_cur <= hard ? current.rlim_cur : hard;
            if (setrlimit(resource, &wanted) != 0) {
                report_failure(fd, JOBWIRE_STEP_LIMITS, errno);
            }
        }
        if (limit->have_soft) {
            rlim_t soft = limit->soft < 0 ? RLIM_INFINITY : (rlim_t)limit->soft;

            if (getrlimit(resource, &current) != 0) {
                report_failure(fd, JOBWIRE_STEP_LIMITS, errno);
            }
            wanted = current;
            wanted.rlim_cur = soft;
            if (setrlimit(resource, &wanted) != 0) {
                report_failure(fd, JOBWIRE_STEP_LIMITS, errno);
            }
        }
    }
}

static void apply_groups_and_user(int fd, const struct jobwire_spec *spec)
{
    if (spec->group_set) {
        if (setgid((gid_t)spec->gid) != 0) {
            report_failure(fd, JOBWIRE_STEP_GROUPS, errno);
        }
    }
    if (spec->user_set) {
        if (spec->init_groups) {
            if (spec->user_name != NULL) {
                if (initgroups(spec->user_name, (gid_t)spec->gid) != 0) {
                    report_failure(fd, JOBWIRE_STEP_GROUPS, errno);
                }
            }
            else if (setgroups(0, NULL) != 0) {
                report_failure(fd, JOBWIRE_STEP_GROUPS, errno);
            }
        }
        else if (setgroups(0, NULL) != 0) {
            report_failure(fd, JOBWIRE_STEP_GROUPS, errno);
        }
        if (setuid((uid_t)spec->uid) != 0) {
            report_failure(fd, JOBWIRE_STEP_USER, errno);
        }
    }
}

static void lift_stdio(int fd, int *source, enum jobwire_step step)
{
    int moved;

    if (*source < 0 || *source > STDERR_FILENO) {
        return;
    }
    moved = fcntl(*source, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
    if (moved < 0) {
        report_failure(fd, step, errno);
    }
    (void)close(*source);
    *source = moved;
}

static void apply_stdio(int fd, const struct jobwire_spec *spec, int default_stdin,
                        int default_stdout, int default_stderr)
{
    int in_fd = default_stdin;
    int out_fd = default_stdout;
    int err_fd = default_stderr;

    if (spec->stdin_path != NULL) {
        in_fd = open(spec->stdin_path, O_RDONLY | O_NOCTTY | O_CLOEXEC);
        if (in_fd < 0) {
            report_failure(fd, JOBWIRE_STEP_STDIN, errno);
        }
    }
    if (spec->stdout_path != NULL) {
        out_fd =
            open(spec->stdout_path, O_WRONLY | O_CREAT | O_APPEND | O_NOCTTY | O_CLOEXEC, 0644);
    }
    if (out_fd < 0) {
        report_failure(fd, JOBWIRE_STEP_STDOUT, errno);
    }
    if (spec->stderr_path != NULL) {
        err_fd =
            open(spec->stderr_path, O_WRONLY | O_CREAT | O_APPEND | O_NOCTTY | O_CLOEXEC, 0644);
    }
    if (err_fd < 0) {
        report_failure(fd, JOBWIRE_STEP_STDERR, errno);
    }
    /* dup2(fd, fd) succeeds without clearing FD_CLOEXEC, and two opens can
     * land on the same low number as a target; move every source above 2
     * first so each dup2 replaces a different descriptor. */
    lift_stdio(fd, &in_fd, JOBWIRE_STEP_STDIN);
    lift_stdio(fd, &out_fd, JOBWIRE_STEP_STDOUT);
    lift_stdio(fd, &err_fd, JOBWIRE_STEP_STDERR);
    if (dup2(in_fd, STDIN_FILENO) < 0) {
        report_failure(fd, JOBWIRE_STEP_STDIN, errno);
    }
    if (dup2(out_fd, STDOUT_FILENO) < 0) {
        report_failure(fd, JOBWIRE_STEP_STDOUT, errno);
    }
    if (dup2(err_fd, STDERR_FILENO) < 0) {
        report_failure(fd, JOBWIRE_STEP_STDERR, errno);
    }
    (void)close(in_fd);
    (void)close(out_fd);
    (void)close(err_fd);
}

int main(int argc, char **argv)
{
    unsigned char *bytes = NULL;
    size_t length = 0;
    struct jobwire_spec spec;
    posix_spawnattr_t attr;
    int error;
    int default_stdin = -1;
    int default_stdout = -1;
    int default_stderr = -1;
    int r;
    pid_t pid = 0;

    (void)argc;
    (void)argv;
    if (fcntl(JOBWIRE_FD, F_SETFD, FD_CLOEXEC) != 0) {
        _exit(127);
    }
    error = jobwire_read_fd(JOBWIRE_FD, &proxy_mem, &bytes, &length);
    if (error != 0) {
        report_failure(JOBWIRE_FD, JOBWIRE_STEP_REQUEST, error);
    }
    error = jobwire_decode(&proxy_mem, bytes, length, &spec);
    proxy_mem.free(proxy_mem.ctx, bytes);
    if (error != 0) {
        report_failure(JOBWIRE_FD, JOBWIRE_STEP_REQUEST, error);
    }

    if (spec.stdin_path == NULL) {
        default_stdin = open("/dev/null", O_RDONLY | O_NOCTTY | O_CLOEXEC);
        if (default_stdin < 0) {
            report_failure(JOBWIRE_FD, JOBWIRE_STEP_STDIN, errno);
        }
    }
    if (spec.stdout_path == NULL) {
        default_stdout = open("/dev/null", O_WRONLY | O_NOCTTY | O_CLOEXEC);
        if (default_stdout < 0) {
            report_failure(JOBWIRE_FD, JOBWIRE_STEP_STDOUT, errno);
        }
    }
    if (spec.stderr_path == NULL) {
        default_stderr = open("/dev/null", O_WRONLY | O_NOCTTY | O_CLOEXEC);
        if (default_stderr < 0) {
            report_failure(JOBWIRE_FD, JOBWIRE_STEP_STDERR, errno);
        }
    }
    if (spec.root_directory != NULL) {
        if (chroot(spec.root_directory) != 0) {
            report_failure(JOBWIRE_FD, JOBWIRE_STEP_ROOT, errno);
        }
        if (chdir("/") != 0) {
            report_failure(JOBWIRE_FD, JOBWIRE_STEP_ROOT, errno);
        }
    }
    if (spec.working_directory != NULL) {
        if (chdir(spec.working_directory) != 0) {
            report_failure(JOBWIRE_FD, JOBWIRE_STEP_WORKING, errno);
        }
    }
    apply_limits(JOBWIRE_FD, &spec);
    if (spec.nice_set) {
        errno = 0;
        if (setpriority(PRIO_PROCESS, 0, spec.nice_value) != 0) {
            report_failure(JOBWIRE_FD, JOBWIRE_STEP_NICE, errno);
        }
    }
    if (spec.umask_set) {
        (void)umask((mode_t)spec.umask_value);
    }
    apply_stdio(JOBWIRE_FD, &spec, default_stdin, default_stdout, default_stderr);
    apply_groups_and_user(JOBWIRE_FD, &spec);

    r = posix_spawnattr_init(&attr);
    if (r != 0) {
        report_failure(JOBWIRE_FD, JOBWIRE_STEP_EXEC, r);
    }
    r = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETEXEC);
    if (r != 0) {
        report_failure(JOBWIRE_FD, JOBWIRE_STEP_EXEC, r);
    }
    r = posix_spawn(&pid, spec.program, NULL, &attr, (char *const *)spec.argv,
                    (char *const *)spec.envp);
    if (r != 0) {
        report_failure(JOBWIRE_FD, JOBWIRE_STEP_EXEC, r);
    }
    report_failure(JOBWIRE_FD, JOBWIRE_STEP_EXEC, EIO);
    return 127;
}
