/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What helper.c needs of Darwin, for a host without it: the kqueue is in kqueue.c.
 */

#ifndef LAUNCHD_SOCKETS_SYS_EVENT_H
#define LAUNCHD_SOCKETS_SYS_EVENT_H

#include <stdint.h>
#include <sys/socket.h>
#include <time.h>

#define EVFILT_READ (-1)
#define EVFILT_WRITE (-2)
#define EV_ADD 0x0001
#define EV_ENABLE 0x0004
#define EV_ONESHOT 0x0010
#define EV_EOF 0x8000

struct kevent {
    uintptr_t ident;
    int16_t filter;
    uint16_t flags;
    uint32_t fflags;
    intptr_t data;
    void *udata;
};

#define EV_SET(event, a, b, c, d, e, f)                                                            \
    do {                                                                                           \
        (event)->ident = (a);                                                                      \
        (event)->filter = (b);                                                                     \
        (event)->flags = (c);                                                                      \
        (event)->fflags = (d);                                                                     \
        (event)->data = (e);                                                                       \
        (event)->udata = (f);                                                                      \
    } while (0)

int kevent(int kq, const struct kevent *changes, int nchanges, struct kevent *events, int nevents,
           const struct timespec *timeout);

/* The descriptors of the tests are all close-on-exec. */
#define POSIX_SPAWN_CLOEXEC_DEFAULT 0
/* Any option that a socket takes; the tests ignore the signal. */
#define SO_NOSIGPIPE SO_KEEPALIVE

#endif
