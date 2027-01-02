/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The decision of SCNetworkReachability, without the kernel: what the routing table says about
 * a destination goes in, the flags of SCNetworkReachability.h come out (Docs/spec/
 * system-configuration.md, ADR-1148). The caller asks the routing socket and fills the input; a
 * host test fills it by hand.
 */

#ifndef REACHABILITY_CORE_H
#define REACHABILITY_CORE_H

#include <stdint.h>

/* What the route to the destination is. */
enum {
    REACH_ROUTE_UP = 1u << 0,      /* the route is usable */
    REACH_ROUTE_GATEWAY = 1u << 1, /* packets go to a router first */
    REACH_ROUTE_LOCAL = 1u << 2,   /* the route is for an address of this machine */
};

/* What the route's interface is. */
enum {
    REACH_INTERFACE_UP = 1u << 0,
    REACH_INTERFACE_POINT_TO_POINT = 1u << 1,
};

struct reach_route {
    int found;                /* 0: the table has no route to the destination */
    uint32_t route_flags;     /* REACH_ROUTE_* */
    uint32_t interface_flags; /* REACH_INTERFACE_* */
    int destination_is_local; /* the destination is an address of an interface here */
};

/* The values of SCNetworkReachabilityFlags that this decision gives. */
enum {
    REACH_FLAG_TRANSIENT_CONNECTION = 1u << 0,
    REACH_FLAG_REACHABLE = 1u << 1,
    REACH_FLAG_IS_LOCAL_ADDRESS = 1u << 16,
    REACH_FLAG_IS_DIRECT = 1u << 17,
};

/* The flags for one destination. route may not be NULL. */
__attribute__((visibility("hidden"))) uint32_t reach_flags(const struct reach_route *route);

#endif
