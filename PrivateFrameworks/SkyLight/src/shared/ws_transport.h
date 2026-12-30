/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ws_transport.h: the connection table and queue discipline that the Mach
 * transport of WS-20 (Docs/design/WS20-MACH-TRANSPORT.md) must use, with the
 * kernel calls taken out.
 *
 * One direction of one connection is a bounded byte queue over an identity.
 * The wire message is the unit of framing (ws_wire.h); the transport adds
 * nothing to it. A full queue reports WS_SEND_FULL and stages nothing; the
 * sender retries when ws_transport_writable says there is room. A death notice
 * ends exactly one connection. Every message is stamped with the sender's
 * identity, which on the machine is the kernel's audit token and here is the
 * peer's connection-scoped key; a message whose key does not match its
 * connection is refused before the receiver sees it.
 *
 * Every allocation can fail: the call reports WS_ERR_NO_MEMORY and the state
 * is unchanged. Every input from a peer is hostile: the lengths and counts
 * here are checked once, at this boundary, for memory and for time (no call
 * loops over unbounded bytes; a peer cannot make a call run past O(its
 * message) work).
 */

#ifndef WS_TRANSPORT_H
#define WS_TRANSPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ws_types.h"

#define WS_TRANSPORT_CONNECTIONS_MAX 64
#define WS_TRANSPORT_QUEUE_BYTES (256 * 1024) /* one direction of one connection */

enum ws_transport_send {
    WS_TRANSPORT_OK,
    WS_TRANSPORT_FULL, /* not taken; ws_transport_writable when there is room again */
    WS_TRANSPORT_GONE, /* the peer is dead; disconnect follows */
};

struct ws_transport;

/*
 * The machine boundary. deliver hands whole wire messages to the receiver of
 * this transport (the server half, or the client half); died reports that the
 * peer of one connection went away. On the machine these are mach_msg receive
 * and the send-once notification; here the test calls them.
 */
struct ws_transport_host {
    enum ws_transport_send (*deliver)(void *context, ws_client_id client, const void *bytes,
                                      size_t length);
    void (*died)(void *context, ws_client_id client);
    void *context;
};

/* The server side: one transport holding every connection. */
enum ws_status ws_transport_create(struct ws_transport **out, const struct ws_transport_host *host);
void ws_transport_destroy(struct ws_transport *t);

/*
 * A client connected. key is the identity the kernel gave (the audit token on
 * the machine, the pid on the host before WS-20); the server maps it to the
 * connection once, at HELLO. *out is the new connection's id, 0 on failure.
 * Returns WS_ERR_NO_MEMORY or WS_ERR_LIMIT (table full) and then creates
 * nothing.
 */
enum ws_status ws_transport_accept(struct ws_transport *t, uint64_t key, ws_client_id *out);

/* The client side: one connection of its own, with the peer's key to expect. */
enum ws_status ws_transport_dial(struct ws_transport **out, const struct ws_transport_host *host,
                                 uint64_t peer_key);
void ws_transport_close(struct ws_transport *t);

/*
 * Send one whole wire message. The bytes are copied once; the caller keeps
 * them. WS_TRANSPORT_FULL leaves the state unchanged; the message goes when
 * there is room and in order with everything before it.
 */
enum ws_transport_send ws_transport_send(struct ws_transport *t, const void *bytes, size_t length);

/*
 * Take one whole wire message off the queue, if there is one; true and its
 * bytes in out (the transport keeps the storage until the next take or the
 * connection ends). A message whose recorded key does not match the
 * connection's is refused here and never delivered.
 */
bool ws_transport_take(struct ws_transport *t, const void **out, size_t *length);

/* Drop the message ws_transport_take returned: its bytes come off the queue. */
void ws_transport_consume(struct ws_transport *t);

/* Room came back on the connection's queue: retry the staged sends. */
void ws_transport_writable(struct ws_transport *t);

/* The peer died or the connection is done: the host's died callback fires once. */
void ws_transport_disconnect(struct ws_transport *t, ws_client_id client);

/* Bytes waiting in the queue (both directions' staging included). */
size_t ws_transport_pending(const struct ws_transport *t);

#endif /* WS_TRANSPORT_H */
