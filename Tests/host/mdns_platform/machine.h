/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * system.h for Linux, with real sockets, clocks and signals. The list of addresses, the
 * messages of the routing socket, who a client is and the log belong to the test.
 */

#ifndef MACHINE_H
#define MACHINE_H

#include "system.h"

enum { MACHINE_ADDRESSES = 16, LOOPBACK = 1 };

/* What system_addresses() tells. */
extern struct system_address machine_list[MACHINE_ADDRESSES];
extern size_t machine_count;
extern bool machine_list_fails;

/* lo with 127.0.0.1, and with ::1 where the host has IPv6. */
void machine_loopback(void);
void machine_add(uint32_t index, const char *name, unsigned flags, const char *address,
                 unsigned mask_bits);
bool machine_has_v6(void);

/* Brings a message to the routing socket. */
void machine_route(const void *bytes, size_t size);

/* The name of the machine, NULL for that of the host, and what it is, NULL for an error. */
extern const char *machine_name, *machine_model;

extern uid_t machine_user; /* who the clients are, or -1 as the kernel says */
extern bool machine_no_peer;

extern unsigned long machine_logged[4];
extern char machine_log[1024]; /* the last text */

#endif
