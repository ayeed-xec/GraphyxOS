/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/inotify.h>
#include <sys/signalfd.h>
#include <time.h>
#include <unistd.h>

#include "machine.h"

struct system_address machine_list[MACHINE_ADDRESSES];
size_t machine_count;
bool machine_list_fails, machine_no_peer;
uid_t machine_user = (uid_t)-1;
unsigned long machine_logged[4];
char machine_log[1024];
static int route_ends[2] = {-1, -1};
static int signal_fd = -1;
static sigset_t signal_set;

/* ---- time ---- */

static int64_t clock_ms(clockid_t clock)
{
    struct timespec now;

    clock_gettime(clock, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

int64_t system_running(void)
{
    return clock_ms(CLOCK_MONOTONIC);
}

int64_t system_elapsed(void)
{
    return clock_ms(CLOCK_BOOTTIME);
}

/* ---- events ---- */

int system_events(void)
{
    sigemptyset(&signal_set);
    signal_fd = -1;
    return epoll_create1(EPOLL_CLOEXEC);
}

bool system_watch(int queue, int fd, unsigned before, unsigned after, void *object)
{
    struct epoll_event event = {.data.ptr = object};
    int change = before == 0 ? EPOLL_CTL_ADD : EPOLL_CTL_MOD;

    if (before == after)
        return true;
    if (after == 0)
        change = EPOLL_CTL_DEL;
    event.events =
        ((after & SYSTEM_READ) != 0 ? EPOLLIN : 0u) | ((after & SYSTEM_WRITE) != 0 ? EPOLLOUT : 0u);
    return epoll_ctl(queue, change, fd, &event) == 0;
}

bool system_watch_signal(int queue, int signal)
{
    struct epoll_event event = {.events = EPOLLIN};
    const bool first = signal_fd < 0;

    sigaddset(&signal_set, signal);
    sigprocmask(SIG_BLOCK, &signal_set, NULL);
    signal_fd = signalfd(signal_fd, &signal_set, SFD_NONBLOCK | SFD_CLOEXEC);
    return signal_fd >= 0 && (!first || epoll_ctl(queue, EPOLL_CTL_ADD, signal_fd, &event) == 0);
}

size_t system_wait(int queue, struct system_event *events, size_t room, int64_t ms)
{
    struct epoll_event found[64];
    size_t given = 0;
    int count = epoll_wait(queue, found, room < 64 ? (int)room : 64, ms < 0 ? -1 : (int)ms);

    for (int i = 0; i < count; i++) {
        struct signalfd_siginfo info;

        events[given] = (struct system_event){.object = found[i].data.ptr};
        if (found[i].data.ptr == NULL) {
            if (read(signal_fd, &info, sizeof(info)) != sizeof(info))
                continue;
            events[given].signal = (int)info.ssi_signo;
        }
        given++;
    }
    return given;
}

/* ---- interfaces ---- */

void machine_add(uint32_t index, const char *name, unsigned flags, const char *address,
                 unsigned mask_bits)
{
    struct system_address *one = &machine_list[machine_count++];

    memset(one, 0, sizeof(*one));
    one->index = index;
    one->flags = flags;
    one->family = strchr(address, ':') != NULL ? AF_INET6 : AF_INET;
    if (machine_count > MACHINE_ADDRESSES || inet_pton(one->family, address, one->address) != 1)
        abort();
    for (unsigned bit = 0; bit < mask_bits; bit++)
        one->mask[bit / 8] |= (uint8_t)(0x80 >> (bit % 8));
    if ((flags & SYSTEM_LOOPBACK) == 0) {
        one->hardware[0] = 2;
        one->hardware[5] = (uint8_t)index;
    }
    snprintf(one->name, sizeof(one->name), "%s", name);
}

bool machine_has_v6(void)
{
    struct sockaddr_in6 address = {.sin6_family = AF_INET6, .sin6_addr = IN6ADDR_LOOPBACK_INIT};
    int fd = socket(AF_INET6, SOCK_DGRAM, 0);
    bool good = fd >= 0 && bind(fd, (struct sockaddr *)&address, sizeof(address)) == 0;

    if (fd >= 0)
        close(fd);
    return good;
}

void machine_loopback(void)
{
    const unsigned flags = SYSTEM_UP | SYSTEM_MULTICAST | SYSTEM_LOOPBACK;

    machine_count = 0;
    machine_add(LOOPBACK, "lo", flags, "127.0.0.1", 8);
    if (machine_has_v6())
        machine_add(LOOPBACK, "lo", flags, "::1", 128);
}

bool system_addresses(struct system_address **list, size_t *count)
{
    if (machine_list_fails)
        return false;
    *list = malloc(sizeof(machine_list));
    if (*list == NULL)
        return false;
    memcpy(*list, machine_list, sizeof(machine_list));
    *count = machine_count;
    return true;
}

int system_routes(void)
{
    if (route_ends[1] >= 0)
        close(route_ends[1]);
    return socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, route_ends) == 0
               ? route_ends[0]
               : -1;
}

void machine_route(const void *bytes, size_t size)
{
    if (send(route_ends[1], bytes, size, 0) != (ssize_t)size)
        abort();
}

/* ---- a file ---- */

int system_file(const char *path)
{
    char folder[4096];
    const char *slash = strrchr(path, '/');
    const int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);

    if (slash == NULL || (size_t)(slash - path) >= sizeof(folder))
        abort();
    memcpy(folder, path, (size_t)(slash - path));
    folder[slash - path] = 0;
    if (fd >= 0 && inotify_add_watch(fd, folder,
                                     IN_MODIFY | IN_ATTRIB | IN_CREATE | IN_DELETE | IN_MOVE) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

void system_file_again(int fd, const char *path)
{
    char events[4096];

    (void)path; /* the folder is watched, so a new file with the name is too */
    while (read(fd, events, sizeof(events)) > 0)
        ;
}

/* ---- packets ---- */

bool system_want_destination(int fd, int family)
{
    const int on = 1, off = 0;
    int shared = 0;
    socklen_t size = sizeof(shared);

    /* Linux shares a port between two users only with this option beside the other one. */
    getsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &shared, &size);
    if (shared != 0 && setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) != 0)
        return false;
    if (family == AF_INET6)
        return setsockopt(fd, IPPROTO_IPV6, IPV6_RECVPKTINFO, &on, sizeof(on)) == 0;
    /* Linux would bring the packets of groups that other programs joined. */
    return setsockopt(fd, IPPROTO_IP, IP_PKTINFO, &on, sizeof(on)) == 0 &&
           setsockopt(fd, IPPROTO_IP, IP_MULTICAST_ALL, &off, sizeof(off)) == 0;
}

bool system_destination(const struct msghdr *message, uint8_t address[16], uint32_t *index)
{
    struct msghdr *from = (struct msghdr *)(uintptr_t)message;

    for (struct cmsghdr *part = CMSG_FIRSTHDR(from); part != NULL; part = CMSG_NXTHDR(from, part)) {
        if (part->cmsg_level == IPPROTO_IP && part->cmsg_type == IP_PKTINFO) {
            struct in_pktinfo info;

            memcpy(&info, CMSG_DATA(part), sizeof(info));
            memcpy(address, &info.ipi_addr, 4);
            *index = (uint32_t)info.ipi_ifindex;
            return true;
        }
        if (part->cmsg_level == IPPROTO_IPV6 && part->cmsg_type == IPV6_PKTINFO) {
            struct in6_pktinfo info;

            memcpy(&info, CMSG_DATA(part), sizeof(info));
            memcpy(address, &info.ipi6_addr, 16);
            *index = info.ipi6_ifindex;
            return true;
        }
    }
    return false;
}

void system_send_on(struct msghdr *message, void *control, int family, uint32_t index)
{
    struct cmsghdr *part;

    message->msg_control = control;
    message->msg_controllen = SYSTEM_CONTROL;
    part = CMSG_FIRSTHDR(message);
    if (family == AF_INET6) {
        const struct in6_pktinfo info = {.ipi6_ifindex = index};

        part->cmsg_level = IPPROTO_IPV6;
        part->cmsg_type = IPV6_PKTINFO;
        part->cmsg_len = CMSG_LEN(sizeof(info));
        memcpy(CMSG_DATA(part), &info, sizeof(info));
        message->msg_controllen = CMSG_SPACE(sizeof(info));
    }
    else {
        const struct in_pktinfo info = {.ipi_ifindex = (int)index};

        part->cmsg_level = IPPROTO_IP;
        part->cmsg_type = IP_PKTINFO;
        part->cmsg_len = CMSG_LEN(sizeof(info));
        memcpy(CMSG_DATA(part), &info, sizeof(info));
        message->msg_controllen = CMSG_SPACE(sizeof(info));
    }
}

bool system_bind_interface(int fd, int family, uint32_t index)
{
    char name[IF_NAMESIZE];

    (void)family;
    return if_indextoname(index, name) != NULL &&
           setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, name, (socklen_t)strlen(name)) == 0;
}

static bool membership(int fd, int family, const uint8_t group[16], uint32_t index, bool join)
{
    if (family == AF_INET6) {
        struct ipv6_mreq request = {.ipv6mr_interface = index};

        memcpy(&request.ipv6mr_multiaddr, group, 16);
        return setsockopt(fd, IPPROTO_IPV6, join ? IPV6_JOIN_GROUP : IPV6_LEAVE_GROUP, &request,
                          sizeof(request)) == 0;
    }
    struct ip_mreqn request = {.imr_ifindex = (int)index};

    memcpy(&request.imr_multiaddr, group, 4);
    return setsockopt(fd, IPPROTO_IP, join ? IP_ADD_MEMBERSHIP : IP_DROP_MEMBERSHIP, &request,
                      sizeof(request)) == 0;
}

bool system_join(int fd, int family, const uint8_t group[16], uint32_t index)
{
    return membership(fd, family, group, index, true);
}

bool system_leave(int fd, int family, const uint8_t group[16], uint32_t index)
{
    return membership(fd, family, group, index, false);
}

bool system_multicast_on(int fd, int family, uint32_t index)
{
    const int number = (int)index;
    const struct ip_mreqn request = {.imr_ifindex = (int)index};

    if (family == AF_INET6)
        return setsockopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_IF, &number, sizeof(number)) == 0;
    return setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &request, sizeof(request)) == 0;
}

/* ---- the rest ---- */

const char *machine_name, *machine_model = "Mac15,3";

bool system_name(char *name, size_t room)
{
    if (machine_name == NULL)
        return gethostname(name, room) == 0;
    return snprintf(name, room, "%s", machine_name) < (int)room;
}

bool system_model(char *model, size_t room)
{
    return machine_model != NULL && snprintf(model, room, "%s", machine_model) < (int)room;
}

bool system_peer(int fd, uid_t *user)
{
    struct ucred who;
    socklen_t size = sizeof(who);

    if (machine_no_peer)
        return false;
    *user = machine_user;
    if (machine_user != (uid_t)-1)
        return true;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &who, &size) != 0)
        return false;
    *user = who.uid;
    return true;
}

void system_log(enum system_level level, const char *text)
{
    machine_logged[level]++;
    snprintf(machine_log, sizeof(machine_log), "%s", text);
    if (getenv("MACHINE_LOG") != NULL)
        fprintf(stderr, "%d %s\n", (int)level, text);
}
