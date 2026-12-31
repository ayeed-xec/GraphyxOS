/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The FreeBSD sh test suite, shipped at /usr/share/sh-tests, run with the
 * image's /bin/sh. A test file's suffix is the exit status it must end with;
 * a .stdout or .stderr file beside it is what it must print. A test that does
 * not pass is skipped only when it is named in allowed_skips, which gives the
 * reason it cannot pass here (ADR-195). Any other test that does not pass is a
 * failure, and so is a named one that passes or that the suite no longer has.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SUITE_DIR "/usr/share/sh-tests"
#define CAPTURE_MAX (256 * 1024)
/* Only for a test that hangs. On an emulated CPU a program takes 0.1 s to 0.3 s
 * to start: builtins/cd2.0, which runs mkdir 150 times, took 41 s to 58 s on a
 * busy host and the next slowest 15 s. The slowest are printed at the end. */
#define TEST_TIMEOUT_MS 180000
#define SLOWEST 5
/* Runs a test with its signals a second later. */
#define LATE_SIGNALS "kill() { sleep 1; command kill \"$@\"; }; . \"$0\""

struct allowed_skip {
    const char *name;
    const char *reason;
};

static const struct allowed_skip allowed_skips[] = {
    {"builtins/command7.0", "FreeBSD's /libexec/ld-elf.so.1 is not in the image"},
    {"builtins/locale1.0", "the nl_NL.ISO8859-1 messages are not in the image"},
    {"builtins/type2.0", "FreeBSD's /libexec/ld-elf.so.1 is not in the image"},
    {"execution/fork1.0", "ps -o comm= prints argv[0], /bin/sh, on macOS; commands.c checks it"},
    {"execution/fork2.0", "ps -o comm= prints argv[0], /bin/sleep, on macOS; commands.c checks it"},
    {"expansion/pathname6.0", "FreeBSD's en_US.US-ASCII sort order is not in the image"},
};

static const struct allowed_skip *find_allowed_skip(const char *rel)
{
    size_t i;

    for (i = 0; i < sizeof(allowed_skips) / sizeof(allowed_skips[0]); i++)
        if (strcmp(rel, allowed_skips[i].name) == 0)
            return (&allowed_skips[i]);
    return (NULL);
}

struct bytes {
    char *p;
    size_t len;
    size_t cap;
};

static char **tests;
static size_t ntests;
static size_t captests;

static struct bytes out;
static struct bytes err;

static void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n);

    if (q == NULL) {
        printf("sh-suite: out of memory\n");
        exit(1);
    }
    return (q);
}

static void add_test(const char *path)
{
    if (ntests == captests) {
        captests = captests == 0 ? 64 : captests * 2;
        tests = xrealloc(tests, captests * sizeof(*tests));
    }
    tests[ntests++] = strdup(path);
    if (tests[ntests - 1] == NULL) {
        printf("sh-suite: out of memory\n");
        exit(1);
    }
}

static int is_test_name(const char *name)
{
    const char *dot = strrchr(name, '.');

    if (dot == NULL || dot == name || dot[1] == '\0')
        return (0);
    for (dot++; *dot != '\0'; dot++)
        if (*dot < '0' || *dot > '9')
            return (0);
    return (1);
}

static void walk(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;

    if (d == NULL) {
        printf("sh-suite: %s: %s\n", dir, strerror(errno));
        exit(1);
    }
    while ((e = readdir(d)) != NULL) {
        struct stat st;
        size_t n;
        char *path;

        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        n = strlen(dir) + strlen(e->d_name) + 2;
        path = xrealloc(NULL, n);
        snprintf(path, n, "%s/%s", dir, e->d_name);
        if (stat(path, &st) != 0) {
            free(path);
            continue;
        }
        if (S_ISDIR(st.st_mode))
            walk(path);
        else if (S_ISREG(st.st_mode) && is_test_name(e->d_name))
            add_test(path);
        free(path);
    }
    closedir(d);
}

static int compare_paths(const void *a, const void *b)
{
    return (strcmp(*(char *const *)a, *(char *const *)b));
}

static void reset_bytes(struct bytes *b)
{
    b->len = 0;
    if (b->p != NULL)
        b->p[0] = '\0';
}

static void append_bytes(struct bytes *b, const char *data, size_t n)
{
    size_t room;

    if (b->len >= CAPTURE_MAX)
        return;
    if (n > CAPTURE_MAX - b->len)
        n = CAPTURE_MAX - b->len;
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap == 0 ? 4096 : b->cap;

        while (cap < b->len + n + 1)
            cap *= 2;
        b->p = xrealloc(b->p, cap);
        b->cap = cap;
    }
    memcpy(b->p + b->len, data, n);
    b->len += n;
    b->p[b->len] = '\0';
}

static int read_fixture(const char *path, struct bytes *b)
{
    char buf[4096];
    ssize_t n;
    int fd;

    reset_bytes(b);
    fd = open(path, O_RDONLY);
    if (fd < 0)
        return (errno == ENOENT ? 1 : -1);
    while ((n = read(fd, buf, sizeof(buf))) > 0)
        append_bytes(b, buf, (size_t)n);
    if (n < 0) {
        int saved = errno;

        close(fd);
        errno = saved;
        return (-1);
    }
    close(fd);
    return (0);
}

static long now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (ts.tv_sec * 1000L + ts.tv_nsec / 1000000L);
}

static void drain(int *fd, struct bytes *b)
{
    char buf[4096];
    ssize_t n;

    if (*fd < 0)
        return;
    for (;;) {
        n = read(*fd, buf, sizeof(buf));
        if (n > 0) {
            append_bytes(b, buf, (size_t)n);
            continue;
        }
        if (n == 0) {
            close(*fd);
            *fd = -1;
        }
        else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            close(*fd);
            *fd = -1;
        }
        return;
    }
}

/*
 * Runs one test, with its signals a second later if `late`; returns its wait status, or -1 if it
 * was killed on timeout.
 */
static int run_shell(const char *path, int late, int *timed_out)
{
    struct pollfd pfd[2];
    int op[2], ep[2];
    int status = 0, done = 0;
    long deadline;
    pid_t pid;

    *timed_out = 0;
    reset_bytes(&out);
    reset_bytes(&err);
    if (pipe(op) != 0 || pipe(ep) != 0) {
        printf("sh-suite: pipe: %s\n", strerror(errno));
        exit(1);
    }
    pid = fork();
    if (pid < 0) {
        printf("sh-suite: fork: %s\n", strerror(errno));
        exit(1);
    }
    if (pid == 0) {
        int fd = open("/dev/null", O_RDONLY);

        if (fd >= 0) {
            dup2(fd, 0);
            if (fd != 0)
                close(fd);
        }
        dup2(op[1], 1);
        dup2(ep[1], 2);
        close(op[0]);
        close(op[1]);
        close(ep[0]);
        close(ep[1]);
        setenv("SH", "/bin/sh", 1);
        setenv("LC_ALL", "C", 1);
        /* Not /tmp, a link: cd1.0 and cd2.0 compare TMPDIR with the physical path. */
        setenv("TMPDIR", "/private/tmp", 1);
        setenv("PATH", "/usr/bin:/bin", 1);
        setenv("HOME", "/", 1);
        if (chdir("/tmp") != 0)
            _exit(125);
        if (late)
            execl("/bin/sh", "sh", "-c", LATE_SIGNALS, path, (char *)NULL);
        else
            execl("/bin/sh", "sh", path, (char *)NULL);
        _exit(127);
    }
    close(op[1]);
    close(ep[1]);
    fcntl(op[0], F_SETFL, fcntl(op[0], F_GETFL) | O_NONBLOCK);
    fcntl(ep[0], F_SETFL, fcntl(ep[0], F_GETFL) | O_NONBLOCK);
    pfd[0].fd = op[0];
    pfd[0].events = POLLIN;
    pfd[1].fd = ep[0];
    pfd[1].events = POLLIN;
    deadline = now_ms() + TEST_TIMEOUT_MS;
    while (!done || pfd[0].fd >= 0 || pfd[1].fd >= 0) {
        long left = deadline - now_ms();
        int r;

        if (left <= 0) {
            if (!done) {
                kill(pid, SIGKILL);
                waitpid(pid, &status, 0);
                *timed_out = 1;
            }
            break;
        }
        r = poll(pfd, 2, done ? 0 : (int)(left > 100 ? 100 : left));
        if (r > 0) {
            if (pfd[0].revents != 0)
                drain(&pfd[0].fd, &out);
            if (pfd[1].revents != 0)
                drain(&pfd[1].fd, &err);
        }
        else if (done) {
            break;
        }
        if (!done) {
            pid_t w = waitpid(pid, &status, WNOHANG);

            if (w == pid)
                done = 1;
            else if (w < 0 && errno != EINTR) {
                *timed_out = 1;
                break;
            }
        }
    }
    if (pfd[0].fd >= 0)
        close(pfd[0].fd);
    if (pfd[1].fd >= 0)
        close(pfd[1].fd);
    if (*timed_out)
        return (-1);
    return (status);
}

/*
 * wait4.0 and wait5.0 signal a shell that has just been woken from opening a FIFO.
 * If the signal gets there first the open fails with EINTR, on macOS too: xnu's
 * msleep delivers a signal before the event that ended the sleep. On one processor
 * it mostly does: 19 of 25 runs. Such a run never reached the wait it is about, so
 * it is made again with the signal a second later, when the shell is in that wait.
 */
static int lost_fifo_race(const char *rel)
{
    if (strcmp(rel, "builtins/wait4.0") != 0 && strcmp(rel, "builtins/wait5.0") != 0)
        return (0);
    return (err.len > 0 && strstr(err.p, "cannot open fifo1: Interrupted system call") != NULL);
}

static const char *relative(const char *path)
{
    size_t n = strlen(SUITE_DIR);

    if (strncmp(path, SUITE_DIR, n) == 0 && path[n] == '/')
        return (path + n + 1);
    return (path);
}

static int first_difference(const char *want, size_t wlen, const char *got, size_t glen)
{
    size_t n = wlen < glen ? wlen : glen;
    size_t i;

    for (i = 0; i < n; i++)
        if (want[i] != got[i])
            return (1);
    return (wlen != glen);
}

int main(int argc, char **argv)
{
    struct bytes fixture;
    struct {
        const char *name;
        long ms;
    } slowest[SLOWEST] = {{NULL, 0}};
    int failed = 0, skipped = 0, passed = 0;
    size_t i;

    (void)argc;
    (void)argv;
    setvbuf(stdout, NULL, _IOLBF, 0);
    memset(&fixture, 0, sizeof(fixture));
    walk(SUITE_DIR);
    qsort(tests, ntests, sizeof(*tests), compare_paths);
    for (i = 0; i < ntests; i++) {
        const char *path = tests[i];
        const char *rel = relative(path);
        const char *dot = strrchr(path, '.');
        const struct allowed_skip *skip;
        int expected = atoi(dot + 1);
        int timed_out = 0;
        long begin = now_ms();
        int status = run_shell(path, 0, &timed_out);
        long took;
        int got;
        char why[128];
        size_t len;
        char *fixture_path;
        int rc;

        if (!timed_out && lost_fifo_race(rel)) {
            printf("sh-suite: again %s: a signal interrupted its open\n", rel);
            status = run_shell(path, 1, &timed_out);
        }
        took = now_ms() - begin;
        for (size_t slot = 0; slot < SLOWEST; slot++) {
            if (took <= slowest[slot].ms)
                continue;
            memmove(&slowest[slot + 1], &slowest[slot], (SLOWEST - 1 - slot) * sizeof(slowest[0]));
            slowest[slot].name = rel;
            slowest[slot].ms = took;
            break;
        }
        if (timed_out) {
            snprintf(why, sizeof(why), "timed out after %d ms", TEST_TIMEOUT_MS);
        }
        else {
            if (WIFEXITED(status))
                got = WEXITSTATUS(status);
            else if (WIFSIGNALED(status))
                got = 128 + WTERMSIG(status);
            else
                got = 125;
            why[0] = '\0';
            if (got != expected)
                snprintf(why, sizeof(why), "exit %d, wanted %d", got, expected);
            else {
                len = strlen(path) + sizeof(".stdout");
                fixture_path = xrealloc(NULL, len);
                snprintf(fixture_path, len, "%s.stdout", path);
                rc = read_fixture(fixture_path, &fixture);
                if (rc < 0 || (rc == 0 && first_difference(fixture.p, fixture.len,
                                                           out.p != NULL ? out.p : "", out.len)))
                    snprintf(why, sizeof(why), "wrote other stdout");
                else {
                    snprintf(fixture_path, len, "%s.stderr", path);
                    rc = read_fixture(fixture_path, &fixture);
                    if (rc < 0 ||
                        (rc == 0 && first_difference(fixture.p, fixture.len,
                                                     err.p != NULL ? err.p : "", err.len)))
                        snprintf(why, sizeof(why), "wrote other stderr");
                }
                free(fixture_path);
            }
        }
        skip = find_allowed_skip(rel);
        if (skip != NULL && why[0] == '\0')
            snprintf(why, sizeof(why), "passes, so it must leave allowed_skips");
        else if (why[0] == '\0') {
            passed++;
            continue;
        }
        else if (skip != NULL) {
            printf("sh-suite: skip %s: %s\n", rel, skip->reason);
            skipped++;
            continue;
        }
        printf("sh-suite: FAIL %s %s\n", rel, why);
        if (err.len > 0)
            printf("sh-suite:   stderr: %.200s\n", err.p);
        failed++;
    }
    if (skipped != (int)(sizeof(allowed_skips) / sizeof(allowed_skips[0]))) {
        printf("sh-suite: FAIL allowed_skips names a test that was not skipped\n");
        failed += failed == 0;
    }
    for (i = 0; i < SLOWEST && slowest[i].name != NULL; i++)
        printf("sh-suite: %s took %ld ms\n", slowest[i].name, slowest[i].ms);
    printf("sh-suite: %d tests, %d failed, %d skipped\n", passed + failed + skipped, failed,
           skipped);
    return (failed == 0 ? 0 : 1);
}
