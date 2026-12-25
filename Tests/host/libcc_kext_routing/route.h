/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The tally the routing check reads: one bit per accelerated entry point,
 * raised by the interposer in route.c when the seam calls it. See check.c.
 */

#ifndef LIBCC_KEXT_ROUTING_ROUTE_H
#define LIBCC_KEXT_ROUTING_ROUTE_H

#define ROUTE_SHA1 (1u << 0)
#define ROUTE_SHA256 (1u << 1)
#define ROUTE_KECCAK (1u << 2)
#define ROUTE_GHASH (1u << 3)
#define ROUTE_CHACHA (1u << 4)
#define ROUTE_POLY1305 (1u << 5)
#define ROUTE_AES (1u << 6)
#define ROUTE_SHA512 (1u << 7)

void route_reset(void);
unsigned route_taken(void);

#endif /* LIBCC_KEXT_ROUTING_ROUTE_H */
