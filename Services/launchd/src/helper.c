/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "helper.h"

#include "launchd.h"
#include "map.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

/* The host suite has another one. */
#ifndef HELPER_DIRECTORY
#define HELPER_DIRECTORY "/usr/libexec/"
#endif
#define HELPER_PATH_MAX 256
/*
 * Room for all control data that xnu lets one message have (MCLBYTES, 2048). It has put every
 * descriptor of the message into this process before it looks at the room, so one that found
 * none would stay open here with a number that nobody knows.
 */
#define CONTROL_BYTES 4096

struct channel {
    struct map_node by_fd;
    int fd;
    bool ready; /* and in the queue */
    struct channel *next;
    struct channel *previous;
};

static struct {
    struct alloc mem;
    int kq;
    struct map channels;
    struct channel *first; /* that are ready */
    struct channel *last;
} helpers = {.kq = -1};

static struct channel *channel_of(uintptr_t fd)
{
    return MAP_ENTRY(map_first(&helpers.channels, (uint64_t)fd), struct channel, by_fd);
}

static void set_ready(struct channel *channel, bool ready)
{
    if (channel->ready == ready) {
        return;
    }
    channel->ready = ready;
    if (ready) {
        channel->next = NULL;
        channel->previous = helpers.last;
        *(helpers.last != NULL ? &helpers.last->next : &helpers.first) = channel;
        helpers.last = channel;
    }
    else {
        *(channel->previous != NULL ? &channel->previous->next : &helpers.first) = channel->next;
        *(channel->next != NULL ? &channel->next->previous : &helpers.last) = channel->previous;
    }
}

bool helper_event(const struct kevent *event)
{
    struct channel *channel = channel_of(event->ident);

    if (channel == NULL) {
        return false;
    }
    set_ready(channel, true);
    return true;
}

int helper_next_ready(void *ctx, int *channel)
{
    (void)ctx;
    if (helpers.first == NULL) {
        return 0;
    }
    /* The next event of the kqueue brings it back when it was not read to its end. */
    *channel = helpers.first->fd;
    set_ready(helpers.first, false);
    return 1;
}

static int watch(int fd, int16_t filter, uint16_t flags)
{
    struct kevent event;

    EV_SET(&event, (uintptr_t)fd, filter, flags, 0, 0, NULL);
    return kevent(helpers.kq, &event, 1, NULL, 0, NULL) != 0 ? errno : 0;
}

int helper_send(void *ctx, int channel, const void *bytes, size_t length, size_t *sent)
{
    (void)ctx;
    *sent = 0;
    while (*sent < length) {
        ssize_t n = write(channel, (const char *)bytes + *sent, length - *sent);

        if (n > 0) {
            *sent += (size_t)n;
        }
        else if (n < 0 && errno == EAGAIN) {
            return watch(channel, EVFILT_WRITE, EV_ADD | EV_ONESHOT);
        }
        else if (n == 0 || errno != EINTR) {
            return n == 0 || errno == ECONNRESET ? EPIPE : errno;
        }
    }
    return 0;
}

/*
 * Every descriptor that came is in the list or closed after this. False when one found no
 * room there. cmsg_len is what was sent, and not always what has arrived.
 */
static bool take_descriptors(struct msghdr *message, int *descriptors, size_t room, size_t *count)
{
    const char *end = (const char *)message->msg_control + message->msg_controllen;
    bool all = true;

    for (struct cmsghdr *header = CMSG_FIRSTHDR(message); header != NULL;
         header = CMSG_NXTHDR(message, header)) {
        size_t there = (size_t)(end - (const char *)header);
        size_t bytes = header->cmsg_len < there ? header->cmsg_len : there;

        bytes = bytes > CMSG_LEN(0) ? bytes - CMSG_LEN(0) : 0;
        if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS) {
            continue;
        }
        for (size_t at = 0; at + sizeof(int) <= bytes; at += sizeof(int)) {
            int fd;

            memcpy(&fd, CMSG_DATA(header) + at, sizeof(fd));
            if (*count < room && fcntl(fd, F_SETFD, FD_CLOEXEC) == 0) {
                descriptors[(*count)++] = fd;
            }
            else {
                (void)close(fd);
                all = false;
            }
        }
    }
    return all;
}

int helper_receive(void *ctx, int channel, void *bytes, size_t cap, size_t *length,
                   int *descriptors, size_t *count)
{
    union {
        struct cmsghdr header;
        char room[CONTROL_BYTES];
    } control;
    struct iovec part = {bytes, cap};
    struct msghdr message;
    size_t room = count != NULL ? *count : 0;
    size_t taken = 0;
    bool all;
    ssize_t n;

    (void)ctx;
    *length = 0;
    if (count != NULL) {
        *count = 0;
    }
    memset(&message, 0, sizeof(message));
    message.msg_iov = &part;
    message.msg_iovlen = 1;
    message.msg_control = &control;
    message.msg_controllen = sizeof(control);
    do {
        n = recvmsg(channel, &message, 0);
    } while (n < 0 && errno == EINTR);
    if (n < 0) {
        /* EMSGSIZE: xnu found no free descriptor in this process and dropped them all. */
        return errno == ECONNRESET ? EPIPE : errno == EMSGSIZE ? EMFILE : errno;
    }
    all = take_descriptors(&message, descriptors, room, &taken);
    if (count != NULL) {
        *count = taken;
    }
    *length = (size_t)n;
    if (!all || (message.msg_flags & MSG_CTRUNC) != 0) {
        /* No program of ours sends that many. What is in the list is the caller's to close. */
        return EPROTO;
    }
    return n == 0 && taken == 0 ? EPIPE : 0;
}

void helper_close(void *ctx, int channel)
{
    struct channel *c = channel_of((uintptr_t)channel);

    (void)ctx;
    if (c != NULL) {
        set_ready(c, false);
        map_remove(&helpers.channels, &c->by_fd);
        /* Its kevents go with it. */
        (void)close(channel);
        helpers.mem.free(helpers.mem.ctx, c);
    }
}

static int spawn_program(const char *path, const char *uid, int child_fd, pid_t *pid)
{
    char *const envp[] = {(char *)(uintptr_t) "PATH=" DEFAULT_PATH, NULL};
    const char *argv[] = {path, uid, NULL};
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    sigset_t all;
    sigset_t none;
    int error = posix_spawnattr_init(&attr);

    if (error != 0) {
        return error;
    }
    error = posix_spawn_file_actions_init(&actions);
    if (error != 0) {
        (void)posix_spawnattr_destroy(&attr);
        return error;
    }
    sigfillset(&all);
    sigdelset(&all, SIGKILL);
    sigdelset(&all, SIGSTOP);
    sigemptyset(&none);
    error = posix_spawnattr_setsigdefault(&attr, &all);
    if (error == 0) {
        error = posix_spawnattr_setsigmask(&attr, &none);
    }
    if (error == 0) {
        error = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK |
                                                    POSIX_SPAWN_CLOEXEC_DEFAULT);
    }
    if (error == 0) {
        error = posix_spawn_file_actions_adddup2(&actions, child_fd, HELPER_DESCRIPTOR);
    }
    for (int fd = STDIN_FILENO; error == 0 && fd <= STDERR_FILENO; fd++) {
        error = posix_spawn_file_actions_addopen(&actions, fd, "/dev/null", O_RDWR, 0);
    }
    if (error == 0) {
        error = posix_spawn(pid, path, &actions, &attr, (char *const *)argv, envp);
    }
    (void)posix_spawn_file_actions_destroy(&actions);
    (void)posix_spawnattr_destroy(&attr);
    return error;
}

/* The program's end blocks, launchd's does not. */
static int prepare(const int ends[2])
{
    int one = 1;
    int flags = fcntl(ends[0], F_GETFL, 0);

    if (fcntl(ends[0], F_SETFD, FD_CLOEXEC) != 0 || fcntl(ends[1], F_SETFD, FD_CLOEXEC) != 0 ||
        flags < 0 || fcntl(ends[0], F_SETFL, flags | O_NONBLOCK) != 0 ||
        setsockopt(ends[0], SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)) != 0) {
        return errno;
    }
    return watch(ends[0], EVFILT_READ, EV_ADD | EV_ENABLE);
}

int helper_start(int kq, const struct alloc *mem, const char *name, uid_t uid, int *channel,
                 pid_t *pid)
{
    char path[HELPER_PATH_MAX];
    char number[16];
    struct channel *c;
    int ends[2];
    int error;
    int length = snprintf(path, sizeof(path), "%s%s", HELPER_DIRECTORY, name);

    if (length < 0 || (size_t)length >= sizeof(path)) {
        return ENAMETOOLONG;
    }
    (void)snprintf(number, sizeof(number), "%u", (unsigned)uid);
    c = mem->alloc(mem->ctx, sizeof(*c));
    if (c == NULL) {
        return ENOMEM;
    }
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, ends) != 0) {
        error = errno;
        mem->free(mem->ctx, c);
        return error;
    }
    helpers.kq = kq;
    helpers.mem = *mem;
    error = prepare(ends);
    if (error == 0) {
        error = spawn_program(path, number, ends[1], pid);
    }
    (void)close(ends[1]);
    if (error != 0) {
        (void)close(ends[0]);
        mem->free(mem->ctx, c);
        return error;
    }
    memset(c, 0, sizeof(*c));
    c->fd = ends[0];
    map_insert(&helpers.channels, mem, &c->by_fd, (uint64_t)c->fd);
    *channel = c->fd;
    return 0;
}
