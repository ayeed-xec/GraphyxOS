/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * How src/posix.c learns whether xpcproxy got as far as the program: the job's channel, which
 * is a real socket, and the kernel's word that the process executed something. The rest of the
 * kernel is a model in which the test says what a process does and when.
 */

#include "check.h"
#include "darwin.h"
#include "jobwire.h"
#include "platform.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

const struct platform *posix_platform(void);

int checks;
int failures;

/* ---- the kernel ---- */

#define WATCHES_MAX 64
#define PID 500

/* An event that a kqueue waits for. One of a process loses it when that is reaped. */
struct watch {
    bool used;
    bool attached;
    int kq;
    uintptr_t ident;
    int filter;
    uint32_t wanted;
    uint32_t pending;
};

static struct watch watches[WATCHES_MAX];
static int request_fd; /* the end that the next process gets */
static pid_t next_pid = PID;
static int process_fd = -1; /* the last process's end */
static bool process_ended;  /* the next process ends before posix_spawn returns */
static int watch_error;     /* of the next watch of a process */
static unsigned kills;

static struct watch *find_watch(int kq, uintptr_t ident, int filter)
{
    for (size_t i = 0; i < WATCHES_MAX; i++) {
        struct watch *w = &watches[i];

        if (w->used && w->kq == kq && w->ident == ident && w->filter == filter) {
            return w;
        }
    }
    return NULL;
}

int kqueue(void)
{
    return open("/dev/null", O_RDONLY | O_CLOEXEC);
}

static int change_watch(int kq, const struct kevent *change)
{
    struct watch *w = find_watch(kq, change->ident, change->filter);

    if ((change->flags & EV_DELETE) != 0) {
        if (w == NULL) {
            return ENOENT;
        }
        w->used = false;
        return 0;
    }
    if (change->filter == EVFILT_PROC && watch_error != 0) {
        return watch_error;
    }
    if (w != NULL) {
        /* As in xnu, it stays with the process that it was made for. */
        w->wanted = change->fflags;
        return 0;
    }
    if (change->filter == EVFILT_PROC && process_ended) {
        return ESRCH;
    }
    for (size_t i = 0; i < WATCHES_MAX; i++) {
        if (!watches[i].used) {
            watches[i] =
                (struct watch){true, true, kq, change->ident, change->filter, change->fflags, 0};
            return 0;
        }
    }
    return ENOMEM;
}

static bool watch_ready(const struct watch *w)
{
    struct pollfd p = {(int)w->ident, w->filter == EVFILT_WRITE ? POLLOUT : POLLIN, 0};

    if (w->filter == EVFILT_PROC) {
        return w->pending != 0;
    }
    if (w->filter == EVFILT_SIGNAL || fcntl((int)w->ident, F_GETFD) < 0) {
        return false;
    }
    for (size_t i = 0; i < WATCHES_MAX; i++) {
        if (watches[i].used && watches[i].kq == (int)w->ident && watches[i].pending != 0) {
            return true; /* a kqueue in a kqueue */
        }
    }
    return lseek((int)w->ident, 0, SEEK_CUR) < 0 && poll(&p, 1, 0) > 0;
}

int kevent(int kq, const struct kevent *changes, int nchanges, struct kevent *events, int nevents,
           const struct timespec *timeout)
{
    int count = 0;

    (void)timeout;
    for (int i = 0; i < nchanges; i++) {
        int error = change_watch(kq, &changes[i]);

        if (error != 0) {
            errno = error;
            return -1;
        }
    }
    for (size_t i = 0; i < WATCHES_MAX && count < nevents; i++) {
        struct watch *w = &watches[i];

        if (w->used && w->kq == kq && watch_ready(w)) {
            EV_SET(&events[count], w->ident, (int16_t)w->filter, 0, w->pending, 0, NULL);
            count++;
            if (w->filter == EVFILT_PROC) {
                w->used = false; /* EV_ONESHOT */
            }
        }
    }
    return count;
}

int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t *actions, int fd, int target)
{
    (void)actions;
    CHECK_INT(target, JOBWIRE_FD);
    request_fd = fd;
    return 0;
}

int posix_spawnattr_setflags(posix_spawnattr_t *attr, short flags)
{
    (void)attr;
    (void)flags;
    return 0;
}

int posix_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *actions,
                const posix_spawnattr_t *attr, char *const argv[], char *const envp[])
{
    (void)path;
    (void)actions;
    (void)attr;
    (void)argv;
    (void)envp;
    process_fd = process_ended ? -1 : fcntl(request_fd, F_DUPFD_CLOEXEC, 0);
    *pid = next_pid;
    return 0;
}

int kill(pid_t pid, int signal)
{
    CHECK_INT(pid, next_pid);
    CHECK_INT(signal, SIGKILL);
    kills++;
    return 0;
}

int coalition_create(uint64_t *id, uint32_t flags)
{
    (void)flags;
    *id = 7;
    return 0;
}

int posix_spawnattr_setprocesstype_np(posix_spawnattr_t *attr, int type)
{
    (void)attr;
    (void)type;
    return 0;
}

int posix_spawnattr_setcoalition_np(const posix_spawnattr_t *attr, uint64_t id, int type, int role)
{
    (void)attr;
    (void)id;
    (void)type;
    (void)role;
    return 0;
}

/* ---- the process ---- */

/* xpcproxy takes its request, and has said nothing yet. */
static void take_request(void)
{
    unsigned char bytes[4096];
    ssize_t n;

    while ((n = read(process_fd, bytes, sizeof(bytes))) > 0) {
    }
    CHECK_INT(n, 0);
}

static void close_channel(void)
{
    (void)close(process_fd);
    process_fd = -1;
}

static void execute(void)
{
    for (size_t i = 0; i < WATCHES_MAX; i++) {
        struct watch *w = &watches[i];

        if (w->used && w->attached && w->filter == EVFILT_PROC && w->ident == (uintptr_t)next_pid) {
            w->pending |= w->wanted & NOTE_EXEC;
        }
    }
}

/* The process is gone and its pid is free. */
static void forget_process(void)
{
    for (size_t i = 0; i < WATCHES_MAX; i++) {
        if (watches[i].filter == EVFILT_PROC && watches[i].ident == (uintptr_t)next_pid) {
            watches[i].attached = false;
        }
    }
}

/* ---- tests ---- */

static const struct platform *platform;

static void start(size_t environment)
{
    static char variable[65000];
    char *argv[] = {(char *)(uintptr_t) "job", NULL};
    char *envp[17] = {NULL};
    struct spawn_request request;
    pid_t pid = 0;

    CHECK(environment <= 16);
    memset(variable, 'v', sizeof(variable) - 1);
    variable[1] = '=';
    for (size_t i = 0; i < environment; i++) {
        envp[i] = variable;
    }
    memset(&request, 0, sizeof(request));
    request.program = "/bin/job";
    request.argv = argv;
    request.envp = envp;
    request.new_session = true;
    kills = 0;
    CHECK_INT(platform->spawn_job(platform->ctx, &request, &pid), 0);
    CHECK_INT(pid, next_pid);
}

/* One turn of the loop: how many jobs are set up now. */
static int turn(void)
{
    uint32_t woken = 0;
    pid_t pid = 0;
    int count = 0;

    platform->wait_events(platform->ctx, 0, 0, &woken);
    while (platform->next_set_up(platform->ctx, &pid) > 0) {
        CHECK_INT(pid, next_pid);
        CHECK((woken & WAKE_SOCKET) != 0);
        count++;
    }
    return count;
}

/* What launchd hears when it has reaped the process: once, and then nothing more. */
static int reap(struct spawn_failure *failure)
{
    struct spawn_failure again;
    int failed;

    forget_process();
    memset(failure, 0, sizeof(*failure));
    failed = platform->spawn_failure(platform->ctx, next_pid, failure);
    CHECK_INT(platform->spawn_failure(platform->ctx, next_pid, &again), 0);
    CHECK_INT(turn(), 0);
    for (size_t i = 0; i < WATCHES_MAX; i++) {
        CHECK(!watches[i].used || watches[i].filter != EVFILT_PROC);
    }
    return failed;
}

static void expect_failure(const char *step, int error)
{
    struct spawn_failure failure;

    CHECK_INT(reap(&failure), 1);
    CHECK(failure.step != NULL && strcmp(failure.step, step) == 0);
    CHECK_INT(failure.error, error);
}

static void expect_exit(void)
{
    struct spawn_failure failure;

    CHECK_INT(reap(&failure), 0);
}

/* The two signs of a program that runs, in any order and in any turn. */
static void test_runs(void)
{
    start(0);
    take_request();
    CHECK_INT(turn(), 0);
    close_channel();
    CHECK_INT(turn(), 0);
    execute();
    CHECK_INT(turn(), 1);
    CHECK_INT(turn(), 0);
    expect_exit();

    start(0);
    take_request();
    execute();
    CHECK_INT(turn(), 0);
    close_channel();
    CHECK_INT(turn(), 1);
    expect_exit();

    start(0);
    take_request();
    close_channel();
    execute();
    CHECK_INT(turn(), 1);
    expect_exit();

    /* It is over before launchd read any of it. */
    start(0);
    take_request();
    close_channel();
    execute();
    expect_exit();
}

/* Something ends xpcproxy, which leaves no word. */
static void test_killed(void)
{
    start(0);
    take_request();
    close_channel();
    CHECK_INT(turn(), 0);
    expect_failure(jobwire_step_name(JOBWIRE_STEP_REQUEST), EPIPE);

    start(0);
    take_request();
    close_channel();
    expect_failure(jobwire_step_name(JOBWIRE_STEP_REQUEST), EPIPE);

    /* Before it took all of its request. */
    start(15);
    close_channel();
    CHECK_INT(turn(), 0);
    expect_failure(jobwire_step_name(JOBWIRE_STEP_REQUEST), EPIPE);

    process_ended = true;
    start(0);
    process_ended = false;
    CHECK_INT(turn(), 0);
    expect_failure(jobwire_step_name(JOBWIRE_STEP_REQUEST), EPIPE);
}

static void test_record(void)
{
    char record[JOBWIRE_FAILURE_MAX];
    int length = jobwire_format_failure(JOBWIRE_STEP_LIMITS, EINVAL, NULL, record, sizeof(record));

    CHECK(length > 0);
    start(0);
    take_request();
    CHECK_INT(write(process_fd, record, (size_t)length), length);
    close_channel();
    CHECK_INT(turn(), 0);
    expect_failure(jobwire_step_name(JOBWIRE_STEP_LIMITS), EINVAL);
}

/* Without a watch nobody could tell, so the process may not go on. */
static void test_no_watch(void)
{
    unsigned char byte;

    watch_error = ENOMEM;
    start(0);
    watch_error = 0;
    CHECK_INT(kills, 1);
    CHECK_INT(read(process_fd, &byte, 1), 0);
    close_channel();
    CHECK_INT(turn(), 0);
    expect_failure(jobwire_step_name(JOBWIRE_STEP_REQUEST), ENOMEM);
}

/* The pid of a job that failed comes back at once. */
static void test_same_pid(void)
{
    test_killed();
    test_runs();
    next_pid++;
    test_runs();
}

const char *test_console_device = "/dev/null";
static int console_end = -1; /* where the test reads what launchd says */

/* Reads what is there. Every line is whole; counts the test's lines and what was lost. */
static bool read_console(unsigned *lines, unsigned long long *said, long long *last)
{
    static char text[1 << 20];
    static size_t have;
    size_t at = 0;
    ssize_t n = read(console_end, text + have, sizeof(text) - have);

    if (n <= 0) {
        return false;
    }
    have += (size_t)n;
    for (;;) {
        char *end = memchr(text + at, '\n', have - at);
        unsigned long long lost;
        unsigned number;
        char rest[4];

        if (end == NULL) {
            break;
        }
        if (sscanf(text + at, "[E] launchd: console: %llu lines los%1[t]", &lost, rest) == 2) {
            *said += lost;
        }
        else if (sscanf(text + at, "[I] line %8u of the tes%1[t]", &number, rest) == 2) {
            CHECK_INT(end - (text + at), 29);
            CHECK((long long)number > *last);
            *last = number;
            (*lines)++;
        }
        else {
            CHECK(*lines == 0); /* of before the test */
        }
        at = (size_t)(end - text) + 1;
    }
    memmove(text, text + at, have - at);
    have -= at;
    return true;
}

/* A console that takes nothing does not hold launchd up, and loses no line without saying so. */
static void test_console_full(void)
{
    unsigned long long said = 0;
    long long last = -1;
    unsigned lines = 0;
    uint32_t woken;

    for (unsigned i = 0; i < 20000; i++) {
        char line[32];
        int n = snprintf(line, sizeof(line), "line %08u of the test", i);

        platform->log_write(platform->ctx, LOG_INFO, line, (size_t)n);
    }
    for (int idle = 0; idle < 3;) {
        idle = read_console(&lines, &said, &last) ? 0 : idle + 1;
        platform->wait_events(platform->ctx, 0, 0, &woken);
    }
    CHECK(said > 0);
    CHECK(lines > 2000); /* the pipe and the store were full of them */
    CHECK_INT(lines + said, 20000);
    platform->log_write(platform->ctx, LOG_INFO, "line 00020000 of the test", 25);
    CHECK(read_console(&lines, &said, &last));
    CHECK_INT(last, 20000); /* and with room it goes out at once */
}

/*
 * Before the machine ends, what launchd said goes out when the console takes it, and a
 * console that takes nothing holds the end up for a short time only.
 */
static void test_console_at_the_end(void)
{
    unsigned long long said = 0;
    struct timespec before;
    struct timespec after;
    long long last = -1;
    unsigned lines = 0;

    for (unsigned i = 0; i < 20000; i++) {
        char line[32];
        int n = snprintf(line, sizeof(line), "line %08u of the test", i);

        platform->log_write(platform->ctx, LOG_INFO, line, (size_t)n);
    }
    /* Room again, and no turn of the loop before the end. */
    while (read_console(&lines, &said, &last)) {
    }
    CHECK_INT(platform->machine_end(platform->ctx, false, false), ENOTSUP);
    while (read_console(&lines, &said, &last)) {
    }
    CHECK(lines > 4000); /* what the store had kept, too */
    /* The kernel was not ready, and launchd asks again: now the count has room as well. */
    CHECK_INT(platform->machine_end(platform->ctx, false, false), ENOTSUP);
    while (read_console(&lines, &said, &last)) {
    }
    CHECK(said > 0);
    CHECK_INT(lines + said, 20000);
    /* No room: the end comes all the same. */
    for (unsigned i = 0; i < 20000; i++) {
        char line[32];
        int n = snprintf(line, sizeof(line), "line %08u of the test", 20000 + i);

        platform->log_write(platform->ctx, LOG_INFO, line, (size_t)n);
    }
    (void)clock_gettime(CLOCK_MONOTONIC, &before);
    CHECK_INT(platform->machine_end(platform->ctx, false, false), ENOTSUP);
    (void)clock_gettime(CLOCK_MONOTONIC, &after);
    CHECK(after.tv_sec - before.tv_sec <= 2);
    while (read_console(&lines, &said, &last)) {
        uint32_t woken;

        platform->wait_events(platform->ctx, 0, 0, &woken);
    }
}

int main(int argc, char **argv)
{
    int out = fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 100);
    int err = fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 100);
    static char fifo[4096]; /* beside the program, in the folder of this run */

    (void)signal(SIGPIPE, SIG_IGN); /* SO_NOSIGPIPE */
    if (argc < 1 || snprintf(fifo, sizeof(fifo), "%s.console", argv[0]) >= (int)sizeof(fifo) ||
        (mkfifo(fifo, 0600) != 0 && errno != EEXIST)) {
        return 2;
    }
    console_end = open(fifo, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    test_console_device = fifo;
    platform = posix_platform();
    /* posix.c has put the console there. */
    if (out < 0 || err < 0 || platform == NULL || dup2(out, STDOUT_FILENO) < 0 ||
        dup2(err, STDERR_FILENO) < 0) {
        return 2;
    }
    test_console_full();
    test_console_at_the_end();
    test_runs();
    test_killed();
    test_record();
    test_no_watch();
    test_same_pid();
    printf("launchd: set-up: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
