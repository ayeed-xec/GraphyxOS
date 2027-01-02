/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Every combination of inputs of reach_flags against the sentences of the public header
 * SCNetworkReachability.h: what each flag means is written here from that text, not taken from
 * the function.
 */

#include <stdio.h>

#include "reachability_core.h"

static int failures;

/* What the header says, flag by flag. */
static uint32_t expected(int found, int route_up, int gateway, int route_local, int interface_up,
                         int point_to_point, int destination_local)
{
    uint32_t flags = 0;

    /* "can be reached using the current network configuration": a usable route on a usable
     * interface. Without it nothing else is said about the destination. */
    if (!found || !route_up || !interface_up) {
        return 0;
    }
    flags |= 1u << 1;
    /* "is one associated with a network interface on the current system" */
    if (destination_local || route_local) {
        flags |= 1u << 16;
    }
    /* "will not go through a gateway, but is routed directly to one of the interfaces" */
    if (destination_local || route_local || !gateway) {
        flags |= 1u << 17;
    }
    /* "can be reached via a transient connection, such as PPP" */
    if (point_to_point) {
        flags |= 1u << 0;
    }
    return flags;
}

int main(void)
{
    unsigned bits;
    unsigned checks = 0;

    for (bits = 0; bits < 128; bits++) {
        int found = bits & 1, route_up = (bits >> 1) & 1, gateway = (bits >> 2) & 1;
        int route_local = (bits >> 3) & 1, interface_up = (bits >> 4) & 1;
        int point_to_point = (bits >> 5) & 1, destination_local = (bits >> 6) & 1;
        struct reach_route route = {
            .found = found,
            .route_flags = (route_up ? REACH_ROUTE_UP : 0) | (gateway ? REACH_ROUTE_GATEWAY : 0) |
                           (route_local ? REACH_ROUTE_LOCAL : 0),
            .interface_flags = (interface_up ? REACH_INTERFACE_UP : 0) |
                               (point_to_point ? REACH_INTERFACE_POINT_TO_POINT : 0),
            .destination_is_local = destination_local,
        };
        uint32_t want = expected(found, route_up, gateway, route_local, interface_up,
                                 point_to_point, destination_local);
        uint32_t have = reach_flags(&route);

        checks++;
        if (have != want) {
            printf("input %#x: have %#x, want %#x\n", bits, have, want);
            failures++;
        }
    }

    /* Four cases by name, with the numbers a program would compare against. */
    {
        struct reach_route none = {0};
        struct reach_route routed = {1, REACH_ROUTE_UP | REACH_ROUTE_GATEWAY, REACH_INTERFACE_UP,
                                     0};
        struct reach_route on_link = {1, REACH_ROUTE_UP, REACH_INTERFACE_UP, 0};
        struct reach_route own = {1, REACH_ROUTE_UP | REACH_ROUTE_LOCAL, REACH_INTERFACE_UP, 1};

        checks += 4;
        failures += reach_flags(&none) != 0;
        failures += reach_flags(&routed) != 0x2;
        failures += reach_flags(&on_link) != 0x20002;
        failures += reach_flags(&own) != 0x30002;
    }

    if (failures) {
        printf("systemconfiguration_reachability: %d of %u checks failed\n", failures, checks);
        return 1;
    }
    printf("systemconfiguration_reachability: %u checks passed\n", checks);
    return 0;
}
