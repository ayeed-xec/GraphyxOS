/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "reachability_core.h"

uint32_t reach_flags(const struct reach_route *route)
{
    uint32_t flags;
    int local;

    if (!route->found || !(route->route_flags & REACH_ROUTE_UP) ||
        !(route->interface_flags & REACH_INTERFACE_UP)) {
        return 0;
    }
    flags = REACH_FLAG_REACHABLE;
    local = route->destination_is_local || (route->route_flags & REACH_ROUTE_LOCAL);
    if (local) {
        flags |= REACH_FLAG_IS_LOCAL_ADDRESS;
    }
    /* An address of this machine is never behind a router, whatever the route says. */
    if (local || !(route->route_flags & REACH_ROUTE_GATEWAY)) {
        flags |= REACH_FLAG_IS_DIRECT;
    }
    if (route->interface_flags & REACH_INTERFACE_POINT_TO_POINT) {
        flags |= REACH_FLAG_TRANSIENT_CONNECTION;
    }
    return flags;
}
