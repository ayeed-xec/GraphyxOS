/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The machine under mDNSResponder's core and client server: a clock that the test moves,
 * a network that keeps what is sent and brings what the test hands over, one interface,
 * and real UNIX sockets for the clients. It is the platform layer of mDNSEmbeddedAPI.h
 * and uds_daemon.h, without a system behind it.
 */

#ifndef WORLD_H
#define WORLD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mDNSEmbeddedAPI.h"
#include "uDNS.h"
#include "uds_daemon.h"

/* One message that the program sent. */
struct sent {
    struct sent *next;
    mDNSInterfaceID interface; /* only for multicast */
    mDNSAddr to;
    mDNSIPPort to_port;
    mDNSIPPort from_port;
    size_t size;
    uint8_t bytes[];
};

/* A DNS server of the settings. A domain of NULL is every name. */
struct server {
    const char *domain;
    uint8_t address[4];
};

/* What a cycle starts with; zeros are one server at 10.1.2.53 and no search list. */
struct settings {
    const struct server *servers;
    size_t server_count;
    const char *const *search;
    size_t search_count;
    bool no_server;
};

#define WORLD_INTERFACE 4 /* the index of en0 */
extern const uint8_t world_address[4], world_server[4];

void world_open(const struct settings *settings, mDNSs32 clock);
void world_close(void);
void world_change(const struct settings *settings);

/* Lets <ms> milliseconds pass, with all that is due in them. */
void world_run(mDNSs32 ms);

/* All that the program writes about itself when it is asked with a signal. */
void world_describe(void);

/* The oldest message that was sent, or NULL; the caller frees it. */
struct sent *world_sent(void);
void world_forget(void);
/* Brings a message as it would come from the network, in a block of just its size. */
void world_receive(const uint8_t address[4], uint16_t from, uint16_t to, bool multicast,
                   const void *bytes, size_t size);

/* The answer of the server that a message went to. */
void world_answer(const struct sent *sent, const void *bytes, size_t size);

/* The connections that wait for an answer, and what becomes of the oldest one. */
size_t world_connections(void);
void world_connect(bool good);
size_t world_written(uint8_t *bytes, size_t room);
void world_reply(const void *bytes, size_t size);
void world_hang_up(void);

/* A client's end of a new connection. */
int world_client(void);
extern uid_t world_uid;    /* who the next clients are */
extern bool world_refuses; /* the platform turns the next clients away */

/* How much is in use: memory of the core, sockets, and what the loop looks at. */
extern size_t world_blocks, world_sockets, world_watched;
extern unsigned long world_logged;
extern mDNSu32 world_next_random; /* not 0: the next number, once */

#endif
