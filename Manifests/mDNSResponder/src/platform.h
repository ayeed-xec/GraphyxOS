/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the files of the platform layer have from each other. What the core and the client
 * server call is declared in mDNSEmbeddedAPI.h and uds_daemon.h.
 */

#ifndef PLATFORM_H
#define PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>

#include "mDNSEmbeddedAPI.h"

/* How the descriptors of the process are shared out (Docs/spec/name-lookup.md, Limits). */
enum {
    DESCRIPTORS = 10240,
    CONNECTIONS = 4096,         /* of programs; each can have a second one for an error */
    CONNECTIONS_RESERVE = 1024, /* of them, only for the accounts of the system */
    CONNECTIONS_USER = 1024,
    LAST_SYSTEM_USER = 500,
    QUESTION_SOCKETS = 1536
};

/* platform.c: the name of this machine in local, which its interfaces can decide (ADR-1186). */
struct system_address;
void name_machine(mDNS *m, const struct system_address *list, size_t count);

/* An interface is its index. The values that stand for none of them give 0. */
mDNSInterfaceID interface_id(uint32_t index);
uint32_t interface_index(mDNSInterfaceID id);

/* clients.c */
bool clients_open(void);
void clients_close(void);

/* interfaces.c */
bool interfaces_open(mDNS *m);
void interfaces_close(mDNS *m);
/* Whether what the routing socket said can have changed an address or an interface. */
bool routes_changed(const uint8_t *bytes, size_t size);

/* udp.c */
bool udp_open(void);
void udp_close(void);
bool udp_join(mDNSAddr_Type type, uint32_t index);
void udp_leave(mDNSAddr_Type type, uint32_t index);
/* One of the sockets for questions, of both kinds; false when all are in use. */
bool question_socket_take(void);
void question_socket_give(void);
/* A new socket that never waits, or -1. */
int open_socket(mDNSAddr_Type type, int kind);
/* The form that connect() and sendto() take; 0 when the address is of no family. */
socklen_t socket_address(struct sockaddr_storage *to, const mDNSAddr *address, mDNSIPPort port,
                         uint32_t index);

#endif
