/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The addresses of this machine, as the core knows them. A change is told by the routing
 * socket; then the list is read again and only what differs reaches the core (ADR-1187).
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "dns_sd.h"
#include "loop.h"
#include "platform.h"
#include "system.h"
#include "uDNS.h"

struct interface {
    struct interface *next;
    struct system_address from;
    bool found;
    NetworkInterfaceInfo core;
};

enum {
    SETTLE = 100,       /* milliseconds after the last message */
    SETTLE_MOST = 1000, /* and after the first one */
    TENTATIVE = 1000    /* until an address that the kernel still checks is looked at again */
};

/* route(4): each message starts with its size, a version and a type. */
enum {
    ROUTE_HEADER = 4,
    ROUTE_VERSION = 5,
    ROUTE_NEW_ADDRESS = 12,
    ROUTE_OLD_ADDRESS,
    ROUTE_INTERFACE
};
enum { ROUTE_INTERFACE_2 = 18 };

static struct interface *interfaces;
static uint32_t loopback; /* the interface that only this machine sees, unless it is in use */
static int routes = -1;
static struct watch *routes_watch;
static struct timer look;
static int64_t first_change; /* of those that were not looked at yet, or 0 */

/* ---- numbers and names ---- */

mDNSInterfaceID interface_id(uint32_t index)
{
    return (mDNSInterfaceID)(uintptr_t)index;
}

uint32_t interface_index(mDNSInterfaceID id)
{
    if (id == mDNSInterface_LocalOnly || id == mDNSInterface_P2P || id == mDNSInterface_BLE)
        return 0;
    return (uint32_t)(uintptr_t)id;
}

static const struct interface *known(uint32_t index)
{
    const struct interface *one = interfaces;

    while (one != NULL && one->from.index != index)
        one = one->next;
    return one;
}

mDNSInterfaceID mDNSPlatformInterfaceIDfromInterfaceIndex(mDNS *m, mDNSu32 index)
{
    (void)m;
    if (index == kDNSServiceInterfaceIndexLocalOnly)
        return mDNSInterface_LocalOnly;
    /* There is neither a peer-to-peer nor a Bluetooth interface: a request for one is refused. */
    if (known(index) != NULL)
        return interface_id(index);
    return index != 0 && index == loopback ? mDNSInterface_LocalOnly : mDNSInterface_Any;
}

mDNSu32 mDNSPlatformInterfaceIndexfromInterfaceID(mDNS *m, mDNSInterfaceID id, mDNSBool quiet)
{
    (void)m, (void)quiet;
    if (id == mDNSInterface_LocalOnly)
        return kDNSServiceInterfaceIndexLocalOnly;
    if (id == mDNSInterface_P2P)
        return kDNSServiceInterfaceIndexP2P;
    if (id == mDNSInterface_BLE)
        return kDNSServiceInterfaceIndexBLE;
    return interface_index(id);
}

/* ---- the list ---- */

static mDNSAddr_Type type_of(const struct system_address *address)
{
    return address->family == AF_INET6 ? mDNSAddrType_IPv6 : mDNSAddrType_IPv4;
}

static bool usable(const struct system_address *address)
{
    return (address->flags & (SYSTEM_UP | SYSTEM_UNUSABLE | SYSTEM_TENTATIVE)) == SYSTEM_UP;
}

static bool can_multicast(const struct system_address *address)
{
    return (address->flags & (SYSTEM_MULTICAST | SYSTEM_POINT_TO_POINT)) == SYSTEM_MULTICAST;
}

/* The loopback interface is for a machine that has no other, and then with one address. */
static bool wanted(const struct system_address *list, size_t count, size_t which)
{
    if (!usable(&list[which]))
        return false;
    if ((list[which].flags & SYSTEM_LOOPBACK) == 0)
        return true;
    for (size_t i = 0; i < count; i++)
        if (list[i].family == list[which].family && usable(&list[i]) &&
            ((list[i].flags & SYSTEM_LOOPBACK) != 0 ? i < which : can_multicast(&list[i])))
            return false;
    return true;
}

static void add(mDNS *m, const struct system_address *from)
{
    struct interface *one = calloc(1, sizeof(*one)), **place = &interfaces;
    NetworkInterfaceInfo *core;
    bool first = true;

    if (one == NULL)
        return; /* the next change tries again */
    for (; *place != NULL; place = &(*place)->next)
        if ((*place)->from.index == from->index && (*place)->from.family == from->family &&
            (*place)->core.McastTxRx)
            first = false;
    one->from = *from;
    one->found = true;
    core = &one->core;
    core->InterfaceID = interface_id(from->index);
    core->ip.type = core->mask.type = type_of(from);
    memcpy(&core->ip.ip, from->address, sizeof(from->address));
    memcpy(&core->mask.ip, from->mask, sizeof(from->mask));
    memcpy(core->MAC.b, from->hardware, sizeof(core->MAC.b));
    memcpy(core->ifname, from->name, sizeof(from->name));
    core->Advertise = m->AdvertiseLocalAddresses;
    core->McastTxRx = can_multicast(from) && (!first || udp_join(core->ip.type, from->index));
    core->Loopback = (from->flags & SYSTEM_LOOPBACK) != 0;
    core->SupportsUnicastMDNSResponse = mDNStrue;
    *place = one;
    mDNS_RegisterInterface(m, core, NormalActivation);
}

static void drop(mDNS *m, struct interface **place)
{
    struct interface *one = *place;
    bool last = one->core.McastTxRx;

    *place = one->next;
    mDNS_DeregisterInterface(m, &one->core, NormalActivation);
    for (const struct interface *other = interfaces; other != NULL; other = other->next)
        if (other->from.index == one->from.index && other->from.family == one->from.family &&
            other->core.McastTxRx)
            last = false;
    if (last)
        udp_leave(one->core.ip.type, one->from.index);
    free(one);
}

static bool find(const struct system_address *address)
{
    for (struct interface *one = interfaces; one != NULL; one = one->next)
        if (!one->found && memcmp(&one->from, address, sizeof(*address)) == 0) {
            one->found = true;
            return true;
        }
    return false;
}

static void look_again(void *context)
{
    mDNS *m = context;
    struct system_address *list;
    struct interface **place = &interfaces;
    size_t count, added = 0;
    bool changed = false, tentative = false;

    first_change = 0;
    if (!system_addresses(&list, &count)) {
        timer_set(&look, system_running() + TENTATIVE);
        return;
    }
    name_machine(m, list, count);
    for (struct interface *one = interfaces; one != NULL; one = one->next)
        one->found = false;
    /* Keep what is the same, and move what is new to the front. */
    for (size_t i = 0; i < count; i++)
        tentative |=
            (list[i].flags & (SYSTEM_UP | SYSTEM_TENTATIVE)) == (SYSTEM_UP | SYSTEM_TENTATIVE);
    loopback = 0;
    for (size_t i = 0; i < count; i++)
        if ((list[i].flags & SYSTEM_LOOPBACK) != 0)
            loopback = list[i].index;
    for (size_t i = 0; i < count; i++)
        list[i].flags |= wanted(list, count, i) ? 0 : (unsigned)SYSTEM_UNUSABLE;
    for (size_t i = 0; i < count; i++)
        if (usable(&list[i]) && !find(&list[i]))
            list[added++] = list[i];
    /* First what is gone, so that an address that moved is not there twice. */
    while (*place != NULL)
        if ((*place)->found)
            place = &(*place)->next;
        else {
            drop(m, place);
            changed = true;
        }
    for (size_t i = 0; i < added; i++)
        add(m, &list[i]);
    free(list);
    if (tentative)
        timer_set(&look, system_running() + TENTATIVE);
    if ((changed || added > 0) && m->MainCallback != NULL &&
        m->mDNSPlatformStatus == mStatus_NoError) {
        uDNS_SetupDNSConfig(m);
        mDNS_ConfigChanged(m);
    }
}

/* ---- changes ---- */

bool routes_changed(const uint8_t *bytes, size_t size)
{
    while (size > 0) {
        uint16_t part;

        /* Looking once too often does no harm. */
        if (size < ROUTE_HEADER)
            return true;
        memcpy(&part, bytes, sizeof(part));
        if (part < ROUTE_HEADER || part > size || bytes[2] != ROUTE_VERSION)
            return true;
        switch (bytes[3]) {
        case ROUTE_NEW_ADDRESS:
        case ROUTE_OLD_ADDRESS:
        case ROUTE_INTERFACE:
        case ROUTE_INTERFACE_2:
            return true;
        }
        bytes += part;
        size -= part;
    }
    return false;
}

static void routes_ready(int fd, void *context)
{
    uint8_t bytes[2048];
    const ssize_t size = recv(fd, bytes, sizeof(bytes), 0);
    const int64_t now = system_running();
    int64_t at = now + SETTLE;

    (void)context;
    if (size < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
        return;
    /* An error is that of messages which were lost. */
    if (size >= 0 && !routes_changed(bytes, (size_t)size))
        return;
    if (first_change == 0)
        first_change = now;
    if (at > first_change + SETTLE_MOST)
        at = first_change + SETTLE_MOST;
    timer_set(&look, at);
}

bool interfaces_open(mDNS *m)
{
    look = (struct timer){.due = look_again, .context = m};
    routes = system_routes();
    if (routes < 0)
        return false;
    routes_watch = loop_watch(routes, SYSTEM_READ, routes_ready, NULL);
    if (routes_watch == NULL) {
        close(routes);
        return false;
    }
    look_again(m);
    return true;
}

void interfaces_close(mDNS *m)
{
    timer_clear(&look);
    loop_forget(routes_watch);
    close(routes);
    while (interfaces != NULL)
        drop(m, &interfaces);
}
