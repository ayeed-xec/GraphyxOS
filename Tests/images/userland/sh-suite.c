/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The FreeBSD sh test suite, shipped at /usr/share/sh-tests, run with the
 * image's /bin/sh. A test file's suffix is the exit status it must end with;
 * a .stdout or .stderr file beside it is what it must print. A test that does
 * not pass is skipped only when it is named in allowed_skips, which gives the
 * reason the minimal image cannot pass it (ADR-192); any other test that does
 * not pass is a failure.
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
#define TEST_TIMEOUT_MS 5000

struct allowed_skip {
    const char *name;
    const char *reason;
};

static const struct allowed_skip allowed_skips[] = {
    {"builtins/cd1.0", "mktemp is not in the image"},
    {"builtins/cd2.0", "mktemp is not in the image"},
    {"builtins/cd4.0", "mktemp is not in the image"},
    {"builtins/cd5.0", "mktemp is not in the image"},
    {"builtins/command3.0", "ls is not in the image"},
    {"builtins/command5.0", "ls is not in the image"},
    {"builtins/command6.0", "/bin/ls is not in the image"},
    {"builtins/command7.0", "FreeBSD's /libexec/ld-elf.so.1 is not in the image"},
    {"builtins/dot1.0", "mktemp is not in the image"},
    {"builtins/dot2.0", "mktemp is not in the image"},
    {"builtins/export1.0", "env is not in the image"},
    {"builtins/fc1.0", "mktemp is not in the image"},
    {"builtins/fc2.0", "mktemp is not in the image"},
    {"builtins/hash1.0", "cat is not in the image"},
    {"builtins/hash2.0", "cat is not in the image"},
    {"builtins/hash3.0", "cat is not in the image"},
    {"builtins/kill2.0", "sleep is not in the image"},
    {"builtins/locale1.0", "the nl_NL.ISO8859-1 messages are not in the image"},
    {"builtins/printf1.0", "tr is not in the image"},
    {"builtins/read2.0", "mktemp is not in the image"},
    {"builtins/return4.0", "mktemp is not in the image"},
    {"builtins/trap1.0", "/usr/bin/true and /usr/bin/false are not in the image"},
    {"builtins/trap4.0", "mkfifo, mktemp and rm are not in the image"},
    {"builtins/type2.0", "FreeBSD's /libexec/ld-elf.so.1 and ls are not in the image"},
    {"builtins/wait3.0", "mkfifo, mktemp and rm are not in the image"},
    {"builtins/wait4.0", "mkfifo, mktemp and rm are not in the image"},
    {"builtins/wait5.0", "mkfifo, mktemp and rm are not in the image"},
    {"errors/bad-binary1.126", "mktemp is not in the image"},
    {"execution/bg10.0", "cat is not in the image"},
    {"execution/bg6.0", "cat is not in the image"},
    {"execution/fork1.0", "ps is not in the image"},
    {"execution/fork2.0", "/bin/sleep, ps and sleep are not in the image"},
    {"execution/fork3.0", "ps is not in the image"},
    {"execution/hash1.0", "mktemp is not in the image"},
    {"execution/path1.0", "mktemp is not in the image"},
    {"execution/redir1.0", "mkfifo, mktemp, rm and rmdir are not in the image"},
    {"execution/redir2.0", "mkfifo and mktemp are not in the image"},
    {"execution/set-C1.0", "mktemp is not in the image"},
    {"execution/shellproc1.0", "mktemp is not in the image"},
    {"expansion/arith7.0", "cat is not in the image"},
    {"expansion/cmdsubst24.0", "cat is not in the image"},
    {"expansion/length8.0", "the en_US.ISO8859-1 LC_CTYPE is not in the image"},
    {"expansion/pathname1.0", "mktemp is not in the image"},
    {"expansion/pathname2.0", "mktemp is not in the image"},
    {"expansion/pathname4.0", "mktemp is not in the image"},
    {"expansion/pathname6.0", "mktemp is not in the image"},
    {"expansion/question1.0", "grep is not in the image"},
    {"expansion/tilde1.0", "cat is not in the image"},
    {"expansion/tilde2.0", "cat is not in the image"},
    {"invocation/sh-c1.0", "grep is not in the image"},
    {"parameters/ifs1.0", "env is not in the image"},
    {"parameters/mail1.0", "mktemp is not in the image"},
    {"parameters/mail2.0", "mktemp is not in the image"},
    {"parameters/pwd2.0", "mktemp is not in the image"},
    {"parser/alias6.0", "cat is not in the image"},
    {"parser/heredoc1.0", "cat is not in the image"},
    {"parser/heredoc10.0", "cat is not in the image"},
    {"parser/heredoc11.0", "cat is not in the image"},
    {"parser/heredoc12.0", "cat is not in the image"},
    {"parser/heredoc13.0", "cat is not in the image"},
    {"parser/heredoc2.0", "cat is not in the image"},
    {"parser/heredoc3.0", "cat is not in the image"},
    {"parser/heredoc4.0", "cat is not in the image"},
    {"parser/heredoc5.0", "cat is not in the image"},
    {"parser/heredoc8.0", "cat is not in the image"},
    {"parser/heredoc9.0", "cat is not in the image"},
    {"parser/line-cont11.0", "mktemp is not in the image"},
    {"parser/line-cont6.0", "cat is not in the image"},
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

/* Runs one test; returns its wait status, or -1 if it was killed on timeout. */
static int run_shell(const char *path, int *timed_out)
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
        setenv("TMPDIR", "/tmp", 1);
        setenv("PATH", "/usr/bin:/bin", 1);
        setenv("HOME", "/", 1);
        if (chdir("/tmp") != 0)
            _exit(125);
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
        int status = run_shell(path, &timed_out);
        int got;
        char why[128];
        size_t len;
        char *fixture_path;
        int rc;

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
        if (why[0] == '\0') {
            passed++;
            continue;
        }
        skip = find_allowed_skip(rel);
        if (skip != NULL) {
            printf("sh-suite: skip %s: %s\n", rel, skip->reason);
            skipped++;
            continue;
        }
        printf("sh-suite: FAIL %s %s\n", rel, why);
        if (err.len > 0)
            printf("sh-suite:   stderr: %.200s\n", err.p);
        failed++;
    }
    printf("sh-suite: %d tests, %d failed, %d skipped\n", passed + failed + skipped, failed,
           skipped);
    return (failed == 0 ? 0 : 1);
}
