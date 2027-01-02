/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * helper.c with real processes, and after that everything together: sockets.c asks the real
 * launchd_sockets through it. The kqueue is poll(2).
 */

#include "check.h"
#include "fake_platform.h"
#include "helper.h"
#include "manage.h"
#include "sockets_wire.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#define KQ 1234
#define DESCRIPTORS 1024

static bool reads[DESCRIPTORS];
static bool writes[DESCRIPTORS];
static int kevent_error;

int kevent(int kq, const struct kevent *changes, int nchanges, struct kevent *events, int nevents,
           const struct timespec *timeout)
{
    (void)events;
    (void)timeout;
    CHECK(kq == KQ && nchanges == 1 && nevents == 0);
    if (kevent_error != 0) {
        errno = kevent_error;
        kevent_error = 0;
        return -1;
    }
    CHECK(changes->ident < DESCRIPTORS);
    if (changes->filter == EVFILT_READ) {
        reads[changes->ident] = true;
    }
    else {
        CHECK((changes->flags & EV_ONESHOT) != 0);
        writes[changes->ident] = true;
    }
    return 0;
}

/* What a loop with a kqueue does: waits, and gives each event to helper.c. */
static void wait_for_events(int timeout_ms)
{
    struct pollfd set[DESCRIPTORS];
    nfds_t count = 0;

    for (int fd = 0; fd < DESCRIPTORS; fd++) {
        if (reads[fd] && fcntl(fd, F_GETFD) < 0) {
            /* Closed, and its events with it. */
            reads[fd] = false;
            writes[fd] = false;
        }
        if (reads[fd]) {
            set[count].fd = fd;
            set[count].events = (short)(POLLIN | (writes[fd] ? POLLOUT : 0));
            set[count++].revents = 0;
        }
    }
    (void)poll(set, count, timeout_ms);
    for (nfds_t i = 0; i < count; i++) {
        struct kevent event = {.ident = (uintptr_t)set[i].fd, .filter = EVFILT_READ};

        if ((set[i].revents & POLLOUT) != 0) {
            writes[set[i].fd] = false;
            event.filter = EVFILT_WRITE;
        }
        if (set[i].revents != 0) {
            CHECK(helper_event(&event));
        }
    }
}

static size_t open_descriptors(void)
{
    size_t count = 0;

    for (int fd = 0; fd < DESCRIPTORS; fd++) {
        count += fcntl(fd, F_GETFD) >= 0;
    }
    return count;
}

static struct fake_platform f;
static struct alloc mem;

/* ---- helper.c ---- */

static int start(const char *name, int *channel, pid_t *pid)
{
    return helper_start(KQ, &mem, name, 501, channel, pid);
}

static void end(pid_t pid)
{
    int status;

    CHECK_INT(waitpid(pid, &status, 0), pid);
}

/* Reads until there is something or the end. */
static int receive(int channel, void *bytes, size_t cap, size_t *length, int *fds, size_t *count)
{
    size_t room = *count;

    for (;;) {
        int error;
        int ready = -1;

        *count = room;
        error = helper_receive(NULL, channel, bytes, cap, length, fds, count);
        if (error != EAGAIN) {
            return error;
        }
        CHECK(*length == 0 && *count == 0);
        wait_for_events(5000);
        CHECK(helper_next_ready(NULL, &ready) == 1 && ready == channel);
        CHECK_INT(helper_next_ready(NULL, &ready), 0);
    }
}

static void test_talk(void)
{
    char bytes[256] = {0};
    size_t descriptors = open_descriptors();
    size_t length;
    size_t count = 4;
    size_t sent;
    size_t got = 0;
    int fds[4];
    int channel;
    pid_t pid;

    /* What the program finds: its uid, no other descriptor and a small environment. */
    CHECK_INT(start("helper_echo", &channel, &pid), 0);
    CHECK_INT(open_descriptors(), descriptors + 1);
    CHECK((fcntl(channel, F_GETFD) & FD_CLOEXEC) != 0 &&
          (fcntl(channel, F_GETFL) & O_NONBLOCK) != 0);
    CHECK_INT(helper_send(NULL, channel, "facts", 5, &sent), 0);
    CHECK_INT(sent, 5);
    while (got < sizeof(bytes) - 1 && memchr(bytes, '\n', got) == NULL) {
        count = 4;
        CHECK_INT(receive(channel, bytes + got, sizeof(bytes) - 1 - got, &length, fds, &count), 0);
        got += length;
        if (length == 0) {
            break;
        }
    }
    CHECK(strcmp(bytes, "501 PATH=/usr/bin:/bin:/usr/sbin:/sbin 0 1 2 3\n") == 0);
    if (strstr(bytes, "PATH=") == NULL) {
        printf("the program said: %s\n", bytes);
    }

    /* Descriptors: the ones without room are closed, and the caller hears of it. */
    CHECK_INT(helper_send(NULL, channel, "3 fds", 5, &sent), 0);
    count = 2;
    CHECK_INT(receive(channel, bytes, sizeof(bytes), &length, fds, &count), EPROTO);
    CHECK_INT(count, 2);
    CHECK((fcntl(fds[0], F_GETFD) & FD_CLOEXEC) != 0 && (fcntl(fds[1], F_GETFD) & FD_CLOEXEC) != 0);
    CHECK_INT(open_descriptors(), descriptors + 3);
    (void)close(fds[0]);
    (void)close(fds[1]);
    CHECK_INT(helper_send(NULL, channel, "3 fds", 5, &sent), 0);
    for (;;) {
        /* Without a place for any. */
        int error = helper_receive(NULL, channel, bytes, sizeof(bytes), &length, NULL, NULL);

        if (error != EAGAIN) {
            CHECK(error == EPROTO && length != 0);
            break;
        }
        wait_for_events(5000);
        (void)helper_next_ready(NULL, &channel);
    }
    CHECK_INT(open_descriptors(), descriptors + 1);

    /* Its end. */
    CHECK_INT(helper_send(NULL, channel, "leave", 5, &sent), 0);
    count = 4;
    CHECK_INT(receive(channel, bytes, sizeof(bytes), &length, fds, &count), EPIPE);
    CHECK_INT(helper_send(NULL, channel, "facts", 5, &sent), EPIPE);
    CHECK_INT(sent, 0);
    wait_for_events(0);
    helper_close(NULL, channel);
    helper_close(NULL, channel);
    CHECK_INT(helper_next_ready(NULL, &channel), 0);
    end(pid);
    CHECK_INT(open_descriptors(), descriptors);
    CHECK_INT(f.live, 0);
}

/* More than the socket takes at once, to a program that begins to read late. */
static void test_full(void)
{
    static char bytes[4 << 20];
    size_t total = 0;
    size_t sent;
    int channel;
    int ready;
    pid_t pid;

    CHECK_INT(start("helper_echo", &channel, &pid), 0);
    CHECK_INT(kill(pid, SIGSTOP), 0);
    CHECK_INT(helper_send(NULL, channel, bytes, sizeof(bytes), &sent), 0);
    CHECK(sent > 0 && sent < sizeof(bytes) && writes[channel]);
    CHECK_INT(kill(pid, SIGCONT), 0);
    total = sent;
    for (int i = 0; i < 100000 && total < sizeof(bytes); i++) {
        wait_for_events(5000);
        if (helper_next_ready(NULL, &ready) == 1) {
            CHECK_INT(ready, channel);
            CHECK_INT(helper_send(NULL, channel, bytes + total, sizeof(bytes) - total, &sent), 0);
            total += sent;
        }
    }
    CHECK_INT(total, sizeof(bytes));
    helper_close(NULL, channel);
    end(pid);
}

static void test_no_start(void)
{
    size_t descriptors = open_descriptors();
    char name[400];
    int channel = -7;
    pid_t pid;

    CHECK_INT(start("no such program", &channel, &pid), ENOENT);
    memset(name, 'n', sizeof(name));
    name[sizeof(name) - 1] = '\0';
    CHECK_INT(start(name, &channel, &pid), ENAMETOOLONG);
    kevent_error = ENOMEM;
    CHECK_INT(start("helper_echo", &channel, &pid), ENOMEM);
    f.fail_at = f.alloc_calls + 1;
    CHECK_INT(start("helper_echo", &channel, &pid), ENOMEM);
    f.fail_at = 0;
    CHECK_INT(channel, -7);
    CHECK_INT(open_descriptors(), descriptors);
    CHECK_INT(f.live, 0);
}

/* Several at once are ready each in its turn. */
static void test_several(void)
{
    int channels[20];
    pid_t pids[20];
    bool seen[20] = {false};
    size_t count = 0;
    size_t sent;

    for (int i = 0; i < 20; i++) {
        CHECK_INT(start("helper_echo", &channels[i], &pids[i]), 0);
        CHECK_INT(helper_send(NULL, channels[i], "leave", 5, &sent), 0);
    }
    for (int i = 0; i < 20; i++) {
        end(pids[i]);
    }
    wait_for_events(5000);
    helper_close(NULL, channels[7]); /* one of them is not wanted any more */
    for (int ready; helper_next_ready(NULL, &ready) == 1; count++) {
        for (int i = 0; i < 20; i++) {
            if (channels[i] == ready) {
                CHECK(!seen[i]);
                seen[i] = true;
            }
        }
    }
    CHECK(count == 19 && !seen[7]);
    for (int i = 0; i < 20; i++) {
        helper_close(NULL, channels[i]);
    }
    /* The larger table of channels stays. */
    CHECK(f.live <= 1);
}

/* ---- all of it ---- */

static struct runtime rt;
static pid_t children[64];
static size_t nchildren;

static int real_start(void *ctx, const char *name, uid_t uid, int *channel, pid_t *pid)
{
    /* Only root can become somebody else; program_check.c has the tests of that. */
    int error = helper_start(KQ, &mem, name, geteuid(), channel, pid);

    (void)ctx;
    CHECK_INT(uid, 0);
    if (error == 0 && nchildren < 64) {
        children[nchildren++] = *pid;
    }
    return error;
}

static int real_kill(void *ctx, pid_t pid, int sig)
{
    (void)ctx;
    return kill(pid, sig) != 0 ? errno : 0;
}

static void real_close(void *ctx, int descriptor)
{
    (void)ctx;
    CHECK_INT(close(descriptor), 0);
}

static int watched;

static int real_watch(void *ctx, int descriptor, uint64_t id)
{
    (void)ctx;
    (void)id;
    CHECK(fcntl(descriptor, F_GETFD) >= 0);
    watched++;
    return 0;
}

static void real_unwatch(void *ctx, int descriptor)
{
    (void)ctx;
    (void)descriptor;
    watched--;
}

/* Runs the loop until all programs are gone. A few in the last case wait for the clock. */
static void settle(void)
{
    for (int i = 0; i < 3000; i++) {
        size_t left = 0;

        runtime_turn(&rt, 0);
        wait_for_events(1);
        for (size_t k = 0; k < nchildren; k++) {
            if (children[k] != 0 && waitpid(children[k], NULL, WNOHANG) == children[k]) {
                CHECK(sockets_reaped(&rt, children[k], f.now_ms));
                children[k] = 0;
            }
            left += children[k] != 0;
        }
        if (left == 0 && i > 3) {
            size_t before = nchildren;

            runtime_turn(&rt, 0);
            runtime_turn(&rt, 0);
            if (nchildren == before) {
                return;
            }
        }
    }
    CHECK(false);
}

static struct service *load(const char *label, const char *sockets)
{
    char text[4096];
    struct service *svc = NULL;
    const char *why = NULL;

    snprintf(text, sizeof(text),
             "<plist><dict><key>Label</key><string>%s</string><key>Program</key>"
             "<string>/bin/job</string><key>Sockets</key><dict>%s</dict></dict></plist>",
             label, sockets);
    CHECK_INT(
        manage_load(&rt, &rt.system, (const unsigned char *)text, strlen(text), false, &svc, &why),
        0);
    return svc;
}

static size_t made(const struct service *svc, size_t index, int *error)
{
    const char *name;
    size_t count = 0;

    CHECK(sockets_describe(svc, index, &name, &count, error));
    return count;
}

static void test_together(const char *directory)
{
    size_t descriptors = open_descriptors();
    long live = f.live;
    char keys[1024];
    char path[SOCKET_PATH_MAX];
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    struct service *svc;
    struct service *bad;
    struct stat st;
    int error;
    int fd;

    CHECK_INT(runtime_init(&rt, &f.p, NULL, 0), 0);
    f.p.helper_start = real_start;
    f.p.helper_send = helper_send;
    f.p.helper_receive = helper_receive;
    f.p.helper_close = helper_close;
    f.p.next_helper_ready = helper_next_ready;
    f.p.kill_pid = real_kill;
    f.p.descriptor_close = real_close;
    f.p.socket_watch = real_watch;
    f.p.socket_unwatch = real_unwatch;
    CHECK_INT(runtime_load(&rt), 0);

    snprintf(path, sizeof(path), "%s/together", directory);
    snprintf(keys, sizeof(keys),
             "<key>path</key><dict><key>SockPathName</key><string>%s</string></dict>"
             "<key>port</key><array><dict><key>SockFamily</key><string>IPv4</string></dict>"
             "<dict><key>SockFamily</key><string>IPv4</string><key>SockType</key>"
             "<string>dgram</string></dict></array>",
             path);
    svc = load("job", keys);
    settle();
    CHECK(made(svc, 0, &error) == 1 && error == 0);
    CHECK(made(svc, 1, &error) == 2 && error == 0);
    CHECK_INT(open_descriptors(), descriptors + 3);
    CHECK_INT(watched, 3);
    memcpy(address.sun_path, path, strlen(path) + 1);
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK_INT(connect(fd, (struct sockaddr *)&address, sizeof(address)), 0);
    (void)close(fd);

    /* Another job wants the same path, and gets it when the first one is gone. */
    bad = load("bad", keys);
    settle();
    CHECK(made(bad, 0, &error) == 0 && error == EADDRINUSE);
    CHECK_INT(made(bad, 1, &error), 2);
    (void)runtime_event(&rt, svc, EV_REMOVE, NULL);
    settle();
    CHECK(lstat(path, &st) != 0);
    f.now_ms += 1000;
    settle();
    CHECK(made(bad, 0, &error) == 1 && error == 0 && lstat(path, &st) == 0);

    /* A full set of 64 descriptors. */
    keys[0] = '\0';
    {
        char many[8192];
        size_t at = (size_t)snprintf(many, sizeof(many), "<key>m</key><array>");

        for (int i = 0; i < 40; i++) {
            at += (size_t)snprintf(many + at, sizeof(many) - at, "<dict/>");
        }
        snprintf(many + at, sizeof(many) - at, "</array>");
        svc = load("many", many);
    }
    settle();
    /* Without IPv6 half of the first attempt was for nothing. */
    f.now_ms += 1000;
    settle();
    CHECK(made(svc, 0, &error) >= 40);

    (void)runtime_event(&rt, bad, EV_REMOVE, NULL);
    settle();
    CHECK(lstat(path, &st) != 0);
    /* The end in the middle of the work. */
    (void)load("last", "<key>a</key><dict/>");
    runtime_turn(&rt, 0);
    runtime_free(&rt);
    for (size_t k = 0; k < nchildren; k++) {
        if (children[k] != 0) {
            end(children[k]);
        }
    }
    CHECK_INT(open_descriptors(), descriptors);
    CHECK_INT(f.live, live);
}

void run_helper_tests(const char *directory)
{
    fake_platform_init(&f);
    f.now_ms = 1000;
    mem = platform_alloc(&f.p);
    test_talk();
    test_full();
    test_no_start();
    test_several();
    test_together(directory);
    fake_platform_free(&f);
}
