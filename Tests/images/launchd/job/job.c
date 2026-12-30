/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* A job launchd starts in the L1 test image. Each tag exercises one part of
 * the L1 contract:
 *   ok / fail        argument, environment and umask report; fail exits 3
 *   keys             everything xpcproxy applied: ids, groups, cwd, umask,
 *                    nice, limits, stdin, argv, environment
 *   reader           copies /private/tmp/keys.out and keys.err to the console
 *   orphan <tag>     forks a child that writes after two seconds; launchd
 *                    kills it with its process group unless AbandonProcessGroup
 *   crash            kills itself with SIGSEGV so the throttle can be observed
 *   stubborn         ignores SIGTERM until ExitTimeOut's SIGKILL
 *   stopper          waits for every marker, checks kill(1, SIGTERM) is EPERM,
 *                    then calls reboot(RB_HALT); the kernel signals process 1 */

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define MARKER_DIR "/private/tmp"

static void mark_done(const char *tag)
{
    char path[256];
    int tries;

    snprintf(path, sizeof(path), "%s/done-%s", MARKER_DIR, tag);
    for (tries = 0; tries < 1000; tries++) {
        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);

        if (fd >= 0) {
            close(fd);
            return;
        }
        if (errno != EROFS && errno != ENOENT) {
            return;
        }
        usleep(10000);
    }
}

static int marker_exists(const char *tag)
{
    char path[256];
    struct stat st;

    snprintf(path, sizeof(path), "%s/done-%s", MARKER_DIR, tag);
    return stat(path, &st) == 0;
}

/* Counts the starts of a job that launchd restarts, up to three: <tag>-1 to <tag>-3. */
static void mark_start(const char *tag)
{
    char name[64];
    int start;

    for (start = 1; start <= 3; start++) {
        snprintf(name, sizeof(name), "%s-%d", tag, start);
        if (!marker_exists(name)) {
            mark_done(name);
            return;
        }
    }
}

static int group_cmp(const void *a, const void *b)
{
    gid_t x = *(const gid_t *)a;
    gid_t y = *(const gid_t *)b;

    return (x > y) - (x < y);
}

static void run_keys(int argc, char **argv)
{
    char cwd[512];
    char stdin_line[128];
    const char *env = getenv("GRAPH_TEST");
    const char *second = getenv("GRAPH_SECOND");
    const char *path = getenv("PATH");
    struct rlimit rl;
    gid_t gids[64];
    int ngroups = getgroups(64, gids);
    int i;
    mode_t mask;
    int nice;

    if (getcwd(cwd, sizeof(cwd)) == NULL) {
        snprintf(cwd, sizeof(cwd), "(error)");
    }
    mask = umask(0);
    (void)umask(mask);
    errno = 0;
    nice = getpriority(PRIO_PROCESS, 0);
    if (getrlimit(RLIMIT_NOFILE, &rl) != 0) {
        rl.rlim_cur = rl.rlim_max = 0;
    }
    if (ngroups < 0) {
        ngroups = 0;
    }
    qsort(gids, (size_t)ngroups, sizeof(gids[0]), group_cmp);
    stdin_line[0] = '\0';
    if (fgets(stdin_line, sizeof(stdin_line), stdin) == NULL) {
        strcpy(stdin_line, "(eof)");
    }
    stdin_line[strcspn(stdin_line, "\r\n")] = '\0';

    printf("keys: pid=%d\n", (int)getpid());
    printf("keys: uid=%u gid=%u egid=%u\n", (unsigned)getuid(), (unsigned)getgid(),
           (unsigned)getegid());
    printf("keys: groups=");
    for (i = 0; i < ngroups; i++) {
        printf("%s%u", i > 0 ? "," : "", (unsigned)gids[i]);
    }
    printf("\n");
    printf("keys: cwd=%s\n", cwd);
    printf("keys: umask=%03o\n", (unsigned)mask);
    printf("keys: nice=%d\n", nice);
    printf("keys: nofile=%llu/%llu\n", (unsigned long long)rl.rlim_cur,
           (unsigned long long)rl.rlim_max);
    printf("keys: argv0=%s argc=%d\n", argv[0], argc);
    printf("keys: env=%s second=%s path=%s\n", env != NULL ? env : "(unset)",
           second != NULL ? second : "(unset)", path != NULL ? path : "(unset)");
    printf("keys: stdin=%s\n", stdin_line);
    fprintf(stderr, "keys: err-marker\n");
    printf("keys: done\n");
    fflush(stdout);
    fflush(stderr);
    mark_done("keys");
}

static void run_reader(void)
{
    char line[512];
    FILE *f;
    int tries;
    int ready = 0;

    for (tries = 0; tries < 1200 && !ready; tries++) {
        int saw_err = 0;

        f = fopen(MARKER_DIR "/keys.err", "r");
        if (f != NULL) {
            while (fgets(line, sizeof(line), f) != NULL) {
                if (strstr(line, "keys: err-marker") != NULL) {
                    saw_err = 1;
                }
            }
            fclose(f);
        }
        f = fopen(MARKER_DIR "/keys.out", "r");
        if (f != NULL) {
            int saw_done = 0;

            while (fgets(line, sizeof(line), f) != NULL) {
                if (strstr(line, "keys: done") != NULL) {
                    saw_done = 1;
                }
            }
            fclose(f);
            if (saw_done && saw_err) {
                ready = 1;
                break;
            }
        }
        usleep(100000);
    }
    if (!ready) {
        printf("reader: timeout\n");
        fflush(stdout);
        mark_done("reader");
        return;
    }
    f = fopen(MARKER_DIR "/keys.out", "r");
    if (f != NULL) {
        while (fgets(line, sizeof(line), f) != NULL) {
            line[strcspn(line, "\r\n")] = '\0';
            printf("reader: out-line: %s\n", line);
        }
        fclose(f);
    }
    f = fopen(MARKER_DIR "/keys.err", "r");
    if (f != NULL) {
        while (fgets(line, sizeof(line), f) != NULL) {
            line[strcspn(line, "\r\n")] = '\0';
            printf("reader: err-line: %s\n", line);
        }
        fclose(f);
    }
    fflush(stdout);
    mark_done("reader");
}

static void run_orphan(const char *tag)
{
    pid_t child = fork();

    if (child == 0) {
        usleep(2000000);
        printf("orphan: survived tag=%s pid=%d\n", tag, (int)getpid());
        fflush(stdout);
        mark_done(tag);
        _exit(0);
    }
    printf("job: orphan parent tag=%s child=%d\n", tag, (int)child);
    fflush(stdout);
    mark_done(tag);
    _exit(0);
}

static void run_stopper(void)
{
    static const char *const wait_for[] = {
        "keys", "reader", "abandon-true", "crash-3", "fail-3",
    };
    int tries, i;
    int missing = 1;

    for (tries = 0; tries < 1200; tries++) {
        missing = 0;
        for (i = 0; i < (int)(sizeof(wait_for) / sizeof(wait_for[0])); i++) {
            if (!marker_exists(wait_for[i])) {
                missing = 1;
            }
        }
        if (!missing) {
            break;
        }
        usleep(100000);
    }
    if (missing) {
        printf("job: stopper timeout\n");
        fflush(stdout);
    }
    else {
        sleep(3);
        errno = 0;
        if (kill(1, SIGTERM) == 0 || errno != EPERM) {
            printf("job: stopper kill(1, SIGTERM) did not fail with EPERM: %d\n", errno);
        }
        else {
            printf("job: stopper kill(1, SIGTERM) failed with EPERM\n");
            printf("job: stopper calling reboot(RB_HALT)\n");
            fflush(stdout);
            if (reboot(RB_HALT) != 0) {
                printf("job: stopper reboot failed: %d\n", errno);
            }
        }
    }
    fflush(stdout);
    for (;;) {
        pause();
    }
}

int main(int argc, char **argv)
{
    const char *tag = argc > 1 ? argv[1] : "none";
    const char *env = getenv("GRAPH_TEST");
    mode_t mask;
    int i;

    if (strcmp(tag, "keys") == 0) {
        run_keys(argc, argv);
        return 0;
    }
    if (strcmp(tag, "reader") == 0) {
        run_reader();
        return 0;
    }
    if (strcmp(tag, "orphan") == 0) {
        run_orphan(argc > 2 ? argv[2] : "none");
        return 0;
    }
    if (strcmp(tag, "crash") == 0) {
        printf("job: crash pid=%d\n", (int)getpid());
        fflush(stdout);
        mark_start(tag);
        raise(SIGSEGV);
        return 0;
    }
    if (strcmp(tag, "stubborn") == 0) {
        signal(SIGTERM, SIG_IGN);
        signal(SIGINT, SIG_IGN);
        printf("job: stubborn pid=%d ignoring SIGTERM\n", (int)getpid());
        fflush(stdout);
        for (;;) {
            pause();
        }
    }
    if (strcmp(tag, "stopper") == 0) {
        run_stopper();
        return 0;
    }

    mask = umask(0);
    (void)umask(mask);
    printf("job: %s argc=%d umask=%03o env=%s\n", tag, argc, (unsigned)mask,
           env != NULL ? env : "(unset)");
    for (i = 1; i < argc; i++) {
        printf("job: arg %d [%s]\n", i, argv[i]);
    }
    fflush(stdout);
    if (strcmp(tag, "stdio") == 0) {
        struct stat s1;
        struct stat s2;

        printf("job: stdio-leak stdout\n");
        fflush(stdout);
        fprintf(stderr, "job: stdio-leak stderr\n");
        fflush(stderr);
        if (fstat(STDOUT_FILENO, &s1) != 0 || fstat(STDERR_FILENO, &s2) != 0) {
            return 1;
        }
        if (!S_ISCHR(s1.st_mode) || !S_ISCHR(s2.st_mode)) {
            return 1;
        }
        if (s1.st_rdev != makedev(3, 2) || s2.st_rdev != makedev(3, 2)) {
            return 1;
        }
        return 0;
    }
    if (strcmp(tag, "session") == 0) {
        pid_t self = getpid();
        pid_t sid = getsid(0);
        pid_t pgrp = getpgrp();

        if (sid == self && pgrp == self) {
            printf("job: session sid=self pgrp=self\n");
            fflush(stdout);
            return 0;
        }
        printf("job: session sid=%d pgrp=%d pid=%d mismatch\n", (int)sid, (int)pgrp, (int)self);
        fflush(stdout);
        return 1;
    }
    if (strcmp(tag, "refused") == 0) {
        printf("job: refused ran\n");
        fflush(stdout);
        return 0;
    }
    if (strcmp(tag, "fail") == 0) {
        mark_start(tag);
        return 3;
    }
    return 0;
}
