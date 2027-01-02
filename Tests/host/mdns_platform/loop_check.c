/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The loop, the limits for programs, and the messages of the routing socket. */

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "check.h"
#include "loop.h"
#include "machine.h"
#include "platform.h"
#include "uds_daemon.h"

static int pair[2];
static unsigned called;

static void count(int fd, void *context)
{
    (void)fd, (void)context;
    called++;
}

static void new_pair(int ends[2])
{
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, ends) != 0)
        abort();
}

/* ---- descriptors ---- */

static struct watch *others[2];

static void forget_other(int fd, void *context)
{
    struct watch **other = context;

    (void)fd;
    called++;
    if (*other != NULL)
        loop_forget(*other);
    *other = NULL;
}

static void descriptors(void)
{
    struct watch *watch;
    int second[2];
    char byte;

    called = 0;
    new_pair(pair);
    watch = loop_watch(pair[0], SYSTEM_READ, count, NULL);
    loop_turn(0);
    CHECK(called == 0);
    CHECK(write(pair[1], "x", 1) == 1);
    loop_turn(1000);
    loop_turn(1000);
    CHECK(called == 2); /* as long as something is there */
    CHECK(read(pair[0], &byte, 1) == 1);
    loop_turn(0);
    CHECK(called == 2);
    CHECK(loop_change(watch, SYSTEM_WRITE));
    loop_turn(1000);
    CHECK(called == 3);
    CHECK(loop_change(watch, SYSTEM_READ));
    loop_turn(0);
    CHECK(called == 3);
    close(pair[1]); /* an end is something to read */
    loop_turn(1000);
    CHECK(called == 4);
    loop_forget(watch);
    loop_turn(0);
    CHECK(called == 4);
    close(pair[0]);

    /* Two events in one turn, and the first takes the other away. */
    new_pair(pair);
    new_pair(second);
    called = 0;
    others[0] = loop_watch(pair[0], SYSTEM_READ, forget_other, &others[1]);
    others[1] = loop_watch(second[0], SYSTEM_READ, forget_other, &others[0]);
    CHECK(write(pair[1], "x", 1) == 1 && write(second[1], "x", 1) == 1);
    loop_turn(1000);
    CHECK(called == 1);
    CHECK((others[0] == NULL) != (others[1] == NULL));
    for (int i = 0; i < 2; i++) {
        if (others[i] != NULL)
            loop_forget(others[i]);
        close(pair[i]);
        close(second[i]);
    }
    loop_turn(0);

    /* What the kernel does not watch is no watch. */
    CHECK(loop_watch(-1, SYSTEM_READ, count, NULL) == NULL);
}

static void many(void)
{
    enum { MANY = 5000 };
    static int ends[MANY][2];
    static struct watch *watches[MANY];

    called = 0;
    for (int i = 0; i < MANY; i++) {
        new_pair(ends[i]);
        watches[i] = loop_watch(ends[i][0], SYSTEM_READ, count, NULL);
        CHECK(watches[i] != NULL);
    }
    CHECK(ends[MANY - 1][1] > 10000);
    for (int i = 0; i < MANY; i++)
        CHECK(write(ends[i][1], "x", 1) == 1);
    for (int turn = 0; turn < 2 * MANY / 64 + 2; turn++)
        loop_turn(0);
    CHECK(called >= MANY); /* in turns of 64, and nobody is left out */
    for (int i = 0; i < MANY; i++) {
        loop_forget(watches[i]);
        close(ends[i][0]);
        close(ends[i][1]);
    }
    loop_turn(0);
}

/* ---- deadlines and signals ---- */

static char order[8];

static void due(void *context)
{
    strcat(order, context);
}

static void deadlines(void)
{
    struct timer a = {.due = due, .context = "a"}, b = {.due = due, .context = "b"},
                 c = {.due = due, .context = "c"}, d = {.due = due, .context = "d"};
    const int64_t now = system_running();

    order[0] = 0;
    timer_set(&c, now + 30);
    timer_set(&a, now + 10);
    timer_set(&d, now + 5);
    timer_set(&b, now + 30);
    timer_set(&b, now + 20); /* a new time in place of the old one */
    timer_clear(&d);
    timer_clear(&d);
    for (int i = 0; i < 20 && c.set; i++)
        loop_turn(-1);
    CHECK(strcmp(order, "abc") == 0);
    CHECK(system_running() >= now + 30);
    CHECK(!a.set && !b.set && !c.set && !d.set);

    /* The turn ends when it was told to, also with a later deadline. */
    timer_set(&a, system_running() + 60000);
    loop_turn(5);
    CHECK(a.set && system_running() < now + 30000);
    timer_clear(&a);
}

static int arrived;

static void signal_arrived(int signal)
{
    arrived = signal;
}

static void signals(void)
{
    pid_t child;
    int status;

    CHECK(loop_signal(SIGUSR1, signal_arrived) && loop_signal(SIGTERM, signal_arrived));
    kill(getpid(), SIGTERM);
    loop_turn(1000);
    CHECK(arrived == SIGTERM);
    child = fork();
    if (child == 0) {
        kill(getppid(), SIGUSR1);
        _exit(0);
    }
    for (int i = 0; i < 100 && arrived != SIGUSR1; i++)
        loop_turn(100);
    CHECK(arrived == SIGUSR1);
    CHECK(waitpid(child, &status, 0) == child);
}

/* ---- programs ---- */

static bool accept_as(uid_t user, int fd)
{
    mDNSu32 told = 12345;
    bool good;

    machine_user = user;
    good = udsSupportAcceptClient(fd, &told);
    CHECK(!good || told == user);
    if (!good)
        close(fd);
    return good;
}

static int another(void)
{
    int fd = dup(pair[0]);

    if (fd < 0)
        abort();
    return fd;
}

/* Lets <count> connections of a user in, and tells how many stayed. */
static int connect_many(uid_t user, int wish, int *fds, int *used)
{
    int good = 0;

    for (int i = 0; i < wish; i++) {
        int fd = another();

        if (accept_as(user, fd)) {
            fds[(*used)++] = fd;
            good++;
        }
    }
    return good;
}

static void limits(void)
{
    static int fds[CONNECTIONS + 8];
    int used = 0, one, listener;
    void *data;
    mDNSu32 told;

    new_pair(pair);
    CHECK(clients_open());

    /* One user has a limit, and gets a place back with each that ends. */
    CHECK(connect_many(501, CONNECTIONS_USER + 5, fds, &used) == CONNECTIONS_USER);
    CHECK(udsSupportRemoveFDFromEventLoop(fds[--used], NULL) == mStatus_NoError);
    CHECK(fcntl(fds[used], F_GETFD) < 0 && errno == EBADF); /* it is closed too */
    CHECK(connect_many(501, 2, fds, &used) == 1);

    /* Users together leave a part for the system's accounts. */
    CHECK(connect_many(502, CONNECTIONS_USER + 5, fds, &used) == CONNECTIONS_USER);
    CHECK(connect_many(503, CONNECTIONS_USER + 5, fds, &used) == CONNECTIONS_USER);
    CHECK(connect_many(504, 1, fds, &used) == 0);
    CHECK(connect_many(0, CONNECTIONS_RESERVE, fds, &used) == CONNECTIONS_RESERVE);
    CHECK(connect_many(LAST_SYSTEM_USER, 1, fds, &used) == 0); /* and then it is full */
    CHECK(used == CONNECTIONS);
    while (used > 0)
        udsSupportRemoveFDFromEventLoop(fds[--used], NULL);
    /* All of it is given back, and a system account may have more than a user. */
    CHECK(connect_many(65, CONNECTIONS, fds, &used) == CONNECTIONS);
    while (used > 0)
        udsSupportRemoveFDFromEventLoop(fds[--used], NULL);

    /* Who it is comes from the kernel; without that nobody stays. */
    machine_user = (uid_t)-1;
    one = another();
    told = 12345;
    CHECK(udsSupportAcceptClient(one, &told) && told == getuid());
    udsSupportRemoveFDFromEventLoop(one, NULL);
    machine_no_peer = true;
    one = another();
    CHECK(!udsSupportAcceptClient(one, &told));
    close(one);
    machine_no_peer = false;

    /* The socket that programs connect to is none of them. */
    called = 0;
    listener = another();
    CHECK(udsSupportAddFDToEventLoop(listener, count, NULL, &data) == mStatus_NoError);
    CHECK(write(pair[1], "x", 1) == 1);
    loop_turn(1000);
    CHECK(called == 1);
    CHECK(udsSupportRemoveFDFromEventLoop(listener, data) == mStatus_NoError);
    CHECK(udsSupportAddFDToEventLoop(-1, count, NULL, &data) != mStatus_NoError);
    clients_close();
    close(pair[0]);
    close(pair[1]);
}

static size_t open_files(void)
{
    size_t files = 0;

    for (int fd = 0; fd < DESCRIPTORS; fd++)
        files += fcntl(fd, F_GETFD) >= 0;
    return files;
}

static void send_with(const void *bytes, size_t size, const int *carried, size_t number)
{
    _Alignas(struct cmsghdr) uint8_t control[CMSG_SPACE(253 * sizeof(int))] = {0};
    struct iovec vector = {(void *)(uintptr_t)bytes, size};
    struct msghdr message = {.msg_iov = &vector, .msg_iovlen = 1};

    if (number > 0) {
        struct cmsghdr *part;

        message.msg_control = control;
        message.msg_controllen = CMSG_SPACE(number * sizeof(int));
        part = CMSG_FIRSTHDR(&message);
        part->cmsg_level = SOL_SOCKET;
        part->cmsg_type = SCM_RIGHTS;
        part->cmsg_len = CMSG_LEN(number * sizeof(int));
        memcpy(CMSG_DATA(part), carried, number * sizeof(int));
    }
    CHECK(sendmsg(pair[1], &message, 0) == (ssize_t)size);
}

static void reading(void)
{
    int many_fds[253], carried;
    char bytes[16];
    size_t files;

    new_pair(pair);
    for (size_t i = 0; i < 253; i++)
        many_fds[i] = pair[1];
    files = open_files();

    send_with("hello", 5, NULL, 0);
    CHECK(udsSupportReadRequest(pair[0], bytes, sizeof(bytes), &carried) == 5);
    CHECK(carried == -1 && memcmp(bytes, "hello", 5) == 0);
    send_with("one", 3, many_fds, 1);
    CHECK(udsSupportReadRequest(pair[0], bytes, sizeof(bytes), &carried) == 3);
    CHECK(carried >= 0 && open_files() == files + 1);
    close(carried);
    /* The first is the one; of more of them nothing stays open. */
    send_with("many", 4, many_fds, 253);
    CHECK(udsSupportReadRequest(pair[0], bytes, sizeof(bytes), &carried) == 4);
    CHECK(carried >= 0 && open_files() == files + 1);
    close(carried);
    send_with("none", 4, many_fds, 253);
    CHECK(udsSupportReadFD(pair[0], bytes, 2, 0, NULL) == 2);
    CHECK(udsSupportReadFD(pair[0], bytes, 16, 0, NULL) == 2);
    CHECK(open_files() == files);
    CHECK(udsSupportReadRequest(pair[0], bytes, 1, &carried) == -1 && errno == EAGAIN);
    close(pair[1]);
    CHECK(udsSupportReadRequest(pair[0], bytes, 1, &carried) == 0 && carried == -1);
    close(pair[0]);
}

/* ---- messages of the routing socket ---- */

/* As xnu writes them: u_short size, u_char version 5, u_char type, and what follows. */
static size_t route_message(uint8_t *to, uint16_t size, uint8_t type)
{
    memset(to, 0, size);
    memcpy(to, &size, 2);
    to[2] = 5;
    to[3] = type;
    return size;
}

static void route_messages(void)
{
    enum {
        ADD = 1,
        DELETE,
        CHANGE,
        GET,
        MISS = 7,
        NEW_ADDRESS = 12,
        DELETE_ADDRESS,
        INFO,
        NEW_GROUP,
        DELETE_GROUP,
        INFO_2 = 18
    };
    uint8_t bytes[1024];
    size_t size;

    for (int type = 0; type < 32; type++) {
        size = route_message(bytes, 92, (uint8_t)type);
        CHECK(routes_changed(bytes, size) ==
              (type == NEW_ADDRESS || type == DELETE_ADDRESS || type == INFO || type == INFO_2));
    }
    /* Several in one read, of which the last counts. */
    size = route_message(bytes, 92, ADD);
    size += route_message(bytes + size, 128, MISS);
    CHECK(!routes_changed(bytes, size));
    size += route_message(bytes + size, 20, NEW_ADDRESS);
    CHECK(routes_changed(bytes, size));
    /* What is damaged or of another version leads to a look. */
    size = route_message(bytes, 92, GET);
    for (size_t cut = 1; cut < size; cut++)
        CHECK(routes_changed(bytes, cut));
    CHECK(routes_changed(bytes, size + 1));
    bytes[2] = 4;
    CHECK(routes_changed(bytes, size));
    bytes[2] = 5;
    memset(bytes, 0, 2);
    CHECK(routes_changed(bytes, size));
    bytes[0] = bytes[1] = 0xff;
    CHECK(routes_changed(bytes, size));
    CHECK(!routes_changed(bytes, 0));
}

int main(void)
{
    struct rlimit files;

    getrlimit(RLIMIT_NOFILE, &files);
    files.rlim_cur = 12000;
    if (setrlimit(RLIMIT_NOFILE, &files) != 0) {
        perror("12,000 descriptors");
        return 1;
    }
    if (!loop_open())
        return 1;
    descriptors();
    many();
    deadlines();
    signals();
    limits();
    reading();
    route_messages();
    loop_close();
    return finish("loop");
}
