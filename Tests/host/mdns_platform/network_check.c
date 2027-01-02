/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The core over the platform layer, with real sockets on the loopback interface: a DNS
 * server of the test over UDP and TCP, a neighbour that speaks multicast, and a list of
 * interfaces that changes.
 */

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "check.h"
#include "config.h"
#include "dns.h"
#include "dns_sd.h"
#include "loop.h"
#include "machine.h"
#include "platform.h"
#include "release.h"
#include "settings.h"
#include "uDNS.h"
#include "uds_daemon.h"

enum { CACHE = 200, PATIENCE = 10000 };

static mDNS_PlatformSupport *const no_support = NULL;
static CacheEntity cache[CACHE];
static struct message reply;
static uint8_t packet[65536];

/* ---- running ---- */

/* Runs the program until <done> says so; false when that takes too long. */
static bool run_until(bool (*done)(void *), void *context, int64_t ms)
{
    const int64_t end = system_running() + ms;

    for (;;) {
        mDNSs32 wait =
            (mDNSs32)((mDNSu32)mDNS_Execute(&mDNSStorage) - (mDNSu32)mDNS_TimeNow(&mDNSStorage));
        int64_t left = end - system_running();

        if (done != NULL && done(context))
            return true;
        if (left <= 0)
            return false;
        if (wait < 0)
            wait = 0;
        loop_turn(wait < left ? wait : left);
    }
}

static void run_for(int64_t ms)
{
    run_until(NULL, NULL, ms);
}

static size_t open_files(void)
{
    size_t files = 0;

    for (int fd = 0; fd < 1024; fd++)
        files += fcntl(fd, F_GETFD) >= 0;
    return files;
}

static dns_config_t *next_settings; /* those that the next core begins with */

static void open_core(void)
{
    memset(&mDNSStorage, 0, sizeof(mDNSStorage));
    memset(cache, 0xa5, sizeof(cache));
    CHECK(mDNS_Init(&mDNSStorage, no_support, cache, CACHE, mDNS_Init_AdvertiseLocalAddresses,
                    mDNS_Init_NoInitCallback, mDNS_Init_NoInitCallbackContext) == mStatus_NoError);
    CHECK(mDNSStorage.mDNSPlatformStatus == mStatus_NoError);
    CHECK(settings_take(&mDNSStorage, next_settings) == NULL);
    next_settings = NULL;
}

static bool may_exit(void *context)
{
    (void)context;
    return mDNS_ExitNow(&mDNSStorage, mDNS_TimeNow(&mDNSStorage));
}

static void close_core(void)
{
    config_free(settings_take(&mDNSStorage, NULL));
    CHECK(mDNSStorage.DNSServers == NULL);
    mDNS_StartExit(&mDNSStorage);
    CHECK(run_until(may_exit, NULL, PATIENCE));
    mDNS_FinalExit(&mDNSStorage);
    release_core(&mDNSStorage);
}

/* ---- questions ---- */

struct ask {
    DNSQuestion question;
    unsigned added, negative;
    mDNSu8 last[16];
};

static void answered(mDNS *m, DNSQuestion *question, const ResourceRecord *record, QC_result what)
{
    struct ask *ask = question->QuestionContext;

    (void)m;
    if (what == QC_rmv)
        return;
    if (record->RecordType == kDNSRecordTypePacketNegative)
        ask->negative++;
    else {
        ask->added++;
        if (record->rrtype == A)
            memcpy(ask->last, record->rdata->u.ipv4.b, 4);
        else if (record->rrtype == AAAA)
            memcpy(ask->last, record->rdata->u.ipv6.b, 16);
    }
}

static void start(struct ask *ask, const char *name, uint16_t type)
{
    domainname domain;

    memset(ask, 0, sizeof(*ask));
    if (MakeDomainNameFromDNSNameString(&domain, name) == NULL)
        abort();
    mDNS_SetupQuestion(&ask->question, mDNSInterface_Any, &domain, type, answered, ask);
    ask->question.ReturnIntermed = mDNStrue;
    CHECK(mDNS_StartQuery(&mDNSStorage, &ask->question) == mStatus_NoError);
}

static void stop(struct ask *ask)
{
    mDNS_StopQuery(&mDNSStorage, &ask->question);
}

static bool is_answered(void *context)
{
    const struct ask *ask = context;

    return ask->added + ask->negative > 0;
}

/* ---- a DNS server ---- */

static int server_socket(int family, int kind, uint16_t *port)
{
    struct sockaddr_storage address = {.ss_family = (sa_family_t)family};
    socklen_t size = family == AF_INET6 ? sizeof(struct sockaddr_in6) : sizeof(struct sockaddr_in);
    int fd = socket(family, kind | SOCK_NONBLOCK, 0);

    if (family == AF_INET6)
        ((struct sockaddr_in6 *)&address)->sin6_addr = in6addr_loopback;
    else
        ((struct sockaddr_in *)&address)->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    memcpy((uint8_t *)&address + 2, port, 2);
    if (fd < 0 || bind(fd, (struct sockaddr *)&address, size) != 0 ||
        getsockname(fd, (struct sockaddr *)&address, &size) != 0) {
        perror("a server on the loopback interface");
        exit(1);
    }
    memcpy(port, (uint8_t *)&address + 2, 2);
    return fd;
}

/* One more server of the test for the next core, after those before. */
static void use_server(int family, uint16_t port, uint32_t index)
{
    static uint64_t generation;

    if (next_settings == NULL)
        next_settings = config_new(++generation);
    config_add(next_settings, ANY_LIST,
               (struct resolver){.servers = family == AF_INET6 ? "::1" : "127.0.0.1",
                                 .port = ntohs(port),
                                 .index = index,
                                 .flags = BOTH});
}

struct request {
    int fd;
    ssize_t size;
    struct sockaddr_storage from;
    socklen_t from_size;
};

static bool was_asked(void *context)
{
    struct request *request = context;

    request->from_size = sizeof(request->from);
    request->size = recvfrom(request->fd, packet, sizeof(packet), 0,
                             (struct sockaddr *)&request->from, &request->from_size);
    return request->size > 0;
}

/* Waits for the question, which has to be for this name. */
static struct request must_ask(int fd, const char *name, uint16_t type)
{
    struct request request = {.fd = fd};
    char found[256];
    uint16_t found_type;

    if (!run_until(was_asked, &request, PATIENCE)) {
        fprintf(stderr, "nobody asked for %s\n", name);
        exit(1);
    }
    CHECK(dns_asks(packet, (size_t)request.size, found, &found_type) && strcmp(found, name) == 0 &&
          found_type == type);
    return request;
}

static void answer(const struct request *request, int from)
{
    CHECK(sendto(from, reply.bytes, reply.size, 0, (const struct sockaddr *)&request->from,
                 request->from_size) == (ssize_t)reply.size);
}

static void begin_reply(const char *name, uint16_t type, uint16_t flags)
{
    dns_begin(&reply, dns_get16(packet), flags);
    dns_question(&reply, name, type);
}

static void udp(int family)
{
    uint16_t port = 0, other_port = 0;
    const int fd = server_socket(family, SOCK_DGRAM, &port);
    const int stranger = server_socket(family, SOCK_DGRAM, &other_port);
    struct ask ask, second;
    struct request request, next;

    use_server(family, port, 0);
    open_core();
    start(&ask, "a.example.com", A);
    request = must_ask(fd, "a.example.com", A);
    /* The right answer from the wrong place: the kernel does not bring it. */
    begin_reply("a.example.com", A, RESPONSE);
    dns_a(&reply, "a.example.com", 300, 66);
    answer(&request, stranger);
    run_for(200);
    CHECK(!is_answered(&ask));
    begin_reply("a.example.com", A, RESPONSE);
    dns_a(&reply, "a.example.com", 300, 7);
    answer(&request, fd);
    CHECK(run_until(is_answered, &ask, PATIENCE));
    CHECK(ask.added == 1 && ask.negative == 0 && ask.last[3] == 7);

    /* Each question has its own port. */
    start(&second, "b.example.com", A);
    next = must_ask(fd, "b.example.com", A);
    CHECK(memcmp(&next.from, &request.from, 8) != 0);
    begin_reply("b.example.com", A, RESPONSE | NXDOMAIN);
    dns_soa(&reply, "example.com", 900, 120);
    answer(&next, fd);
    CHECK(run_until(is_answered, &second, PATIENCE));
    CHECK(second.added == 0 && second.negative == 1);
    stop(&second);
    stop(&ask);
    close_core();
    close(fd);
    close(stranger);
}

/* The first server is not there: the second one is asked, from another port. */
static void next_server(void)
{
    uint16_t port = 0, closed_port = 0;
    const int fd = server_socket(AF_INET, SOCK_DGRAM, &port);
    const int closed = server_socket(AF_INET, SOCK_DGRAM, &closed_port);
    struct ask ask;
    struct request first, second;

    use_server(AF_INET, closed_port, 0);
    use_server(AF_INET, port, 0);
    open_core();
    start(&ask, "c.example.com", A);
    first = must_ask(closed, "c.example.com", A);
    close(closed); /* what is sent to it from now on is refused */
    second = must_ask(fd, "c.example.com", A);
    CHECK(memcmp(&first.from, &second.from, 8) != 0);
    begin_reply("c.example.com", A, RESPONSE);
    dns_a(&reply, "c.example.com", 300, 8);
    answer(&second, fd);
    CHECK(run_until(is_answered, &ask, PATIENCE));
    CHECK(ask.added == 1 && ask.last[3] == 8);
    stop(&ask);
    close_core();
    close(fd);
}

/* A server that is reached only through one interface. */
static void bound(void)
{
    uint16_t port = 0;
    const int fd = server_socket(AF_INET, SOCK_DGRAM, &port);
    struct ask ask;
    struct request request;

    use_server(AF_INET, port, LOOPBACK);
    open_core();
    start(&ask, "d.example.com", A);
    request = must_ask(fd, "d.example.com", A);
    begin_reply("d.example.com", A, RESPONSE);
    dns_a(&reply, "d.example.com", 300, 9);
    answer(&request, fd);
    CHECK(run_until(is_answered, &ask, PATIENCE));
    CHECK(ask.last[3] == 9);
    stop(&ask);
    close_core();
    close(fd);
}

/* ---- TCP ---- */

static int accepted;

static bool was_connected(void *context)
{
    accepted = accept4(*(int *)context, NULL, NULL, SOCK_NONBLOCK);
    return accepted >= 0;
}

static size_t received;

static bool was_sent(void *context)
{
    ssize_t size = recv(accepted, packet + received, sizeof(packet) - received, 0);

    (void)context;
    if (size > 0)
        received += (size_t)size;
    return received >= 2 && received == dns_get16(packet) + 2u;
}

/* An answer that is too long for a packet: asked for again over TCP, and read in pieces. */
static void tcp(int family, bool hang_up)
{
    uint16_t port = 0;
    int fd = server_socket(family, SOCK_DGRAM, &port);
    int listener = server_socket(family, SOCK_STREAM, &port);
    struct ask ask;
    struct request request;
    char name[256];
    uint16_t type;
    uint8_t size[2];

    CHECK(listen(listener, 5) == 0);
    use_server(family, port, 0);
    open_core();
    start(&ask, "long.example.com", TXT);
    request = must_ask(fd, "long.example.com", TXT);
    begin_reply("long.example.com", TXT, RESPONSE | TRUNCATED);
    answer(&request, fd);
    CHECK(run_until(was_connected, &listener, PATIENCE));
    received = 0;
    CHECK(run_until(was_sent, NULL, PATIENCE));
    CHECK(dns_asks(packet + 2, received - 2, name, &type) &&
          strcmp(name, "long.example.com") == 0 && type == TXT);
    memmove(packet, packet + 2, received - 2);

    begin_reply("long.example.com", TXT, RESPONSE);
    for (int i = 0; i < 30; i++) {
        uint8_t text[101] = {100};
        size_t place = dns_record(&reply, ANSWER, "long.example.com", TXT, IN, 300);

        memset(text + 1, 'a' + i % 26, 100);
        text[1] = (uint8_t)('0' + i);
        dns_put(&reply, text, sizeof(text));
        dns_end(&reply, place);
    }
    size[0] = (uint8_t)(reply.size >> 8);
    size[1] = (uint8_t)reply.size;
    CHECK(send(accepted, size, 1, 0) == 1);
    run_for(20);
    CHECK(send(accepted, size + 1, 1, 0) == 1);
    for (size_t place = 0; place < reply.size; place += 700) {
        size_t part = reply.size - place < 700 ? reply.size - place : 700;

        if (hang_up && place > 0)
            break;
        run_for(20);
        CHECK(!is_answered(&ask));
        CHECK(send(accepted, reply.bytes + place, part, 0) == (ssize_t)part);
    }
    if (hang_up) {
        /* It ends in the middle: that is no answer, and nothing waits for more of it. */
        close(accepted);
        run_for(200);
        CHECK(!is_answered(&ask) && ask.question.tcp == NULL);
    }
    else {
        CHECK(run_until(is_answered, &ask, PATIENCE));
        CHECK(ask.added == 30 && ask.negative == 0);
        close(accepted);
    }
    stop(&ask);
    close_core();
    close(listener);
    close(fd);
}

/* Nobody takes the connection. */
static mStatus connect_result;
static unsigned connect_calls;

static void connect_done(TCPSocket *socket, void *context, mDNSBool good, mStatus error)
{
    connect_calls++;
    connect_result = error;
    CHECK(!good && context == &connect_calls);
    mDNSPlatformTCPCloseConnection(socket);
}

static bool connect_called(void *context)
{
    (void)context;
    return connect_calls > 0;
}

static TCPSocket *quiet;

static void quiet_done(TCPSocket *socket, void *context, mDNSBool good, mStatus error)
{
    (void)context;
    CHECK(good && error == mStatus_NoError);
    quiet = socket;
}

static bool is_connected(void *context)
{
    (void)context;
    return quiet != NULL;
}

/* A connection on which nothing came yet is neither closed nor broken. */
static void nothing_yet(void)
{
    uint16_t port = 0;
    int listener = server_socket(AF_INET, SOCK_STREAM, &port);
    const mDNSAddr to = {.type = mDNSAddrType_IPv4, .ip.v4.b = {127, 0, 0, 1}};
    mDNSIPPort own = zeroIPPort;
    TCPSocket *socket;
    mDNSBool closed = mDNStrue;
    char bytes[8];

    CHECK(listen(listener, 5) == 0);
    open_core();
    socket = mDNSPlatformTCPSocket(0, mDNSAddrType_IPv4, &own, NULL, mDNSfalse);
    CHECK(mDNSPlatformTCPConnect(socket, &to, (mDNSOpaque16){.NotAnInteger = port},
                                 mDNSInterface_Any, quiet_done, NULL) == mStatus_ConnPending);
    CHECK(run_until(is_connected, NULL, PATIENCE) && quiet == socket);
    CHECK(mDNSPlatformReadTCP(socket, bytes, sizeof(bytes), &closed) == 0 && !closed);
    mDNSPlatformTCPCloseConnection(socket);
    close_core();
    close(listener);
}

static void refused(void)
{
    uint16_t port = 0;
    int closed = server_socket(AF_INET, SOCK_STREAM, &port);
    mDNSAddr to = {.type = mDNSAddrType_IPv4, .ip.v4.b = {127, 0, 0, 1}};
    mDNSIPPort own = zeroIPPort;
    TCPSocket *socket;
    mStatus result;

    open_core();
    CHECK(mDNSPlatformTCPSocket(kTCPSocketFlags_UseTLS, mDNSAddrType_IPv4, &own, NULL, mDNSfalse) ==
          NULL);
    socket = mDNSPlatformTCPSocket(0, mDNSAddrType_IPv4, &own, NULL, mDNSfalse);
    CHECK(socket != NULL && !mDNSIPPortIsZero(own));
    close(closed);
    result = mDNSPlatformTCPConnect(socket, &to, (mDNSOpaque16){.NotAnInteger = port},
                                    mDNSInterface_Any, connect_done, &connect_calls);
    CHECK(result == mStatus_ConnPending || result == mStatus_ConnFailed);
    if (result == mStatus_ConnPending) {
        CHECK(run_until(connect_called, NULL, PATIENCE));
        CHECK(connect_result == mStatus_ConnFailed && connect_calls == 1);
    }
    else
        mDNSPlatformTCPCloseConnection(socket);
    close_core();
}

/* ---- sockets by themselves ---- */

static mStatus send_to(UDPSocket *socket, const mDNSAddr *to, size_t size)
{
    return mDNSPlatformSendUDP(&mDNSStorage, packet, packet + size, mDNSInterface_Any, socket, to,
                               mDNSOpaque16fromIntVal(9), mDNSfalse);
}

static void sockets(void)
{
    static UDPSocket *all[QUESTION_SOCKETS];
    mDNSAddr to = {.type = mDNSAddrType_IPv4, .ip.v4.b = {127, 0, 0, 1}}, from;
    const size_t files = open_files();
    UDPSocket *fixed;
    mDNSu16 port;
    const uint8_t bytes[12] = {0};

    open_core();
    fixed = mDNSPlatformUDPSocket(mDNSOpaque16fromIntVal(5350));
    CHECK(fixed != NULL && ntohs(mDNSPlatformGetUDPPort(fixed)) == 5350);
    for (size_t i = 0; i < QUESTION_SOCKETS - 1; i++)
        CHECK((all[i] = mDNSPlatformUDPSocket(zeroIPPort)) != NULL);
    CHECK(mDNSPlatformUDPSocket(zeroIPPort) == NULL);
    for (size_t i = 0; i < QUESTION_SOCKETS - 1; i++)
        mDNSPlatformUDPClose(all[i]);

    /* Addresses of no family, and interfaces that are none. */
    from.type = 0;
    CHECK(mDNSPlatformSendUDP(&mDNSStorage, bytes, bytes + 12, mDNSInterface_Any, NULL, &zeroAddr,
                              UnicastDNSPort, mDNSfalse) == mStatus_BadParamErr);
    CHECK(mDNSPlatformSendUDP(&mDNSStorage, bytes, bytes + 12, mDNSInterface_LocalOnly, NULL, &to,
                              UnicastDNSPort, mDNSfalse) == mStatus_BadParamErr);

    /* After an error that is not of the server the next packet has a new socket. */
    all[0] = mDNSPlatformUDPSocket(zeroIPPort);
    CHECK(send_to(all[0], &to, 12) == mStatus_NoError);
    port = mDNSPlatformGetUDPPort(all[0]);
    CHECK(port != 0 && send_to(all[0], &to, 12) == mStatus_NoError);
    CHECK(mDNSPlatformGetUDPPort(all[0]) == port);
    CHECK(send_to(all[0], &to, sizeof(packet)) == mStatus_TransientErr); /* too long */
    CHECK(mDNSPlatformGetUDPPort(all[0]) != port);
    CHECK(send_to(all[0], &to, 12) == mStatus_NoError);
    mDNSPlatformUDPClose(all[0]);

    mDNSPlatformSourceAddrForDest(&from, &to);
    CHECK(mDNSSameAddress(&from, &to));
    mDNSPlatformSourceAddrForDest(&from, &zeroAddr);
    CHECK(from.type == 0);
    mDNSPlatformUDPClose(fixed);
    close_core();
    loop_turn(0);
    CHECK(open_files() == files + 1); /* the test's end of the routing socket */
}

/* ---- multicast ---- */

static void fill_group(struct sockaddr_storage *to, socklen_t *size, int family)
{
    memset(to, 0, sizeof(*to));
    to->ss_family = (sa_family_t)family;
    if (family == AF_INET6) {
        struct sockaddr_in6 *v6 = (struct sockaddr_in6 *)to;

        v6->sin6_port = htons(5353);
        v6->sin6_scope_id = LOOPBACK;
        inet_pton(AF_INET6, "ff02::fb", &v6->sin6_addr);
        *size = sizeof(*v6);
    }
    else {
        struct sockaddr_in *v4 = (struct sockaddr_in *)to;

        v4->sin_port = htons(5353);
        inet_pton(AF_INET, "224.0.0.251", &v4->sin_addr);
        *size = sizeof(*v4);
    }
}

/* Another program on the same link, that asks from a port of its own (RFC 6762, 6.7). */
static void multicast(int family)
{
    uint16_t port = 0;
    const int fd = server_socket(family, SOCK_DGRAM, &port);
    AuthRecord record;
    domainname name;
    struct sockaddr_storage group;
    socklen_t size;
    struct request request = {.fd = fd};
    char own[64], found[256];

    /* A name that no other run of this test on the same link has. */
    snprintf(own, sizeof(own), "shared-%d.local", (int)getpid());
    CHECK(system_multicast_on(fd, family, LOOPBACK));
    open_core();
    MakeDomainNameFromDNSNameString(&name, own);
    mDNS_SetupResourceRecord(&record, NULL, mDNSInterface_Any, A, 120, kDNSRecordTypeUnique,
                             AuthRecordAny, NULL, NULL);
    AssignDomainName(&record.namestorage, &name);
    memcpy(record.resrec.rdata->u.ipv4.b, (const uint8_t[]){198, 51, 100, 3}, 4);
    CHECK(mDNS_Register(&mDNSStorage, &record) == mStatus_NoError);
    run_for(1500); /* three probes, a quarter of a second apart, and the announcement */

    dns_begin(&reply, 0x1234, 0);
    dns_question(&reply, own, A);
    fill_group(&group, &size, family);
    CHECK(sendto(fd, reply.bytes, reply.size, 0, (struct sockaddr *)&group, size) ==
          (ssize_t)reply.size);
    CHECK(run_until(was_asked, &request, PATIENCE));
    CHECK(request.size > 12 && dns_get16(packet) == 0x1234 && dns_get16(packet + 6) >= 1);
    CHECK(dns_read_name(packet, (size_t)request.size, 12, found) != 0 && strcmp(found, own) == 0);
    CHECK(memmem(packet, (size_t)request.size, "\xc6\x33\x64\x03", 4) != NULL);
    CHECK(mDNS_Deregister(&mDNSStorage, &record) == mStatus_NoError);
    close_core();
    close(fd);
}

/* ---- interfaces ---- */

enum { NORMAL = SYSTEM_UP | SYSTEM_MULTICAST };

static const NetworkInterfaceInfo *interface_with(const char *address)
{
    mDNSAddr wanted = {.type =
                           strchr(address, ':') != NULL ? mDNSAddrType_IPv6 : mDNSAddrType_IPv4};

    inet_pton(wanted.type == mDNSAddrType_IPv6 ? AF_INET6 : AF_INET, address, wanted.ip.v6.b);
    for (const NetworkInterfaceInfo *one = mDNSStorage.HostInterfaces; one != NULL; one = one->next)
        if (mDNSSameAddress(&one->ip, &wanted))
            return one;
    return NULL;
}

static size_t interface_count(void)
{
    size_t count = 0;

    for (const NetworkInterfaceInfo *one = mDNSStorage.HostInterfaces; one != NULL; one = one->next)
        count++;
    return count;
}

static void tell_change(void)
{
    uint8_t message[20] = {20, 0, 5, 12};

    machine_route(message, sizeof(message));
}

static bool has_changed(void *context)
{
    return interface_with(context) != NULL;
}

static void interfaces(void)
{
    const NetworkInterfaceInfo *first, *second;
    int64_t begin;
    mDNSu32 index;

    machine_count = 0;
    machine_add(LOOPBACK, "lo0", NORMAL | SYSTEM_LOOPBACK, "127.0.0.1", 8);
    machine_add(7, "en0", NORMAL, "192.0.2.10", 24);
    machine_add(7, "en0", NORMAL, "192.0.2.11", 24);
    machine_add(7, "en0", NORMAL, "fe80::7", 64);
    machine_add(8, "en1", SYSTEM_MULTICAST, "192.0.2.20", 24); /* it is down */
    machine_add(9, "utun0", NORMAL | SYSTEM_POINT_TO_POINT, "198.51.100.9", 32);
    machine_add(7, "en0", NORMAL | SYSTEM_UNUSABLE, "fe80::8", 64);
    open_core();

    /* The loopback interface is left out, as there is another. */
    CHECK(interface_count() == 4);
    first = interface_with("192.0.2.10");
    second = interface_with("fe80::7");
    CHECK(first != NULL && second != NULL && interface_with("198.51.100.9") != NULL);
    CHECK(first != NULL && first->InterfaceID == (mDNSInterfaceID)7 &&
          strcmp(first->ifname, "en0") == 0 && first->mask.ip.v4.b[2] == 255 &&
          first->mask.ip.v4.b[3] == 0 && first->MAC.b[5] == 7);
    CHECK(!interface_with("198.51.100.9")->McastTxRx);
    index = mDNSPlatformInterfaceIndexfromInterfaceID(&mDNSStorage, (mDNSInterfaceID)7, mDNSfalse);
    CHECK(index == 7);
    CHECK(mDNSPlatformInterfaceIDfromInterfaceIndex(&mDNSStorage, 7) == (mDNSInterfaceID)7);
    CHECK(mDNSPlatformInterfaceIDfromInterfaceIndex(&mDNSStorage, 8) == mDNSInterface_Any);
    CHECK(mDNSPlatformInterfaceIDfromInterfaceIndex(&mDNSStorage, 0) == mDNSInterface_Any);
    CHECK(mDNSPlatformInterfaceIDfromInterfaceIndex(&mDNSStorage, LOOPBACK) ==
          mDNSInterface_LocalOnly);
    for (mDNSu32 none = kDNSServiceInterfaceIndexBLE; none <= kDNSServiceInterfaceIndexP2P; none++)
        CHECK(mDNSPlatformInterfaceIDfromInterfaceIndex(&mDNSStorage, none) == mDNSInterface_Any);
    index =
        mDNSPlatformInterfaceIndexfromInterfaceID(&mDNSStorage, mDNSInterface_LocalOnly, mDNSfalse);
    CHECK(index == kDNSServiceInterfaceIndexLocalOnly);
    CHECK(interface_index(mDNSInterface_LocalOnly) == 0);

    /* One address goes, one comes: the others stay the same records. */
    machine_list[2] = machine_list[--machine_count];
    machine_add(8, "en1", NORMAL, "192.0.2.21", 24);
    begin = system_running();
    tell_change();
    CHECK(run_until(has_changed, "192.0.2.21", PATIENCE));
    CHECK(system_running() - begin >= 100);
    CHECK(interface_count() == 4 && interface_with("192.0.2.11") == NULL);
    CHECK(interface_with("192.0.2.10") == first && interface_with("fe80::7") == second);

    /* Messages without an end do not put it off without an end. */
    machine_add(8, "en1", NORMAL, "192.0.2.22", 24);
    begin = system_running();
    while (interface_with("192.0.2.22") == NULL && system_running() - begin < PATIENCE) {
        tell_change();
        run_for(20);
    }
    CHECK(system_running() - begin >= 1000 && system_running() - begin < 3000);

    /* Messages of other things are no reason to look. */
    machine_add(8, "en1", NORMAL, "192.0.2.23", 24);
    machine_route((const uint8_t[]){8, 0, 5, 1, 0, 0, 0, 0}, 8);
    run_for(300);
    CHECK(interface_with("192.0.2.23") == NULL);

    /* An address that the kernel still checks is looked at again without a message. */
    machine_add(8, "en1", NORMAL | SYSTEM_TENTATIVE, "fe80::23", 64);
    tell_change();
    CHECK(run_until(has_changed, "192.0.2.23", PATIENCE));
    CHECK(interface_with("fe80::23") == NULL);
    machine_list[machine_count - 1].flags = NORMAL;
    CHECK(run_until(has_changed, "fe80::23", PATIENCE));

    /* When the list cannot be read, what is there stays until it can. */
    machine_list_fails = true;
    machine_add(8, "en1", NORMAL, "192.0.2.24", 24);
    tell_change();
    run_for(300);
    CHECK(interface_with("192.0.2.10") == first && interface_with("192.0.2.24") == NULL);
    machine_list_fails = false;
    CHECK(run_until(has_changed, "192.0.2.24", PATIENCE));

    /* All of them gone: then the loopback interface is used, with one address. */
    machine_count = 0;
    machine_add(LOOPBACK, "lo0", NORMAL | SYSTEM_LOOPBACK, "127.0.0.1", 8);
    machine_add(LOOPBACK, "lo0", NORMAL | SYSTEM_LOOPBACK, "127.0.0.2", 8);
    tell_change();
    CHECK(run_until(has_changed, "127.0.0.1", PATIENCE));
    CHECK(interface_count() == 1);
    CHECK(mDNSPlatformInterfaceIDfromInterfaceIndex(&mDNSStorage, LOOPBACK) ==
          (mDNSInterfaceID)LOOPBACK);
    close_core();
    CHECK(mDNSStorage.HostInterfaces == NULL);
    machine_loopback();
}

static bool is_named(void *context)
{
    const size_t size = strlen(context);

    return mDNSStorage.hostlabel.c[0] == size &&
           memcmp(mDNSStorage.hostlabel.c + 1, context, size) == 0;
}

/* The name of the machine in local: the one it was given, or what it is (ADR-1186). */
static void names(void)
{
    static const struct {
        const char *name, *model, *found;
    } rows[] = {{"desk.example.com", "Mac15,3", "desk"},
                {"", "Mac15,3", "Mac-020000000007"},
                {"localhost", "MacBookPro18,1", "MacBookPro-020000000007"},
                {"LOCALHOST.local", "", "Device-020000000007"},
                {"", NULL, "Device-020000000007"},
                {"", "7x", "Device-020000000007"}};

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        machine_name = rows[i].name;
        machine_model = rows[i].model;
        machine_count = 0;
        machine_add(7, "en0", NORMAL, "192.0.2.10", 24);
        open_core();
        CHECK(is_named((void *)(uintptr_t)rows[i].found));
        CHECK(mDNSStorage.nicelabel.c[0] == strlen(rows[i].found));
        CHECK(mDNSStorage.MulticastHostname.c[0] == strlen(rows[i].found));
        close_core();
    }

    /* The hardware address comes later, and then a real name. Another one stays away from
       what the core made of it when somebody else had it too. */
    machine_name = "";
    machine_model = "Mac15,3";
    machine_loopback();
    open_core();
    CHECK(is_named("Mac-000000000000"));
    machine_add(7, "en0", NORMAL, "192.0.2.10", 24);
    tell_change();
    CHECK(run_until(is_named, "Mac-020000000007", PATIENCE));
    machine_name = "desk";
    tell_change();
    CHECK(run_until(is_named, "desk", PATIENCE));
    MakeDomainLabelFromLiteralString(&mDNSStorage.hostlabel, "desk-2");
    tell_change();
    run_for(500);
    CHECK(is_named("desk-2"));
    close_core();
    machine_name = NULL;
    machine_loopback();
}

/* ---- the small calls ---- */

static void small(void)
{
    char text[64];
    mDNSu32 numbers[4];
    const mDNSs32 before = mDNSPlatformRawTime();

    mDNSPlatformStrLCopy(text, "abcdef", 4);
    CHECK(strcmp(text, "abc") == 0);
    mDNSPlatformStrLCopy(text, "ab", 4);
    CHECK(strcmp(text, "ab") == 0);
    strcpy(text, "x");
    mDNSPlatformStrLCopy(text, "ab", 0);
    CHECK(text[0] == 'x');
    usleep(20000);
    CHECK(mDNSPlatformRawTime() - before >= 20 && mDNSPlatformRawTime() - before < 5000);
    CHECK(mDNSPlatformOneSecond == 1000);
    CHECK(mDNSPlatformUTC() > 1700000000);
    for (int i = 0; i < 4; i++)
        numbers[i] = mDNSPlatformRandomNumber();
    CHECK(numbers[0] != numbers[1] || numbers[1] != numbers[2] || numbers[2] != numbers[3]);
    setenv("TZ", "UTC", 1);
    mDNSPlatformFormatTime(1767225600, (mDNSu8 *)text, sizeof(text));
    CHECK(strcmp(text, "2026-01-01 00:00:00") == 0);
    mDNSPlatformFormatTime(1767225600, (mDNSu8 *)text, 4);
    CHECK(text[0] == 0);
    getLocalTimestampNow(text, sizeof(text));
    CHECK(strlen(text) == strlen("2026-01-01 00:00:00+0000"));

    memset(machine_logged, 0, sizeof(machine_logged));
    mDNSPlatformWriteLogMsg("", "one", MDNS_LOG_FAULT);
    mDNSPlatformWriteLogMsg("", "two", MDNS_LOG_ERROR);
    mDNSPlatformWriteLogMsg("", "three", MDNS_LOG_WARNING);
    mDNSPlatformWriteLogMsg("", "four", MDNS_LOG_DEFAULT);
    mDNSPlatformWriteLogMsg("", "five", MDNS_LOG_INFO);
    mDNSPlatformWriteLogMsg("", "six", MDNS_LOG_DEBUG);
    CHECK(strcmp(machine_log, "six") == 0);
    CHECK(machine_logged[SYSTEM_ERROR] == 2 && machine_logged[SYSTEM_DEFAULT] == 2 &&
          machine_logged[SYSTEM_INFO] == 1 && machine_logged[SYSTEM_DEBUG] == 1);
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN); /* as the daemon does */
    mDNS_LoggingEnabled = 1;
    if (!loop_open())
        return 1;
    machine_loopback();
    small();
    sockets();
    udp(AF_INET);
    next_server();
    bound();
    tcp(AF_INET, false);
    tcp(AF_INET, true);
    nothing_yet();
    refused();
    multicast(AF_INET);
    if (machine_has_v6()) {
        udp(AF_INET6);
        tcp(AF_INET6, false);
        multicast(AF_INET6);
    }
    else
        printf("network: this host has no IPv6, whose sockets were not tested\n");
    interfaces();
    names();
    loop_close();
    return finish("network");
}
