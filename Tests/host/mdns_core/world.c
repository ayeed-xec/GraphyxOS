/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "world.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "DNSCommon.h"

/* The parts of the platform layer that the core looks into begin as the core says. */
struct UDPSocket_struct {
    mDNSIPPort port;
    UDPSocket *next;
};

struct TCPSocket_struct {
    mDNSIPPort port;
    TCPSocketFlags flags;
    TCPSocket *next;
    TCPConnectionCallback callback;
    void *context;
    bool connecting, hung_up;
    uint8_t *in, *out;
    size_t in_size, out_size;
};

struct mDNS_PlatformSupport_struct {
    int unused;
};

struct watched {
    struct watched *next;
    int fd;
    udsEventCallback callback;
    void *context;
};

const char mDNSResponderVersionString_SCCS[] = "@(#) mDNSResponder test";
mDNSs32 mDNSPlatformOneSecond = 1000;

const uint8_t world_address[4] = {10, 1, 2, 10}, world_server[4] = {10, 1, 2, 53};
size_t world_blocks, world_sockets, world_watched;
unsigned long world_logged;
mDNSu32 world_next_random;
uid_t world_uid = 501;
bool world_refuses;

static mDNS_PlatformSupport support;
static mDNSs32 now;
static uint64_t random_state;
static struct settings current;
struct list {
    struct sent *first, **last;
};
static struct list sent_list = {NULL, &sent_list.first}, looped = {NULL, &looped.first};
static UDPSocket *udp_sockets;
static TCPSocket *tcp_sockets;
static struct watched *watched_first;
static NetworkInterfaceInfo interfaces[2];
static int listener = -1;
static struct sockaddr_un listener_address;
enum { CACHE_PART = 500 };
static struct cache_part {
    struct cache_part *next;
    CacheEntity entities[CACHE_PART];
} *cache_parts;

static void *need(void *block)
{
    if (block == NULL)
        abort();
    return block;
}

/* ---- memory, time and log ---- */

void *mDNSPlatformMemAllocate(mDNSu32 size)
{
    void *block = need(malloc(size));

    world_blocks++;
#if !defined(__clang__) || !__has_feature(memory_sanitizer) /* which sees it by itself */
    memset(block, 0xa5, size);                              /* what the core does not set shows */
#endif
    return block;
}

void *mDNSPlatformMemAllocateClear(mDNSu32 size)
{
    return memset(mDNSPlatformMemAllocate(size), 0, size);
}

void mDNSPlatformMemFree(void *block)
{
    if (block != NULL)
        world_blocks--;
    free(block);
}

void mDNSPlatformStrLCopy(void *to, const void *from, mDNSu32 room)
{
    if (room > 0)
        snprintf(to, room, "%s", (const char *)from);
}

mDNSu32 mDNSPlatformStrLen(const void *string)
{
    return (mDNSu32)strlen(string);
}

void mDNSPlatformMemCopy(void *to, const void *from, mDNSu32 size)
{
    memcpy(to, from, size);
}

mDNSBool mDNSPlatformMemSame(const void *a, const void *b, mDNSu32 size)
{
    return memcmp(a, b, size) == 0;
}

int mDNSPlatformMemCmp(const void *a, const void *b, mDNSu32 size)
{
    return memcmp(a, b, size);
}

void mDNSPlatformMemZero(void *block, mDNSu32 size)
{
    memset(block, 0, size);
}

void mDNSPlatformQsort(void *base, int count, int width, int (*order)(const void *, const void *))
{
    qsort(base, (size_t)count, (size_t)width, order);
}

mStatus mDNSPlatformTimeInit(void)
{
    return mStatus_NoError;
}

mDNSs32 mDNSPlatformRawTime(void)
{
    return now;
}

mDNSs32 mDNSPlatformUTC(void)
{
    return 1767225600 + (mDNSs32)((mDNSu32)now / 1000);
}

mDNSs32 mDNSPlatformContinuousTimeSeconds(void)
{
    return (mDNSs32)((mDNSu32)now / 1000);
}

void mDNSPlatformFormatTime(unsigned long time, mDNSu8 *text, int room)
{
    snprintf((char *)text, (size_t)room, "%lu", time);
}

void getLocalTimestampFromPlatformTime(mDNSs32 present, mDNSs32 time, char *text, mDNSu32 room)
{
    snprintf(text, room, "%d", present - time);
}

void getLocalTimestampNow(char *text, mDNSu32 room)
{
    snprintf(text, room, "%d", now);
}

mDNSu32 mDNSPlatformRandomNumber(void)
{
    mDNSu32 number = world_next_random;

    /* Numbers that are the same in every run (splitmix64). */
    if (number == 0) {
        uint64_t z = random_state += 0x9e3779b97f4a7c15;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9;
        z = (z ^ (z >> 27)) * 0x94d049bb133111eb;
        number = (mDNSu32)(z >> 32);
    }
    world_next_random = 0;
    return number;
}

void mDNSPlatformWriteLogMsg(const char *name, const char *message, mDNSLogLevel_t level)
{
    static int shown = -1;

    (void)level;
    if (shown < 0)
        shown = getenv("WORLD_LOG") != NULL;
    world_logged++;
    if (shown)
        fprintf(stderr, "%11d %s: %s\n", now, name, message);
}

#if MDNS_DEBUGMSGS
void mDNSPlatformWriteDebugMsg(const char *message)
{
    mDNSPlatformWriteLogMsg("debug", message, MDNS_LOG_DEBUG);
}
#endif

mDNSs32 mDNSPlatformGetPID(void)
{
    return 77;
}

void mDNSPlatformLock(const mDNS *m)
{
    (void)m;
}

void mDNSPlatformUnlock(const mDNS *m)
{
    (void)m;
}

/* ---- the network ---- */

static void append(struct list *list, mDNSInterfaceID interface, const mDNSAddr *to,
                   mDNSIPPort to_port, mDNSIPPort from_port, const void *bytes, size_t size)
{
    struct sent *sent = need(malloc(sizeof(*sent) + size));

    *sent = (struct sent){.interface = interface,
                          .to = *to,
                          .to_port = to_port,
                          .from_port = from_port,
                          .size = size};
    memcpy(sent->bytes, bytes, size);
    *list->last = sent;
    list->last = &sent->next;
}

static struct sent *take(struct list *list)
{
    struct sent *sent = list->first;

    if (sent != NULL) {
        list->first = sent->next;
        if (list->first == NULL)
            list->last = &list->first;
        sent->next = NULL;
    }
    return sent;
}

struct sent *world_sent(void)
{
    return take(&sent_list);
}

void world_forget(void)
{
    struct sent *sent;

    while ((sent = world_sent()) != NULL)
        free(sent);
}

mStatus mDNSPlatformSendUDP(const mDNS *m, const void *message, const mDNSu8 *end,
                            mDNSInterfaceID interface, UDPSocket *socket, const mDNSAddr *to,
                            mDNSIPPort port, mDNSBool background)
{
    const size_t size = (size_t)(end - (const mDNSu8 *)message);

    (void)m, (void)background;
    append(&sent_list, interface, to, port, socket != NULL ? socket->port : zeroIPPort, message,
           size);
    /* A machine hears its own multicast. */
    if (mDNSSameAddress(to, &AllDNSLinkGroup_v4))
        append(&looped, interface, to, port, zeroIPPort, message, size);
    return mStatus_NoError;
}

void world_receive(const uint8_t address[4], uint16_t from, uint16_t to, bool multicast,
                   const void *bytes, size_t size)
{
    mDNSAddr source = {.type = mDNSAddrType_IPv4}, destination = {.type = mDNSAddrType_IPv4};
    uint8_t *copy = need(malloc(size > 0 ? size : 1));

    if (size > 0)
        memcpy(copy, bytes, size);
    memcpy(source.ip.v4.b, address, 4);
    if (multicast)
        destination = AllDNSLinkGroup_v4;
    else
        memcpy(destination.ip.v4.b, world_address, 4);
    mDNSCoreReceive(&mDNSStorage, (DNSMessage *)copy, copy + size, &source,
                    mDNSOpaque16fromIntVal(from), &destination, mDNSOpaque16fromIntVal(to),
                    interfaces[0].InterfaceID, 0);
    free(copy);
}

void world_answer(const struct sent *sent, const void *bytes, size_t size)
{
    /* What has no socket of its own goes out of the one for multicast. */
    const uint16_t port = mDNSVal16(sent->from_port);

    world_receive(sent->to.ip.v4.b, mDNSVal16(sent->to_port), port != 0 ? port : 5353, false, bytes,
                  size);
}

static bool hear_self(void)
{
    struct sent *sent = take(&looped);

    if (sent == NULL)
        return false;
    world_receive(world_address, 5353, 5353, true, sent->bytes, sent->size);
    free(sent);
    return true;
}

static mDNSIPPort free_port(void)
{
    static uint16_t last;

    last = (uint16_t)(last < 49152 || last == 65535 ? 49152 : last + 1);
    return mDNSOpaque16fromIntVal(last);
}

UDPSocket *mDNSPlatformUDPSocket(mDNSIPPort port)
{
    UDPSocket *socket = need(calloc(1, sizeof(*socket)));

    socket->port = mDNSIPPortIsZero(port) ? free_port() : port;
    socket->next = udp_sockets;
    udp_sockets = socket;
    world_sockets++;
    return socket;
}

mDNSu16 mDNSPlatformGetUDPPort(UDPSocket *socket)
{
    return socket->port.NotAnInteger;
}

mDNSBool mDNSPlatformUDPSocketEncounteredEOF(const UDPSocket *socket)
{
    (void)socket;
    return mDNSfalse;
}

void mDNSPlatformUDPClose(UDPSocket *socket)
{
    UDPSocket **place = &udp_sockets;

    while (*place != socket)
        place = &(*place)->next; /* a socket that is not ours ends here */
    *place = socket->next;
    free(socket);
    world_sockets--;
}

TCPSocket *mDNSPlatformTCPSocket(TCPSocketFlags flags, mDNSAddr_Type type, mDNSIPPort *port,
                                 domainname *host, mDNSBool background)
{
    TCPSocket *socket = need(calloc(1, sizeof(*socket)));

    (void)type, (void)host, (void)background;
    if (mDNSIPPortIsZero(*port))
        *port = free_port();
    socket->port = *port;
    socket->flags = flags;
    socket->next = tcp_sockets;
    tcp_sockets = socket;
    world_sockets++;
    return socket;
}

mStatus mDNSPlatformTCPConnect(TCPSocket *socket, const mDNSAddr *to, mDNSOpaque16 port,
                               mDNSInterfaceID interface, TCPConnectionCallback callback,
                               void *context)
{
    (void)to, (void)port, (void)interface;
    socket->callback = callback;
    socket->context = context;
    socket->connecting = true;
    return mStatus_ConnPending;
}

int mDNSPlatformTCPGetFD(TCPSocket *socket)
{
    (void)socket;
    return -1;
}

void mDNSPlatformTCPCloseConnection(TCPSocket *socket)
{
    TCPSocket **place = &tcp_sockets;

    while (*place != socket)
        place = &(*place)->next;
    *place = socket->next;
    free(socket->in);
    free(socket->out);
    free(socket);
    world_sockets--;
}

long mDNSPlatformReadTCP(TCPSocket *socket, void *bytes, unsigned long room, mDNSBool *closed)
{
    size_t size = room < socket->in_size ? room : socket->in_size;

    *closed = size == 0 && socket->hung_up;
    if (size == 0)
        return 0;
    memcpy(bytes, socket->in, size);
    socket->in_size -= size;
    memmove(socket->in, socket->in + size, socket->in_size);
    return (long)size;
}

long mDNSPlatformWriteTCP(TCPSocket *socket, const char *bytes, unsigned long size)
{
    socket->out = need(realloc(socket->out, socket->out_size + size));
    memcpy(socket->out + socket->out_size, bytes, size);
    socket->out_size += size;
    return (long)size;
}

static TCPSocket *oldest(void)
{
    TCPSocket *socket = tcp_sockets;

    while (socket != NULL && socket->next != NULL)
        socket = socket->next;
    return socket;
}

size_t world_connections(void)
{
    size_t count = 0;

    for (TCPSocket *socket = tcp_sockets; socket != NULL; socket = socket->next)
        count++;
    return count;
}

void world_connect(bool good)
{
    TCPSocket *socket = oldest();

    if (socket == NULL || !socket->connecting)
        return;
    socket->connecting = false;
    socket->callback(socket, socket->context, good, good ? mStatus_NoError : mStatus_ConnFailed);
}

size_t world_written(uint8_t *bytes, size_t room)
{
    TCPSocket *socket = oldest();

    if (socket == NULL || socket->out_size > room)
        return 0;
    if (socket->out_size > 0)
        memcpy(bytes, socket->out, socket->out_size);
    room = socket->out_size;
    socket->out_size = 0;
    return room;
}

static bool is_open(const TCPSocket *wanted)
{
    for (const TCPSocket *socket = tcp_sockets; socket != NULL; socket = socket->next)
        if (socket == wanted)
            return true;
    return false;
}

void world_reply(const void *bytes, size_t size)
{
    TCPSocket *socket = oldest();

    if (socket == NULL || socket->connecting || size == 0)
        return;
    socket->in = need(realloc(socket->in, socket->in_size + size));
    memcpy(socket->in + socket->in_size, bytes, size);
    socket->in_size += size;
    /* As an event loop does: as long as something is there to be read. */
    while (is_open(socket) && socket->in_size > 0)
        socket->callback(socket, socket->context, mDNSfalse, mStatus_NoError);
}

void world_hang_up(void)
{
    TCPSocket *socket = oldest();

    if (socket == NULL || socket->connecting)
        return;
    socket->hung_up = true;
    socket->callback(socket, socket->context, mDNSfalse, mStatus_NoError);
}

/* ---- what this machine does not have ---- */

void mDNSPlatformSetSocktOpt(void *socket, mDNSTransport_Type transport, mDNSAddr_Type type,
                             const DNSQuestion *question)
{
    (void)socket, (void)transport, (void)type, (void)question;
}

void mDNSPlatformSendRawPacket(const void *message, const mDNSu8 *end, mDNSInterfaceID interface)
{
    (void)message, (void)end, (void)interface;
}

void mDNSPlatformSetLocalAddressCacheEntry(const mDNSAddr *address, const mDNSEthAddr *hardware,
                                           mDNSInterfaceID interface)
{
    (void)address, (void)hardware, (void)interface;
}

void mDNSPlatformUpdateProxyList(mDNSInterfaceID interface)
{
    (void)interface;
}

void mDNSPlatformSendKeepalive(mDNSAddr *from, mDNSAddr *to, mDNSIPPort *from_port,
                               mDNSIPPort *to_port, mDNSu32 sequence, mDNSu32 acknowledged,
                               mDNSu16 window)
{
    (void)from, (void)to, (void)from_port, (void)to_port;
    (void)sequence, (void)acknowledged, (void)window;
}

mStatus mDNSPlatformRetrieveTCPInfo(mDNSAddr *from, mDNSIPPort *from_port, mDNSAddr *to,
                                    mDNSIPPort *to_port, mDNSTCPInfo *info)
{
    (void)from, (void)from_port, (void)to, (void)to_port, (void)info;
    return mStatus_UnsupportedErr;
}

mStatus mDNSPlatformGetRemoteMacAddr(mDNSAddr *address)
{
    (void)address;
    return mStatus_UnsupportedErr;
}

mStatus mDNSPlatformStoreSPSMACAddr(mDNSAddr *address, char *interface)
{
    (void)address, (void)interface;
    return mStatus_UnsupportedErr;
}

mStatus mDNSPlatformClearSPSData(void)
{
    return mStatus_UnsupportedErr;
}

mStatus mDNSPlatformStoreOwnerOptRecord(char *interface, DNSMessage *message, int size)
{
    (void)interface, (void)message, (void)size;
    return mStatus_UnsupportedErr;
}

void mDNSPlatformSetAllowSleep(mDNSBool allowed, const char *reason)
{
    (void)allowed, (void)reason;
}

void mDNSPlatformPreventSleep(mDNSu32 seconds, const char *reason)
{
    (void)seconds, (void)reason;
}

void mDNSPlatformSendWakeupPacket(mDNSInterfaceID interface, char *hardware, char *address,
                                  int iteration)
{
    (void)interface, (void)hardware, (void)address, (void)iteration;
}

mDNSBool mDNSPlatformInterfaceIsD2D(mDNSInterfaceID interface)
{
    (void)interface;
    return mDNSfalse;
}

mDNSBool mDNSPlatformValidRecordForQuestion(const ResourceRecord *record,
                                            const DNSQuestion *question)
{
    (void)record, (void)question;
    return mDNStrue;
}

mDNSBool mDNSPlatformValidRecordForInterface(const AuthRecord *record, mDNSInterfaceID interface)
{
    (void)record, (void)interface;
    return mDNStrue;
}

mDNSBool mDNSPlatformValidQuestionForInterface(const DNSQuestion *question,
                                               const NetworkInterfaceInfo *interface)
{
    (void)question, (void)interface;
    return mDNStrue;
}

void mDNSPlatformSourceAddrForDest(mDNSAddr *from, const mDNSAddr *to)
{
    (void)to;
    *from = interfaces[0].ip;
}

void mDNSPlatformDynDNSHostNameStatusChanged(const domainname *name, mStatus status)
{
    (void)name, (void)status;
}

void RecordUpdatedNiceLabel(mDNSs32 delay)
{
    (void)delay;
}

void FreeEtcHosts(mDNS *m, AuthRecord *record, mStatus result)
{
    (void)m, (void)record, (void)result;
}

/* ---- interfaces and settings ---- */

mDNSInterfaceID mDNSPlatformInterfaceIDfromInterfaceIndex(mDNS *m, mDNSu32 index)
{
    (void)m;
    if (index == kDNSServiceInterfaceIndexLocalOnly)
        return mDNSInterface_LocalOnly;
    return index == WORLD_INTERFACE ? interfaces[0].InterfaceID : mDNSInterface_Any;
}

mDNSu32 mDNSPlatformInterfaceIndexfromInterfaceID(mDNS *m, mDNSInterfaceID interface,
                                                  mDNSBool quiet)
{
    (void)m, (void)quiet;
    if (interface == mDNSInterface_LocalOnly)
        return kDNSServiceInterfaceIndexLocalOnly;
    if (interface == mDNSInterface_P2P)
        return kDNSServiceInterfaceIndexP2P;
    return interface == interfaces[0].InterfaceID ? WORLD_INTERFACE : 0;
}

mStatus mDNSPlatformGetPrimaryInterface(mDNSAddr *v4, mDNSAddr *v6, mDNSAddr *router)
{
    *v4 = interfaces[0].ip;
    *v6 = zeroAddr;
    router->type = mDNSAddrType_IPv4;
    memcpy(router->ip.v4.b, (const uint8_t[]){10, 1, 2, 1}, 4);
    return mStatus_NoError;
}

mDNSBool mDNSPlatformSetDNSConfig(mDNSBool servers, mDNSBool search, domainname *name,
                                  DNameListElem **registration, DNameListElem **browsing,
                                  mDNSBool last)
{
    static const struct server usual = {NULL, {10, 1, 2, 53}};
    const struct server *list = current.servers != NULL ? current.servers : &usual;
    size_t count = current.servers != NULL ? current.server_count : 1;

    (void)last;
    if (name != NULL)
        name->c[0] = 0;
    if (registration != NULL)
        *registration = NULL;
    if (browsing != NULL)
        *browsing = NULL;
    for (size_t i = 0; servers && !current.no_server && i < count; i++) {
        mDNSAddr address = {.type = mDNSAddrType_IPv4};
        domainname domain = {.c = {0}};
        if (list[i].domain != NULL &&
            MakeDomainNameFromDNSNameString(&domain, list[i].domain) == NULL)
            abort();
        memcpy(address.ip.v4.b, list[i].address, 4);
        mDNS_AddDNSServer(&mDNSStorage, &domain, mDNSInterface_Any, 0, &address, UnicastDNSPort,
                          kScopeNone, 0, mDNSfalse, mDNSfalse, mDNSfalse, mDNSfalse, 0, mDNStrue,
                          mDNStrue, mDNSfalse);
    }
    for (size_t i = 0; search && i < current.search_count; i++)
        mDNS_AddSearchDomain_CString(current.search[i], mDNSInterface_Any);
    return mDNStrue;
}

mStatus mDNSPlatformInit(mDNS *m)
{
    m->CanReceiveUnicastOn5353 = mDNStrue;
    MakeDomainLabelFromLiteralString(&m->nicelabel, "Test Machine");
    MakeDomainLabelFromLiteralString(&m->hostlabel, "test-machine");
    mDNS_SetFQDN(m);

    memset(interfaces, 0, sizeof(interfaces));
    for (size_t i = 0; i < 2; i++) {
        NetworkInterfaceInfo *one = &interfaces[i];
        one->InterfaceID = (mDNSInterfaceID)&interfaces[0];
        one->Advertise = m->AdvertiseLocalAddresses;
        one->McastTxRx = mDNStrue;
        memcpy(one->MAC.b, (const uint8_t[]){2, 0, 0, 0, 0, 10}, 6);
        strcpy(one->ifname, "en0");
        if (i == 0) {
            one->ip.type = one->mask.type = mDNSAddrType_IPv4;
            memcpy(one->ip.ip.v4.b, world_address, 4);
            memcpy(one->mask.ip.v4.b, (const uint8_t[]){255, 255, 255, 0}, 4);
        }
        else {
            one->ip.type = one->mask.type = mDNSAddrType_IPv6;
            one->ip.ip.v6.b[0] = 0xfe;
            one->ip.ip.v6.b[1] = 0x80;
            one->ip.ip.v6.b[15] = 0x10;
            memset(one->mask.ip.v6.b, 0xff, 8);
        }
        mDNS_RegisterInterface(m, one, NormalActivation);
    }
    mDNSCoreInitComplete(m, mStatus_NoError);
    return mStatus_NoError;
}

void mDNSPlatformClose(mDNS *m)
{
    for (size_t i = 2; i-- > 0;)
        mDNS_DeregisterInterface(m, &interfaces[i], NormalActivation);
}

/* ---- clients ---- */

mDNSBool udsSupportAcceptClient(dnssd_sock_t fd, mDNSu32 *uid)
{
    (void)fd;
    if (world_refuses)
        return mDNSfalse;
    *uid = world_uid;
    return mDNStrue;
}

mStatus udsSupportAddFDToEventLoop(dnssd_sock_t fd, udsEventCallback callback, void *context,
                                   void **data)
{
    struct watched *one = need(malloc(sizeof(*one)));

    *one = (struct watched){watched_first, fd, callback, context};
    watched_first = one;
    world_watched++;
    if (data != NULL)
        *data = one;
    return mStatus_NoError;
}

ssize_t udsSupportReadFD(dnssd_sock_t fd, char *bytes, mDNSu32 room, int flags, void *data)
{
    (void)data;
    return recv(fd, bytes, room, flags);
}

ssize_t udsSupportReadRequest(dnssd_sock_t fd, void *bytes, size_t room, dnssd_sock_t *carried)
{
    union {
        struct cmsghdr header;
        char room[CMSG_SPACE(512 * sizeof(int))];
    } control;
    struct iovec vector = {bytes, room};
    struct msghdr message = {.msg_iov = &vector,
                             .msg_iovlen = 1,
                             .msg_control = control.room,
                             .msg_controllen = sizeof(control.room)};
    ssize_t size = recvmsg(fd, &message, 0);

    *carried = -1;
    if (size < 0)
        return size;
    for (struct cmsghdr *one = CMSG_FIRSTHDR(&message); one != NULL;
         one = CMSG_NXTHDR(&message, one)) {
        size_t count = (one->cmsg_len - CMSG_LEN(0)) / sizeof(int);
        if (one->cmsg_level != SOL_SOCKET || one->cmsg_type != SCM_RIGHTS)
            continue;
        for (size_t i = 0; i < count; i++) {
            int each;
            memcpy(&each, CMSG_DATA(one) + i * sizeof(int), sizeof(each));
            if (*carried < 0 && size > 0)
                *carried = each;
            else
                close(each);
        }
    }
    return size;
}

mStatus udsSupportRemoveFDFromEventLoop(dnssd_sock_t fd, void *data)
{
    (void)data;
    for (struct watched **place = &watched_first; *place != NULL; place = &(*place)->next) {
        struct watched *one = *place;
        if (one->fd != fd)
            continue;
        *place = one->next;
        free(one);
        world_watched--;
        close(fd);
        return mStatus_NoError;
    }
    return mStatus_NoSuchNameErr;
}

/* Calls each client that has sent something, once. Whether there was one. */
static bool serve(void)
{
    static struct pollfd *list;
    static size_t room;
    size_t count = 0;

    if (world_watched > room) {
        room = world_watched * 2;
        list = need(realloc(list, room * sizeof(*list)));
    }
    for (struct watched *one = watched_first; one != NULL; one = one->next)
        list[count++] = (struct pollfd){.fd = one->fd, .events = POLLIN};
    if (count == 0 || poll(list, count, 0) <= 0)
        return false;
    for (size_t i = 0; i < count; i++) {
        struct watched *one = watched_first;
        if (list[i].revents == 0)
            continue;
        while (one != NULL && one->fd != list[i].fd) /* gone by what another one did */
            one = one->next;
        if (one != NULL)
            one->callback(one->fd, one->context);
    }
    return true;
}

int world_client(void)
{
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);

    if (fd < 0 ||
        connect(fd, (struct sockaddr *)&listener_address, sizeof(listener_address)) != 0) {
        perror("world_client");
        abort();
    }
    return fd;
}

static void listen_for_clients(void)
{
    socklen_t size = sizeof(listener_address);

    /* Bound to no name of its own, so that nothing is left in the file system (Linux). */
    memset(&listener_address, 0, sizeof(listener_address));
    listener_address.sun_family = AF_UNIX;
    snprintf(listener_address.sun_path + 1, sizeof(listener_address.sun_path) - 1, "mdns_core.%ld",
             (long)getpid());
    listener = socket(AF_UNIX, SOCK_STREAM, 0);
    if (listener < 0 || bind(listener, (struct sockaddr *)&listener_address, size) != 0) {
        perror("the socket of the clients");
        abort();
    }
}

/* ---- a cycle ---- */

static CacheEntity *more_cache(void)
{
    struct cache_part *part = need(malloc(sizeof(*part)));

    part->next = cache_parts;
    cache_parts = part;
    return part->entities;
}

static void changed(mDNS *m, mStatus what)
{
    if (what == mStatus_ConfigChanged)
        udsserver_handle_configchange(m);
    else if (what == mStatus_GrowCache)
        mDNS_GrowCache(m, more_cache(), CACHE_PART);
}

void world_open(const struct settings *settings, mDNSs32 clock)
{
    signal(SIGPIPE, SIG_IGN); /* as the daemon does */
    mDNS_LoggingEnabled = 1;  /* so that what goes into the log is read too */
    now = clock;
    random_state = 1;
    current = settings != NULL ? *settings : (struct settings){0};
    memset(&mDNSStorage, 0, sizeof(mDNSStorage));
    if (mDNS_Init(&mDNSStorage, &support, more_cache(), CACHE_PART,
                  mDNS_Init_AdvertiseLocalAddresses, changed, NULL) != mStatus_NoError)
        abort();
    listen_for_clients();
    if (udsserver_init(&listener, 1) != 0)
        abort();
    udsserver_handle_configchange(&mDNSStorage);
}

void world_change(const struct settings *settings)
{
    current = *settings;
    uDNS_SetupDNSConfig(&mDNSStorage);
}

void world_run(mDNSs32 ms)
{
    const mDNSs32 end = now + ms;

    for (;;) {
        mDNSs32 next = udsserver_idle(mDNS_Execute(&mDNSStorage)) - mDNSStorage.timenow_adjust;
        if (serve() || hear_self())
            continue;
        if (now == end)
            return;
        if (next - now < 1)
            next = now + 1;
        now = next - end > 0 ? end : next;
    }
}

void world_describe(void)
{
    const int nowhere = open("/dev/null", O_WRONLY | O_CLOEXEC);

    udsserver_info_dump_to_fd(nowhere);
    close(nowhere);
}

static void release_names(DNameListElem **list)
{
    while (*list != NULL) {
        DNameListElem *one = *list;
        *list = one->next;
        mDNSPlatformMemFree(one);
    }
}

/* What the core keeps until its process ends, so that all that is left is a leak. */
static void release_core(mDNS *m)
{
    AuthHash *hash = &m->rrauth;

    for (DNSServer *server = m->DNSServers, *next; server != NULL; server = next) {
        next = server->next;
        mDNSPlatformMemFree(server);
    }
    for (DomainEnumerationOp *one = m->domainsToDoEnumeration, *next; one != NULL; one = next) {
        next = one->next;
        for (size_t type = 0; type < mDNS_DomainTypeMaxCount; type++)
            if (one->enumerations[type] != NULL && one->enumerations[type]->domainList == NULL &&
                one->enumerations[type]->activeClientCount == 0)
                mDNSPlatformMemFree(one->enumerations[type]);
        mDNSPlatformMemFree(one);
    }
    release_names(&AutoBrowseDomains);
    release_names(&AutoRegistrationDomains);
    while (SearchList != NULL) {
        SearchListElem *one = SearchList;
        SearchList = one->next;
        if (one->AuthRecs == NULL)
            mDNSPlatformMemFree(one);
    }
    for (size_t slot = 0; slot < AUTH_HASH_SLOTS; slot++)
        for (AuthGroup *group = hash->rrauth_hash[slot], *next; group != NULL; group = next) {
            next = group->next;
            if (group->members != NULL)
                continue;
            if (group->name != (domainname *)group->namestorage)
                mDNSPlatformMemFree(group->name);
            mDNSPlatformMemFree(group);
        }
    for (AuthEntity *entity = hash->rrauth_free, *next; entity != NULL; entity = next) {
        next = entity->next;
        mDNSPlatformMemFree(entity);
    }
}

/* Records that wait for a DNS server to take them back, which it did not do in time. */
static void give_up(mDNS *m)
{
    AuthRecord *record;

    do {
        mDNS_Lock(m);
        for (record = m->ResourceRecords; record != NULL; record = record->next)
            if (record->resrec.RecordType == kDNSRecordTypeDeregistering)
                break;
        if (record != NULL) {
            if (record->nta != NULL)
                CancelGetZoneData(m, record->nta);
            record->nta = NULL;
            CompleteDeregistration(m, record);
        }
        mDNS_Unlock(m);
    } while (record != NULL);
}

void world_close(void)
{
    struct cache_part *part;
    struct sent *sent;

    world_run(0);
    mDNS_StartExit(&mDNSStorage);
    for (int i = 0; i < 100 && !mDNS_ExitNow(&mDNSStorage, mDNS_TimeNow_NoLock(&mDNSStorage)); i++)
        world_run(100);
    udsserver_exit();
    give_up(&mDNSStorage);
    if (mDNSStorage.ReverseMap.ThisQInterval != -1) /* asks for the name of this machine */
        mDNS_StopQuery(&mDNSStorage, &mDNSStorage.ReverseMap);
    if (mDNSStorage.NATMcastRecvskt != NULL)
        mDNSPlatformUDPClose(mDNSStorage.NATMcastRecvskt);
    if (mDNSStorage.SSDPSocket != NULL)
        mDNSPlatformUDPClose(mDNSStorage.SSDPSocket);
    world_run(0); /* the records that only programs of this machine see go here */
    mDNS_FinalExit(&mDNSStorage);
    release_core(&mDNSStorage);
    udsSupportRemoveFDFromEventLoop(listener, NULL);
    while ((part = cache_parts) != NULL) {
        cache_parts = part->next;
        free(part);
    }
    world_forget();
    while ((sent = take(&looped)) != NULL)
        free(sent);
    memset(&mDNSStorage, 0, sizeof(mDNSStorage)); /* a pointer in it would hide a leak */
}
