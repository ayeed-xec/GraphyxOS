/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#define __APPLE_USE_RFC_3542 1 /* IPV6_RECVPKTINFO, before netinet6/in6.h */

#include "system.h"

#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <launch.h>
#include <libgen.h>
#include <limits.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <net/route.h>
#include <netinet/in.h>
#include <netinet6/in6_var.h>
#include <os/log.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/ioctl.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

enum { NS_IN_MS = 1000000, EVENTS = 64 };

/* ---- time ---- */

int64_t system_running(void)
{
    return (int64_t)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / NS_IN_MS);
}

int64_t system_elapsed(void)
{
    return (int64_t)(clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW) / NS_IN_MS);
}

/* ---- events ---- */

int system_events(void)
{
    return kqueue();
}

bool system_watch(int queue, int fd, unsigned before, unsigned after, void *object)
{
    static const struct {
        unsigned what;
        int16_t filter;
    } kinds[] = {{SYSTEM_READ, EVFILT_READ}, {SYSTEM_WRITE, EVFILT_WRITE}};
    struct kevent changes[2];
    int count = 0;

    for (int i = 0; i < 2; i++)
        if (((before ^ after) & kinds[i].what) != 0) {
            EV_SET(&changes[count], (uintptr_t)fd, kinds[i].filter,
                   (after & kinds[i].what) != 0 ? EV_ADD : EV_DELETE, 0, 0, object);
            count++;
        }
    return count == 0 || kevent(queue, changes, count, NULL, 0, NULL) == 0;
}

bool system_watch_signal(int queue, int number)
{
    struct kevent change;

    /* The filter tells of it also when the signal itself is ignored. */
    if (signal(number, SIG_IGN) == SIG_ERR)
        return false;
    EV_SET(&change, (uintptr_t)number, EVFILT_SIGNAL, EV_ADD, 0, 0, NULL);
    return kevent(queue, &change, 1, NULL, 0, NULL) == 0;
}

size_t system_wait(int queue, struct system_event *events, size_t room, int64_t ms)
{
    struct kevent found[EVENTS];
    const struct timespec limit = {.tv_sec = ms / 1000, .tv_nsec = ms % 1000 * NS_IN_MS};
    const int count =
        kevent(queue, NULL, 0, found, room < EVENTS ? (int)room : EVENTS, ms < 0 ? NULL : &limit);

    for (int i = 0; i < count; i++)
        events[i] = (struct system_event){
            .object = found[i].udata,
            .signal = found[i].filter == EVFILT_SIGNAL ? (int)found[i].ident : 0};
    return count > 0 ? (size_t)count : 0;
}

/* ---- interfaces ---- */

/* A mask may be shorter than an address; what it does not have is zeros. */
static void copy_address(uint8_t to[16], const struct sockaddr *from, int family)
{
    const size_t place = family == AF_INET6 ? offsetof(struct sockaddr_in6, sin6_addr)
                                            : offsetof(struct sockaddr_in, sin_addr);
    const size_t size = family == AF_INET6 ? 16 : 4;

    if (from == NULL || from->sa_len <= place)
        return;
    memcpy(to, (const uint8_t *)from + place,
           from->sa_len - place < size ? from->sa_len - place : size);
}

static unsigned address_flags(int fd, const struct ifaddrs *from)
{
    struct in6_ifreq request;

    memset(&request, 0, sizeof(request));
    strlcpy(request.ifr_name, from->ifa_name, sizeof(request.ifr_name));
    memcpy(&request.ifr_addr, from->ifa_addr, sizeof(request.ifr_addr));
    if (fd < 0 || ioctl(fd, SIOCGIFAFLAG_IN6, &request) != 0)
        return SYSTEM_TENTATIVE; /* it may be gone: the list is read again */
    if ((request.ifr_ifru.ifru_flags6 & IN6_IFF_TENTATIVE) != 0)
        return SYSTEM_TENTATIVE;
    return (request.ifr_ifru.ifru_flags6 & (IN6_IFF_DUPLICATED | IN6_IFF_DETACHED)) != 0
               ? SYSTEM_UNUSABLE
               : 0;
}

static void copy_interface(struct system_address *to, const struct ifaddrs *from, int fd)
{
    const unsigned up = IFF_UP | IFF_RUNNING;

    memset(to, 0, sizeof(*to)); /* they are compared as bytes */
    to->family = from->ifa_addr->sa_family;
    to->index = if_nametoindex(from->ifa_name);
    strlcpy(to->name, from->ifa_name, sizeof(to->name));
    copy_address(to->address, from->ifa_addr, to->family);
    copy_address(to->mask, from->ifa_netmask, to->family);
    to->flags = ((from->ifa_flags & up) == up ? SYSTEM_UP : 0u) |
                ((from->ifa_flags & IFF_MULTICAST) != 0 ? SYSTEM_MULTICAST : 0u) |
                ((from->ifa_flags & IFF_LOOPBACK) != 0 ? SYSTEM_LOOPBACK : 0u) |
                ((from->ifa_flags & IFF_POINTOPOINT) != 0 ? SYSTEM_POINT_TO_POINT : 0u);
    if (to->family != AF_INET6)
        return;
    to->flags |= address_flags(fd, from);
    /* The kernel keeps the interface inside of such an address. */
    if (IN6_IS_ADDR_LINKLOCAL((const struct in6_addr *)(const void *)to->address))
        to->address[2] = to->address[3] = 0;
}

bool system_addresses(struct system_address **list, size_t *count)
{
    struct ifaddrs *all;
    size_t room = 0;
    int fd;

    if (getifaddrs(&all) != 0)
        return false;
    for (const struct ifaddrs *one = all; one != NULL; one = one->ifa_next)
        room++;
    *count = 0;
    *list = calloc(room + 1, sizeof(**list));
    if (*list == NULL) {
        freeifaddrs(all);
        return false;
    }
    fd = socket(AF_INET6, SOCK_DGRAM, 0);
    for (const struct ifaddrs *one = all; one != NULL; one = one->ifa_next)
        if (one->ifa_addr != NULL &&
            (one->ifa_addr->sa_family == AF_INET || one->ifa_addr->sa_family == AF_INET6))
            copy_interface(&(*list)[(*count)++], one, fd);
    if (fd >= 0)
        close(fd);
    for (const struct ifaddrs *one = all; one != NULL; one = one->ifa_next) {
        const struct sockaddr_dl *link = (const struct sockaddr_dl *)(const void *)one->ifa_addr;

        if (link == NULL || link->sdl_family != AF_LINK || link->sdl_alen != 6)
            continue;
        for (size_t i = 0; i < *count; i++)
            if ((*list)[i].index == link->sdl_index)
                memcpy((*list)[i].hardware, LLADDR(link), 6);
    }
    freeifaddrs(all);
    return true;
}

int system_routes(void)
{
    const int fd = socket(PF_ROUTE, SOCK_RAW, 0);

    if (fd >= 0 && (fcntl(fd, F_SETFL, O_NONBLOCK) != 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) != 0)) {
        close(fd);
        return -1;
    }
    return fd;
}

/* ---- a file ---- */

/* The file and its folder, each in a queue of its own that the loop can wait for. */
static int file = -1, folder = -1;

static bool watch_path(int queue, int *fd, const char *path, unsigned events)
{
    struct kevent change;

    if (*fd >= 0)
        close(*fd); /* which ends the watch on it */
    *fd = open(path, O_EVTONLY | O_CLOEXEC);
    if (*fd < 0)
        return false;
    EV_SET(&change, (uintptr_t)*fd, EVFILT_VNODE, EV_ADD | EV_CLEAR, events, 0, NULL);
    return kevent(queue, &change, 1, NULL, 0, NULL) == 0;
}

static void watch_file(int queue, const char *path)
{
    watch_path(queue, &file, path,
               NOTE_WRITE | NOTE_EXTEND | NOTE_ATTRIB | NOTE_DELETE | NOTE_RENAME | NOTE_REVOKE);
}

int system_file(const char *path)
{
    const int queue = kqueue();
    char name[PATH_MAX];

    if (queue < 0)
        return -1;
    /* An entry that comes or goes is a write to the folder. */
    if (dirname_r(path, name) == NULL || !watch_path(queue, &folder, name, NOTE_WRITE)) {
        close(queue);
        return -1;
    }
    watch_file(queue, path);
    return queue;
}

void system_file_again(int queue, const char *path)
{
    const struct timespec now = {0, 0};
    struct kevent events[4];

    while (kevent(queue, NULL, 0, events, 4, &now) > 0)
        ;
    watch_file(queue, path);
}

/* ---- packets ---- */

static bool set_number(int fd, int level, int option, int number)
{
    return setsockopt(fd, level, option, &number, sizeof(number)) == 0;
}

bool system_want_destination(int fd, int family)
{
    return family == AF_INET6 ? set_number(fd, IPPROTO_IPV6, IPV6_RECVPKTINFO, 1)
                              : set_number(fd, IPPROTO_IP, IP_RECVPKTINFO, 1);
}

bool system_destination(const struct msghdr *message, uint8_t address[16], uint32_t *index)
{
    for (const struct cmsghdr *part = CMSG_FIRSTHDR(message); part != NULL;
         part = CMSG_NXTHDR(message, part)) {
        if (part->cmsg_level == IPPROTO_IP && part->cmsg_type == IP_PKTINFO) {
            struct in_pktinfo info;

            memcpy(&info, CMSG_DATA(part), sizeof(info));
            memcpy(address, &info.ipi_addr, 4);
            *index = info.ipi_ifindex;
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

static void put_control(struct msghdr *message, void *control, int level, int type,
                        const void *info, size_t size)
{
    struct cmsghdr *part;

    message->msg_control = control;
    message->msg_controllen = (socklen_t)CMSG_SPACE(size);
    part = CMSG_FIRSTHDR(message);
    part->cmsg_level = level;
    part->cmsg_type = type;
    part->cmsg_len = (socklen_t)CMSG_LEN(size);
    memcpy(CMSG_DATA(part), info, size);
}

void system_send_on(struct msghdr *message, void *control, int family, uint32_t index)
{
    const struct in6_pktinfo info6 = {.ipi6_ifindex = index};
    const struct in_pktinfo info = {.ipi_ifindex = index};

    if (family == AF_INET6)
        put_control(message, control, IPPROTO_IPV6, IPV6_PKTINFO, &info6, sizeof(info6));
    else
        put_control(message, control, IPPROTO_IP, IP_PKTINFO, &info, sizeof(info));
}

bool system_bind_interface(int fd, int family, uint32_t index)
{
    return family == AF_INET6 ? set_number(fd, IPPROTO_IPV6, IPV6_BOUND_IF, (int)index)
                              : set_number(fd, IPPROTO_IP, IP_BOUND_IF, (int)index);
}

/* By the number of the interface, which IP_ADD_MEMBERSHIP has no room for. */
static bool membership(int fd, int family, const uint8_t group[16], uint32_t index, int option)
{
    struct group_req request;

    memset(&request, 0, sizeof(request));
    request.gr_interface = index;
    request.gr_group.ss_family = (sa_family_t)family;
    if (family == AF_INET6) {
        struct sockaddr_in6 *to = (struct sockaddr_in6 *)&request.gr_group;

        to->sin6_len = sizeof(*to);
        memcpy(&to->sin6_addr, group, 16);
        return setsockopt(fd, IPPROTO_IPV6, option, &request, sizeof(request)) == 0;
    }
    struct sockaddr_in *to = (struct sockaddr_in *)&request.gr_group;

    to->sin_len = sizeof(*to);
    memcpy(&to->sin_addr, group, 4);
    return setsockopt(fd, IPPROTO_IP, option, &request, sizeof(request)) == 0;
}

bool system_join(int fd, int family, const uint8_t group[16], uint32_t index)
{
    return membership(fd, family, group, index, MCAST_JOIN_GROUP);
}

bool system_leave(int fd, int family, const uint8_t group[16], uint32_t index)
{
    return membership(fd, family, group, index, MCAST_LEAVE_GROUP);
}

bool system_multicast_on(int fd, int family, uint32_t index)
{
    return family == AF_INET6 ? set_number(fd, IPPROTO_IPV6, IPV6_MULTICAST_IF, (int)index)
                              : set_number(fd, IPPROTO_IP, IP_MULTICAST_IFINDEX, (int)index);
}

/* ---- what surrounds the program ---- */

const int system_state_signal = SIGINFO;

const char *system_hosts(void)
{
    return "/etc/hosts";
}

bool system_listeners(int **sockets, size_t *count)
{
    return launch_activate_socket("Listeners", sockets, count) == 0;
}

/*
 * Nothing in the system publishes DNS settings yet (pull request 111). Step 5 of
 * Docs/spec/name-lookup.md connects these four to dnsinfo.h.
 */
int system_settings(void)
{
    return -1;
}

dns_config_t *system_settings_read(int fd)
{
    (void)fd;
    return NULL;
}

void system_settings_used(dns_config_t *config)
{
    (void)config;
}

void system_settings_free(dns_config_t *config)
{
    (void)config;
}

/* ---- the rest ---- */

bool system_name(char *name, size_t room)
{
    if (gethostname(name, room) != 0)
        return false;
    name[room - 1] = 0;
    return true;
}

bool system_model(char *model, size_t room)
{
    return sysctlbyname("hw.model", model, &room, NULL, 0) == 0 && room > 0;
}

bool system_peer(int fd, uid_t *user)
{
    gid_t group;

    return getpeereid(fd, user, &group) == 0;
}

void system_log(enum system_level level, const char *text)
{
    static os_log_t log;
    static const os_log_type_t types[] = {
        [SYSTEM_ERROR] = OS_LOG_TYPE_ERROR,
        [SYSTEM_DEFAULT] = OS_LOG_TYPE_DEFAULT,
        [SYSTEM_INFO] = OS_LOG_TYPE_INFO,
        [SYSTEM_DEBUG] = OS_LOG_TYPE_DEBUG,
    };

    if (log == NULL)
        log = os_log_create("com.apple.mDNSResponder", "Default");
    os_log_with_type(log, types[level], "%{private}s", text);
}
