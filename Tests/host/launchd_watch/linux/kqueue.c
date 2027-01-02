/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * kqueue over inotify, for one descriptor to read and EVFILT_VNODE with EV_ONESHOT. As with
 * kqueue, closing a descriptor ends its filter: whether it is still the same file is looked at
 * when an event comes.
 */

#include "sys/event.h"

#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#define FILTERS 1024

static struct {
    int watch; /* 0: none */
    dev_t device;
    ino_t inode;
    bool fired;
} filters[FILTERS];
static int notify = -1;
static int reader = -1;

int kqueue(void)
{
    notify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    return notify;
}

static int filter_add(int fd)
{
    char path[40];
    struct stat st;
    int watch;

    if (fd >= FILTERS || fstat(fd, &st) != 0) {
        return errno != 0 ? errno : EMFILE;
    }
    snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
    watch = inotify_add_watch(notify, path,
                              (S_ISDIR(st.st_mode) ? IN_CREATE | IN_DELETE | IN_MOVE : IN_MODIFY) |
                                  IN_ATTRIB | IN_MOVE_SELF | IN_DELETE_SELF);
    if (watch < 0 && errno == EACCES) {
        /* inotify asks for the right to read and kqueue does not: a filter without events. */
        return 0;
    }
    if (watch < 0) {
        return errno;
    }
    filters[fd].watch = watch;
    filters[fd].device = st.st_dev;
    filters[fd].inode = st.st_ino;
    filters[fd].fired = false;
    return 0;
}

static void take_events(void)
{
    _Alignas(struct inotify_event) char bytes[8192];
    ssize_t n;

    while ((n = read(notify, bytes, sizeof(bytes))) > 0) {
        for (ssize_t at = 0; at < n;) {
            const struct inotify_event *event = (const void *)(bytes + at);

            at += (ssize_t)(sizeof(*event) + event->len);
            /* Of a file in the directory: kqueue says nothing of that. */
            if (event->len != 0 && (event->mask & IN_ATTRIB) != 0) {
                continue;
            }
            for (int fd = 0; fd < FILTERS; fd++) {
                if (filters[fd].watch == event->wd) {
                    filters[fd].fired = true;
                }
            }
        }
    }
}

static int fired(struct kevent *events, int nevents)
{
    int count = 0;

    take_events();
    for (int fd = 0; fd < FILTERS && count < nevents; fd++) {
        struct stat st;

        if (filters[fd].watch != 0 && filters[fd].fired) {
            filters[fd].watch = 0;
            if (fstat(fd, &st) == 0 && st.st_dev == filters[fd].device &&
                st.st_ino == filters[fd].inode) {
                EV_SET(&events[count++], fd, EVFILT_VNODE, EV_ONESHOT, NOTE_WRITE, 0, NULL);
            }
        }
    }
    return count;
}

int kevent(int kq, const struct kevent *changes, int nchanges, struct kevent *events, int nevents,
           const struct timespec *timeout)
{
    struct pollfd polls[2] = {{reader, POLLIN, 0}, {kq, POLLIN, 0}};
    int count;

    if (nchanges != 0) {
        if (changes->filter == EVFILT_READ) {
            reader = (int)changes->ident;
            return 0;
        }
        errno = filter_add((int)changes->ident);
        return errno != 0 ? -1 : 0;
    }
    count = fired(events, nevents - 1);
    if (poll(polls, 2,
             count != 0        ? 0
             : timeout == NULL ? -1
                               : (int)(timeout->tv_sec * 1000 + timeout->tv_nsec / 1000000)) < 0) {
        return -1;
    }
    if (count == 0) {
        count = fired(events, nevents - 1);
    }
    if (polls[0].revents != 0) {
        EV_SET(&events[count++], reader, EVFILT_READ, 0, 0, 0, NULL);
    }
    return count;
}
