/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Connections to DNS servers, for answers that do not fit into a packet. Connecting and
 * reading go on when the loop says so; nothing here waits (ADR-1189).
 */

#include <errno.h>
#include <string.h>
#include <unistd.h>

#include "loop.h"
#include "platform.h"
#include "system.h"

struct TCPSocket_struct {
    TCPSocketFlags flags; /* first, where the core reads it */
    int fd;
    mDNSAddr_Type type;
    struct watch *watch;
    TCPConnectionCallback callback;
    void *context;
};

TCPSocket *mDNSPlatformTCPSocket(TCPSocketFlags flags, mDNSAddr_Type type, mDNSIPPort *port,
                                 domainname *host, mDNSBool background)
{
    TCPSocket *socket;

    (void)host, (void)background;
    if ((flags & kTCPSocketFlags_UseTLS) != 0 || !question_socket_take())
        return NULL;
    socket = mDNSPlatformMemAllocateClear(sizeof(*socket));
    if (socket != NULL) {
        const mDNSAddr any = {.type = type};
        struct sockaddr_storage address;
        socklen_t size = socket_address(&address, &any, *port, 0);

        socket->flags = flags;
        socket->type = type;
        socket->fd = open_socket(type, SOCK_STREAM);
        /* The core wants to know the port before it connects. */
        if (socket->fd >= 0 && size > 0 &&
            bind(socket->fd, (struct sockaddr *)&address, size) == 0 &&
            getsockname(socket->fd, (struct sockaddr *)&address, &size) == 0) {
            /* sin_port and sin6_port are at the same place. */
            memcpy(port, (const uint8_t *)&address + 2, sizeof(*port));
            return socket;
        }
        if (socket->fd >= 0)
            close(socket->fd);
        mDNSPlatformMemFree(socket);
    }
    question_socket_give();
    return NULL;
}

/* The callback may close the socket, so it is the last thing in each of these. */
static void ready(int fd, void *context)
{
    TCPSocket *socket = context;

    (void)fd;
    socket->callback(socket, socket->context, mDNSfalse, mStatus_NoError);
}

static void connected(int fd, void *context)
{
    TCPSocket *socket = context;
    int error = 0;
    socklen_t size = sizeof(error);
    mStatus result = mStatus_NoError;

    loop_forget(socket->watch);
    socket->watch = NULL;
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error == 0)
        socket->watch = loop_watch(fd, SYSTEM_READ, ready, socket);
    if (socket->watch == NULL)
        result = mStatus_ConnFailed;
    socket->callback(socket, socket->context, result == mStatus_NoError, result);
}

mStatus mDNSPlatformTCPConnect(TCPSocket *socket, const mDNSAddr *to, mDNSOpaque16 port,
                               mDNSInterfaceID interface, TCPConnectionCallback callback,
                               void *context)
{
    const uint32_t index = interface_index(interface);
    struct sockaddr_storage address;
    const socklen_t size = socket_address(&address, to, port, index);

    if (to->type != socket->type || (interface != mDNSInterface_Any && index == 0))
        return mStatus_BadParamErr;
    socket->callback = callback;
    socket->context = context;
    if (index != 0 && !system_bind_interface(socket->fd, address.ss_family, index))
        return mStatus_ConnFailed;
    if (connect(socket->fd, (struct sockaddr *)&address, size) != 0 && errno != EINPROGRESS)
        return mStatus_ConnFailed;
    /* Also when it is there already: the core expects no callback before this returns. */
    socket->watch = loop_watch(socket->fd, SYSTEM_WRITE, connected, socket);
    return socket->watch != NULL ? mStatus_ConnPending : mStatus_ConnFailed;
}

int mDNSPlatformTCPGetFD(TCPSocket *socket)
{
    return socket->fd;
}

void mDNSPlatformTCPCloseConnection(TCPSocket *socket)
{
    if (socket->watch != NULL)
        loop_forget(socket->watch);
    close(socket->fd);
    mDNSPlatformMemFree(socket);
    question_socket_give();
}

long mDNSPlatformReadTCP(TCPSocket *socket, void *bytes, unsigned long room, mDNSBool *closed)
{
    const ssize_t size = recv(socket->fd, bytes, room, 0);

    *closed = size == 0 && room > 0;
    if (size < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
        return 0;
    return size;
}

/* One question is far smaller than the buffer of a new connection, so it goes out whole. */
long mDNSPlatformWriteTCP(TCPSocket *socket, const char *bytes, unsigned long size)
{
    return send(socket->fd, bytes, size, 0);
}
