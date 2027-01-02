/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Packets. Two sockets on port 5353, one for each family, carry multicast on every
 * interface and what is answered to one machine. Each question to a DNS server has a socket
 * and a port of its own, connected to that server, so that the kernel drops what anyone
 * else sends there (RFC 5452, section 9).
 */

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <string.h>
#include <unistd.h>

#include "loop.h"
#include "platform.h"
#include "system.h"
#include "uds_daemon.h" /* mDNSStorage */

struct UDPSocket_struct {
    mDNSIPPort port; /* first, where the core reads it */
    bool one_server; /* connected to <server>, not one of those that many share */
    int fd;
    struct watch *watch;
    mDNSAddr server; /* of no type: not connected */
    mDNSIPPort server_port;
    uint32_t index;   /* of the interface it is bound to, or 0 */
    uint32_t sent_on; /* the interface that multicast goes out on now */
};

enum { V4, V6 };
enum { PACKETS = 32 }; /* read in one turn, so that others have theirs */
enum { HOPS = 255 };   /* RFC 6762, section 11 */

static UDPSocket shared[2] = {{.fd = -1}, {.fd = -1}};
static size_t question_sockets;

/* ---- common to UDP and TCP ---- */

bool question_socket_take(void)
{
    if (question_sockets == QUESTION_SOCKETS)
        return false;
    question_sockets++;
    return true;
}

void question_socket_give(void)
{
    question_sockets--;
}

static int family_of(mDNSAddr_Type type)
{
    return type == mDNSAddrType_IPv6 ? AF_INET6 : AF_INET;
}

int open_socket(mDNSAddr_Type type, int kind)
{
    int fd = socket(family_of(type), kind, 0);

    if (fd < 0)
        return -1;
    if (fcntl(fd, F_SETFL, O_NONBLOCK) != 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

socklen_t socket_address(struct sockaddr_storage *to, const mDNSAddr *address, mDNSIPPort port,
                         uint32_t index)
{
    socklen_t size = 0;

    memset(to, 0, sizeof(*to));
    if (address->type == mDNSAddrType_IPv4) {
        struct sockaddr_in *v4 = (struct sockaddr_in *)to;

        v4->sin_family = AF_INET;
        v4->sin_port = port.NotAnInteger;
        memcpy(&v4->sin_addr, &address->ip.v4, sizeof(v4->sin_addr));
        size = sizeof(*v4);
    }
    else if (address->type == mDNSAddrType_IPv6) {
        struct sockaddr_in6 *v6 = (struct sockaddr_in6 *)to;

        v6->sin6_family = AF_INET6;
        v6->sin6_port = port.NotAnInteger;
        memcpy(&v6->sin6_addr, &address->ip.v6, sizeof(v6->sin6_addr));
        if (IN6_IS_ADDR_LINKLOCAL(&v6->sin6_addr) || IN6_IS_ADDR_MC_LINKLOCAL(&v6->sin6_addr))
            v6->sin6_scope_id = index;
        size = sizeof(*v6);
    }
#ifndef NOT_HAVE_SA_LEN
    ((struct sockaddr *)to)->sa_len = (uint8_t)size;
#endif
    return size;
}

static void from_socket_address(const struct sockaddr_storage *from, mDNSAddr *address,
                                mDNSIPPort *port)
{
    *address = zeroAddr;
    *port = zeroIPPort;
    if (from->ss_family == AF_INET) {
        const struct sockaddr_in *v4 = (const struct sockaddr_in *)from;

        address->type = mDNSAddrType_IPv4;
        memcpy(&address->ip.v4, &v4->sin_addr, sizeof(address->ip.v4));
        port->NotAnInteger = v4->sin_port;
    }
    else if (from->ss_family == AF_INET6) {
        const struct sockaddr_in6 *v6 = (const struct sockaddr_in6 *)from;

        address->type = mDNSAddrType_IPv6;
        memcpy(&address->ip.v6, &v6->sin6_addr, sizeof(address->ip.v6));
        port->NotAnInteger = v6->sin6_port;
    }
}

/* ---- receiving ---- */

/* Reads one packet and gives it to the core; false when there is none. */
static bool receive(UDPSocket *socket)
{
    static DNSMessage packet; /* the core writes into it */
    struct sockaddr_storage sender;
    _Alignas(struct cmsghdr) uint8_t control[SYSTEM_CONTROL];
    struct iovec vector = {&packet, sizeof(packet)};
    struct msghdr message = {.msg_name = &sender,
                             .msg_namelen = sizeof(sender),
                             .msg_iov = &vector,
                             .msg_iovlen = 1,
                             .msg_control = control,
                             .msg_controllen = sizeof(control)};
    mDNSAddr from, to = zeroAddr;
    mDNSIPPort from_port;
    uint32_t index;
    ssize_t size = recvmsg(socket->fd, &message, 0);

    if (size < 0)
        return errno != EAGAIN && errno != EWOULDBLOCK; /* or the error of an earlier packet */
    if ((message.msg_flags & MSG_TRUNC) != 0)
        return true;
    from_socket_address(&sender, &from, &from_port);
    to.type = from.type;
    if (!system_destination(&message, to.ip.v6.b, &index))
        return true;
    /* Multicast comes only from interfaces that were joined, and to no other socket. */
    if (mDNSAddrIsDNSMulticast(&to) && socket->one_server)
        return true;
    mDNSCoreReceive(&mDNSStorage, &packet, (const mDNSu8 *)&packet + size, &from, from_port, &to,
                    socket->port, interface_id(index), 0);
    return true;
}

static void shared_ready(int fd, void *context)
{
    (void)fd;
    for (int i = 0; i < PACKETS; i++)
        if (!receive(context))
            break;
}

/* The core may close the socket of a question when it has the answer, so one at a time. */
static void question_ready(int fd, void *context)
{
    (void)fd;
    receive(context);
}

/* ---- opening and closing ---- */

static void close_socket(UDPSocket *socket)
{
    if (socket->watch != NULL)
        loop_forget(socket->watch);
    if (socket->fd >= 0)
        close(socket->fd);
    socket->watch = NULL;
    socket->fd = -1;
    socket->server = zeroAddr;
}

/* Binds the socket to its port, or to one that the kernel picks at random when that is 0. */
static bool start_socket(UDPSocket *socket, mDNSAddr_Type type, uint32_t index)
{
    const int on = 1;
    mDNSAddr any = {.type = type};
    struct sockaddr_storage address;
    socklen_t size = socket_address(&address, &any, socket->port, 0);
    const bool share = !mDNSIPPortIsZero(socket->port);

    socket->index = index;
    socket->fd = open_socket(type, SOCK_DGRAM);
    if (socket->fd < 0)
        return false;
    if ((!share || setsockopt(socket->fd, SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on)) == 0) &&
        (type != mDNSAddrType_IPv6 ||
         setsockopt(socket->fd, IPPROTO_IPV6, IPV6_V6ONLY, &on, sizeof(on)) == 0) &&
        system_want_destination(socket->fd, family_of(type)) &&
        (index == 0 || system_bind_interface(socket->fd, family_of(type), index)) &&
        bind(socket->fd, (struct sockaddr *)&address, size) == 0 &&
        getsockname(socket->fd, (struct sockaddr *)&address, &size) == 0) {
        from_socket_address(&address, &any, &socket->port);
        socket->watch = loop_watch(socket->fd, SYSTEM_READ,
                                   socket->one_server ? question_ready : shared_ready, socket);
    }
    if (socket->watch == NULL) {
        int error = errno;

        close_socket(socket);
        errno = error;
        return false;
    }
    return true;
}

static bool multicast_hops(int fd, mDNSAddr_Type type)
{
    const int hops = HOPS;
    const unsigned char hops4 = HOPS;

    if (type == mDNSAddrType_IPv6)
        return setsockopt(fd, IPPROTO_IPV6, IPV6_UNICAST_HOPS, &hops, sizeof(hops)) == 0 &&
               setsockopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, &hops, sizeof(hops)) == 0;
    return setsockopt(fd, IPPROTO_IP, IP_TTL, &hops, sizeof(hops)) == 0 &&
           setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &hops4, sizeof(hops4)) == 0;
}

bool udp_open(void)
{
    for (int i = V4; i <= V6; i++) {
        const mDNSAddr_Type type = i == V4 ? mDNSAddrType_IPv4 : mDNSAddrType_IPv6;

        shared[i] = (UDPSocket){.port = MulticastDNSPort, .fd = -1};
        if (start_socket(&shared[i], type, 0) && !multicast_hops(shared[i].fd, type))
            close_socket(&shared[i]);
    }
    /* A kernel without one family still has the other. */
    return shared[V4].fd >= 0 || shared[V6].fd >= 0;
}

void udp_close(void)
{
    close_socket(&shared[V4]);
    close_socket(&shared[V6]);
}

static UDPSocket *shared_for(mDNSAddr_Type type)
{
    UDPSocket *socket = &shared[type == mDNSAddrType_IPv6 ? V6 : V4];

    return socket->fd >= 0 ? socket : NULL;
}

bool udp_join(mDNSAddr_Type type, uint32_t index)
{
    const mDNSAddr *group = type == mDNSAddrType_IPv6 ? &AllDNSLinkGroup_v6 : &AllDNSLinkGroup_v4;
    UDPSocket *socket = shared_for(type);

    return socket != NULL && system_join(socket->fd, family_of(type), group->ip.v6.b, index);
}

void udp_leave(mDNSAddr_Type type, uint32_t index)
{
    const mDNSAddr *group = type == mDNSAddrType_IPv6 ? &AllDNSLinkGroup_v6 : &AllDNSLinkGroup_v4;
    UDPSocket *socket = shared_for(type);

    if (socket == NULL)
        return;
    /* It fails when the interface is gone, and the kernel has done it already. */
    system_leave(socket->fd, family_of(type), group->ip.v6.b, index);
    if (socket->sent_on == index)
        socket->sent_on = 0; /* the next interface may have the same number */
}

UDPSocket *mDNSPlatformUDPSocket(mDNSIPPort port)
{
    UDPSocket *socket;

    if (!question_socket_take())
        return NULL;
    socket = mDNSPlatformMemAllocateClear(sizeof(*socket));
    if (socket != NULL) {
        socket->fd = -1;
        socket->port = port;
        socket->one_server = mDNSIPPortIsZero(port);
        /* One for a question is opened when its server is known. */
        if (socket->one_server || start_socket(socket, mDNSAddrType_IPv4, 0))
            return socket;
        mDNSPlatformMemFree(socket);
    }
    question_socket_give();
    return NULL;
}

void mDNSPlatformUDPClose(UDPSocket *socket)
{
    close_socket(socket);
    mDNSPlatformMemFree(socket);
    question_socket_give();
}

mDNSu16 mDNSPlatformGetUDPPort(UDPSocket *socket)
{
    return socket->port.NotAnInteger;
}

mDNSBool mDNSPlatformUDPSocketEncounteredEOF(const UDPSocket *socket)
{
    (void)socket; /* the network has none */
    return mDNSfalse;
}

/* No question has a wish for the class of its packets. */
void mDNSPlatformSetSocktOpt(void *socket, mDNSTransport_Type transport, mDNSAddr_Type type,
                             const DNSQuestion *question)
{
    (void)socket, (void)transport, (void)type, (void)question;
}

/* ---- sending ---- */

static ssize_t send_shared(UDPSocket *socket, const void *bytes, size_t size, const mDNSAddr *to,
                           mDNSIPPort port, uint32_t index)
{
    _Alignas(struct cmsghdr) uint8_t control[SYSTEM_CONTROL] = {0};
    struct sockaddr_storage address;
    struct iovec vector = {(void *)(uintptr_t)bytes, size};
    struct msghdr message = {.msg_name = &address,
                             .msg_namelen = socket_address(&address, to, port, index),
                             .msg_iov = &vector,
                             .msg_iovlen = 1};
    const int family = family_of(to->type);

    if (mDNSAddrIsDNSMulticast(to)) {
        if (index != socket->sent_on) {
            if (!system_multicast_on(socket->fd, family, index))
                return -1;
            socket->sent_on = index;
        }
    }
    else if (index != 0)
        system_send_on(&message, control, family, index);
    return sendmsg(socket->fd, &message, 0);
}

/* Connects the socket of a question to its server, when it is not yet. */
static bool connect_to(UDPSocket *socket, const mDNSAddr *to, mDNSIPPort port, uint32_t index)
{
    struct sockaddr_storage address;
    socklen_t size;

    if (mDNSSameAddress(&socket->server, to) && mDNSSameIPPort(socket->server_port, port) &&
        socket->index == index)
        return true;
    /* Another server gets another port, and what the old one still sends is dropped. */
    close_socket(socket);
    socket->port = zeroIPPort;
    if (!start_socket(socket, to->type, index))
        return false;
    size = socket_address(&address, to, port, index);
    if (connect(socket->fd, (struct sockaddr *)&address, size) != 0)
        return false;
    socket->server = *to;
    socket->server_port = port;
    return true;
}

static ssize_t send_question(UDPSocket *socket, const void *bytes, size_t size, const mDNSAddr *to,
                             mDNSIPPort port, uint32_t index)
{
    ssize_t sent = -1;

    /* The first error may be that of an earlier packet, or of an address we no longer have. */
    for (int i = 0; i < 2 && sent < 0; i++) {
        if (!connect_to(socket, to, port, index))
            return -1;
        sent = send(socket->fd, bytes, size, 0);
        if (sent < 0 && errno != ECONNREFUSED)
            socket->server = zeroAddr;
    }
    return sent;
}

mStatus mDNSPlatformSendUDP(const mDNS *m, const void *bytes, const mDNSu8 *end,
                            mDNSInterfaceID interface, UDPSocket *socket, const mDNSAddr *to,
                            mDNSIPPort port, mDNSBool background)
{
    const size_t size = (size_t)(end - (const mDNSu8 *)bytes);
    const uint32_t index = interface_index(interface);
    ssize_t sent;

    (void)m, (void)background;
    if ((to->type != mDNSAddrType_IPv4 && to->type != mDNSAddrType_IPv6) ||
        (interface != mDNSInterface_Any && index == 0))
        return mStatus_BadParamErr;
    if (socket != NULL && socket->one_server)
        sent = send_question(socket, bytes, size, to, port, index);
    else {
        socket = shared_for(to->type);
        if (socket == NULL)
            return mStatus_HostUnreachErr;
        sent = send_shared(socket, bytes, size, to, port, index);
    }
    if (sent >= 0)
        return mStatus_NoError;
    switch (errno) {
    case EHOSTUNREACH:
    case EHOSTDOWN:
    case ENETUNREACH:
    case ENETDOWN:
    case EAFNOSUPPORT:
        return mStatus_HostUnreachErr; /* the core asks the next server at once */
    case EAGAIN:
    case ENOBUFS:
        return mStatus_NoError; /* lost, as a packet can be: the core asks again */
    default:
        return mStatus_TransientErr;
    }
}

void mDNSPlatformSourceAddrForDest(mDNSAddr *from, const mDNSAddr *to)
{
    struct sockaddr_storage address;
    socklen_t size = socket_address(&address, to, UnicastDNSPort, 0);
    mDNSIPPort port;
    int fd;

    *from = zeroAddr;
    if (size == 0)
        return;
    fd = open_socket(to->type, SOCK_DGRAM);
    if (fd < 0)
        return;
    /* Sends nothing: the kernel picks the address it would send from. */
    if (connect(fd, (struct sockaddr *)&address, size) == 0) {
        size = sizeof(address);
        if (getsockname(fd, (struct sockaddr *)&address, &size) == 0)
            from_socket_address(&address, from, &port);
    }
    close(fd);
}
