// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A program's end of the transport (Docs/design/WINDOWSERVER-TRANSPORT.md): a ws_client with its
// server over Mach. It connects by itself, again after each end of a connection, and never waits.
// It does not lock: the caller does.

#ifndef WS_PORT_CLIENT_H
#define WS_PORT_CLIENT_H

#include "../client/ws_client.h"
#include "ws_port_memory.h"

struct ws_port_client; // opaque

struct ws_port_client_config {
    void *context;
    // Finds the window server's service: a send right, which is taken over, or null when there is
    // none now. Called for each new connection.
    mach_port_t (*service)(void *context);
};

struct ws_port_client *ws_port_client_create(const struct ws_port_client_config *config);
void ws_port_client_destroy(struct ws_port_client *client); // NULL is allowed

// The client half, for everything a program does. The `memory` of its surfaces is a
// struct ws_port_memory; the caller does not call ws_client_connected, _lost or _receive.
struct ws_client *ws_port_client_logic(struct ws_port_client *client);

// Where all comes from the server, the same port for the client's whole life. When it has a
// message, or ws_port_client_wake_time has come, the program calls ws_port_client_turn. The
// time is that of CLOCK_UPTIME_RAW, 0 for none. It may be another after every call below, and is at
// once for a new client, which connects then.
mach_port_t ws_port_client_port(const struct ws_port_client *client);
uint64_t ws_port_client_wake_time(const struct ws_port_client *client);

// Connects when it is time to, and reads one message if there is one. true: there may be more.
// false also while the client half has no room (WS_CLIENT_EVENTS_MAX): take notices first, then
// call again whether or not the port has something.
bool ws_port_client_turn(struct ws_port_client *client);

// A turn for a run loop, which has received the message from the port by itself: with a trailer
// that has the audit token, as CFRunLoop does for a source of version 1. All rights in the message
// are taken or destroyed; its memory stays the caller's. false: the client half had no room, and
// the message is kept. Take notices, then call ws_port_client_turn for as long as it says true.
//
// A program with a CFRunLoop needs these, in every mode in which it wants events:
//   - a source of version 1 (CFRunLoopSourceContext1) for the port. Its `perform` calls this,
//     takes the notices, and returns NULL.
//   - a timer for ws_port_client_wake_time, set again after each `perform` and each fire. It calls
//     ws_port_client_turn and takes the notices. Without it a program whose server died does not
//     connect to the next one.
// The source is invalidated before ws_port_client_destroy.
bool ws_port_client_take(struct ws_port_client *client, mach_msg_header_t *message);

// Why the server does not take this program now: WS_ERR_LIMIT, WS_ERR_NO_MEMORY, or
// WS_ERR_NOT_OWNER when the screen is not its user's, after which it is tried again later,
// WS_ERR_VERSION for good, WS_ERR_OFFLINE while there is no server, or WS_OK.
enum ws_status ws_port_client_status(const struct ws_port_client *client);

#endif
