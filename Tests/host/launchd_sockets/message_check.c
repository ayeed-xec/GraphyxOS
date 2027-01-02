/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * helper_receive with a recvmsg that ends as xnu's does: unp_externalize puts every descriptor
 * into the process, copyout_control copies what fits, sets MSG_CTRUNC and leaves cmsg_len as it
 * was sent (Kernel/xnu, bsd/kern/uipc_usrreq.c and uipc_syscalls.c).
 */

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/socket.h>
#include <unistd.h>

#define SENT_MAX 1400
#define TABLE 4096

static int nsent;
static bool given[TABLE]; /* the numbers of the message */
static int strangers;     /* close() of any other */
static int failures;

static ssize_t played_recvmsg(int fd, struct msghdr *message, int flags)
{
    static union {
        struct cmsghdr header;
        char room[CMSG_SPACE(SENT_MAX * sizeof(int))];
    } sent;
    size_t all = CMSG_SPACE((size_t)nsent * sizeof(int));
    size_t fits = message->msg_controllen < all ? message->msg_controllen : all;

    (void)fd;
    (void)flags;
    memset(&sent, 0, sizeof(sent));
    sent.header.cmsg_level = SOL_SOCKET;
    sent.header.cmsg_type = SCM_RIGHTS;
    sent.header.cmsg_len = CMSG_LEN((size_t)nsent * sizeof(int));
    for (int i = 0; i < nsent; i++) {
        int descriptor = open("/dev/null", O_RDONLY);

        if (descriptor < 0 || descriptor >= TABLE) {
            abort();
        }
        given[descriptor] = true;
        memcpy(CMSG_DATA(&sent.header) + (size_t)i * sizeof(int), &descriptor, sizeof(int));
    }
    memcpy(message->msg_control, &sent, fits);
    message->msg_controllen = fits;
    message->msg_flags = fits < all ? MSG_CTRUNC : 0;
    *(char *)message->msg_iov[0].iov_base = 'x';
    return 1;
}

static int seen_close(int fd)
{
    if (fd < 0 || fd >= TABLE || !given[fd]) {
        strangers++;
        return 0;
    }
    given[fd] = false;
    return close(fd);
}

#define recvmsg played_recvmsg
#define close seen_close
#include "helper.c"
#undef close
#undef recvmsg

int kevent(int kq, const struct kevent *changes, int nchanges, struct kevent *events, int nevents,
           const struct timespec *timeout)
{
    (void)kq;
    (void)changes;
    (void)nchanges;
    (void)events;
    (void)nevents;
    (void)timeout;
    return 0;
}

static void expect(int line, bool holds)
{
    if (!holds) {
        failures++;
        printf("%s:%d: failed with %d descriptors\n", __FILE__, line, nsent);
    }
}

#define EXPECT(holds) expect(__LINE__, holds)

/* Of the message; those in the list are closed first. */
static int left_open(const int *list, size_t count)
{
    int open_now = 0;

    for (size_t i = 0; i < count; i++) {
        given[list[i]] = false;
        (void)close(list[i]);
    }
    for (int fd = 0; fd < TABLE; fd++) {
        open_now += given[fd];
    }
    return open_now;
}

int main(void)
{
    /* 509 is more than any that xnu lets one message have. */
    static const int counts[] = {1, 2, 64, 65, 100, 254, 509};

    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); i++) {
        for (size_t room = 0; room <= 64; room += 64) {
            int list[64];
            size_t count = room;
            size_t length = 0;
            char byte = 0;
            int error;

            nsent = counts[i];
            error = helper_receive(NULL, 0, &byte, 1, &length, list, &count);
            EXPECT(error == ((size_t)nsent <= room ? 0 : EPROTO));
            EXPECT(count == ((size_t)nsent < room ? (size_t)nsent : room));
            EXPECT(length == 1 && strangers == 0);
            EXPECT(left_open(list, count) == 0);
        }
    }
    /* A kernel that allows more than the room: no number is made up. */
    {
        int list[64];
        size_t count = 64;
        size_t length = 0;
        char byte = 0;

        nsent = SENT_MAX;
        EXPECT(helper_receive(NULL, 0, &byte, 1, &length, list, &count) == EPROTO);
        EXPECT(count == 64 && strangers == 0);
    }
    printf("launchd_sockets: messages: %d failed\n", failures);
    return failures != 0;
}
