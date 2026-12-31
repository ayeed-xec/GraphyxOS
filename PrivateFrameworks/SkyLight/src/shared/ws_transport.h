/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ws_transport.h: the connection table and queue discipline that the Mach
 * transport core keeps. One connection is one peer, with an id the table
 * hands out and never gives to another peer; one direction of one connection
 * is a bounded byte queue that holds whole wire messages and partial sends of
 * one message. The wire's own framing is the truth: every message begins with
 * a 16-byte header whose bytes 8..11 are its length, little endian.
 *
 * Every operation takes the connection id it acts on except create, accept
 * and dial. A connection whose frame declares a length below 16 or above
 * WS_TRANSPORT_MESSAGE_MAX is ended at that frame: its queue is freed, the
 * host is told once, and every later call for its id reports WS_TRANSPORT_GONE.
 * A peer that never reads cannot grow the table: its queue is fixed at create
 * time and full means FULL, with the state unchanged.
 *
 * The table is plain memory: the whole state is in the struct. Every
 * allocation can fail: the call reports WS_ERR_NO_MEMORY and the state
 * stays as it was. Ids come from a counter that starts at 1 and never repeats;
 * when it is exhausted accept reports WS_ERR_LIMIT. The transport is the same
 * on every platform; the Mach half and the audit-token check live above it.
 */

#ifndef WS_TRANSPORT_H
#define WS_TRANSPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ws_types.h"

#define WS_TRANSPORT_CONNECTIONS_MAX 64u
#define WS_TRANSPORT_QUEUE_BYTES (256u * 1024u) /* one direction of one connection */
#define WS_TRANSPORT_MESSAGE_MIN 16u
#define WS_TRANSPORT_MESSAGE_MAX WS_TRANSPORT_QUEUE_BYTES

enum ws_transport_send {
    WS_TRANSPORT_OK,
    WS_TRANSPORT_FULL,    /* queue has no room; the state is unchanged */
    WS_TRANSPORT_GONE,    /* the peer is dead; disconnect follows */
    WS_TRANSPORT_INVALID, /* bad argument; the connection is untouched */
};

struct ws_transport;

/* The host is told once when a connection ends, either by disconnect or by a
 * framing error in its bytes. */
struct ws_transport_host {
    void (*died)(void *context, ws_client_id client);
    void *context;
};

/*
 * Make an empty table. *out is NULL on failure. host and host->died are
 * required; a missing callback is WS_ERR_INVALID.
 */
enum ws_status ws_transport_create(struct ws_transport **out, const struct ws_transport_host *host);

/* Free the table and every connection in it, without calling host->died. */
void ws_transport_destroy(struct ws_transport *t);

/*
 * Add a connection for a peer that has connected. *out is its new id, unique
 * for the life of the table, or 0 on failure. 64 live connections at once is
 * WS_ERR_LIMIT; a slot left by an ended connection is free for a new one.
 */
enum ws_status ws_transport_accept(struct ws_transport *t, ws_client_id *out);

/*
 * Make a transport with one connection, as the client end does. *out and
 * *out_id are set only on success; the id is used by send, take, consume and
 * pending like any other.
 */
enum ws_status ws_transport_dial(struct ws_transport **out, const struct ws_transport_host *host,
                                 ws_client_id *out_id);

/* Close and free a client transport (same as destroy). */
void ws_transport_close(struct ws_transport *t);

/* End one connection: free its queue, free its slot, and tell the host once.
 * An unknown or already-ended id is ignored and does not call the host. */
void ws_transport_disconnect(struct ws_transport *t, ws_client_id client);

/*
 * Append bytes to a connection's queue. A whole message may arrive in pieces
 * across calls; a message is checked when take reads its header. A full queue
 * reports WS_TRANSPORT_FULL and leaves the state unchanged; a dead or
 * unknown id reports WS_TRANSPORT_GONE; NULL, zero length or more than the
 * queue holds reports WS_TRANSPORT_INVALID.
 */
enum ws_transport_send ws_transport_send(struct ws_transport *t, ws_client_id client,
                                         const void *bytes, size_t length);

/*
 * Take the first whole wire message off the queue, without removing it. *out
 * and *length describe it and stay valid until consume. A partial message at
 * the tail returns false and leaves the bytes for later. A frame whose length
 * field is below 16 or above WS_TRANSPORT_MESSAGE_MAX ends the connection:
 * false is returned, the queue is freed, the host is told once, and the
 * connection's id is gone.
 */
bool ws_transport_take(struct ws_transport *t, ws_client_id client, const void **out,
                       size_t *length);

/* Drop the message ws_transport_take returned: its bytes come off the queue. */
void ws_transport_consume(struct ws_transport *t, ws_client_id client);

/* Bytes queued on one connection, 0 for an unknown or ended id. */
size_t ws_transport_pending(const struct ws_transport *t, ws_client_id client);

#endif /* WS_TRANSPORT_H */
