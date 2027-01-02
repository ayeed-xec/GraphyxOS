/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the server for programs needs of the system: who connects, how many connections one
 * user may have, and the loop (ADR-1178, ADR-1179).
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "loop.h"
#include "platform.h"
#include "system.h"
#include "uds_daemon.h"

/* A user with connections. */
struct user {
    struct user *next;
    uid_t id;
    unsigned connections;
};

/* The most descriptors that one message can carry. */
enum { CARRIED = 512 };

static struct user *users;
static struct user **owners; /* of the connections, by descriptor */
static unsigned connections, connections_of_people;

bool clients_open(void)
{
    owners = calloc(DESCRIPTORS, sizeof(*owners));
    return owners != NULL;
}

void clients_close(void)
{
    free(owners);
    owners = NULL;
}

/* ---- who may stay ---- */

static bool is_person(uid_t id)
{
    return id > LAST_SYSTEM_USER;
}

mDNSBool udsSupportAcceptClient(dnssd_sock_t fd, mDNSu32 *id)
{
    struct user *user = users;
    uid_t uid;

    if (fd >= DESCRIPTORS || !system_peer(fd, &uid))
        return mDNSfalse;
    if (connections == CONNECTIONS ||
        (is_person(uid) && connections_of_people == CONNECTIONS - CONNECTIONS_RESERVE))
        return mDNSfalse;
    while (user != NULL && user->id != uid)
        user = user->next;
    if (user == NULL) {
        user = malloc(sizeof(*user));
        if (user == NULL)
            return mDNSfalse;
        *user = (struct user){.next = users, .id = uid};
        users = user;
    }
    else if (is_person(uid) && user->connections == CONNECTIONS_USER)
        return mDNSfalse;
    user->connections++;
    connections++;
    connections_of_people += is_person(uid);
    owners[fd] = user;
    *id = uid;
    return mDNStrue;
}

static void leave(int fd)
{
    struct user *user = fd < DESCRIPTORS ? owners[fd] : NULL, **place = &users;

    if (user == NULL) /* the socket that programs connect to has no owner */
        return;
    owners[fd] = NULL;
    connections--;
    connections_of_people -= is_person(user->id);
    if (--user->connections > 0)
        return;
    while (*place != user)
        place = &(*place)->next;
    *place = user->next;
    free(user);
}

/* ---- the loop ---- */

mStatus udsSupportAddFDToEventLoop(dnssd_sock_t fd, udsEventCallback ready, void *context,
                                   void **data)
{
    struct watch *watch = loop_watch(fd, SYSTEM_READ, ready, context);

    if (watch == NULL)
        return mStatus_NoMemoryErr;
    if (data != NULL)
        *data = watch;
    return mStatus_NoError;
}

mStatus udsSupportRemoveFDFromEventLoop(dnssd_sock_t fd, void *data)
{
    if (data != NULL)
        loop_forget(data);
    leave(fd);
    close(fd);
    return mStatus_NoError;
}

/* ---- reading ---- */

/* The descriptor that came with the bytes, if there is one; more than one is none of ours. */
ssize_t udsSupportReadRequest(dnssd_sock_t fd, void *bytes, size_t room, dnssd_sock_t *carried)
{
    /* All that can come has room, since what has none would stay open without a number. */
    _Alignas(struct cmsghdr) static uint8_t control[CMSG_SPACE(CARRIED * sizeof(int))];
    struct iovec vector = {bytes, room};
    struct msghdr message = {.msg_iov = &vector,
                             .msg_iovlen = 1,
                             .msg_control = control,
                             .msg_controllen = sizeof(control)};
    const ssize_t size = recvmsg(fd, &message, 0);

    *carried = dnssd_InvalidSocket;
    if (size < 0)
        return size;
    for (struct cmsghdr *part = CMSG_FIRSTHDR(&message); part != NULL;
         part = CMSG_NXTHDR(&message, part)) {
        size_t count;

        if (part->cmsg_level != SOL_SOCKET || part->cmsg_type != SCM_RIGHTS)
            continue;
        count = (part->cmsg_len - CMSG_LEN(0)) / sizeof(int);
        for (size_t i = 0; i < count; i++) {
            int one;

            memcpy(&one, CMSG_DATA(part) + i * sizeof(one), sizeof(one));
            if (*carried == dnssd_InvalidSocket)
                *carried = one;
            else
                close(one);
        }
    }
    return size;
}

ssize_t udsSupportReadFD(dnssd_sock_t fd, char *bytes, mDNSu32 room, int flags, void *data)
{
    dnssd_sock_t carried;
    ssize_t size;

    (void)flags, (void)data;
    size = udsSupportReadRequest(fd, bytes, room, &carried);
    if (carried != dnssd_InvalidSocket)
        close(carried);
    return size;
}
