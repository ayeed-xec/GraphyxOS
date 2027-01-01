// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The server's end of the transport (Docs/design/WINDOWSERVER-TRANSPORT.md): a ws_server with its
// clients over Mach, and the loop it runs in. The displays and the devices are its caller's. One
// thread uses it.

#ifndef WS_PORT_SERVER_H
#define WS_PORT_SERVER_H

#include "ws_port_message.h"

struct ws_port_server; // opaque

struct ws_port_server_config {
    struct ws_server_config server; // `seal` gets the host's `context` below
    // The receive right of the service that programs look up. It stays the caller's, who keeps it
    // until after ws_port_server_destroy.
    mach_port_t service;
    // The most that may be mapped for one program; 0 for half of the machine's memory.
    uint64_t mapped_max;
    // Whether programs of that effective user may connect now. It is asked at each CONNECT, and
    // who may not is told WS_ERR_NOT_OWNER. What is connected stays when the answer changes.
    bool (*admits)(uint32_t user);
};

// The half of ws_server_host that is about displays, with its rules.
struct ws_port_server_host {
    void *context;
    bool (*begin_frame)(void *context, uint32_t display, struct ws_image *out, uint32_t *age);
    void (*end_frame)(void *context, uint32_t display, uint64_t vsync_ns,
                      const struct ws_region *drawn);
};

// NULL when there is no memory, no port, or ws_server_create says so.
struct ws_port_server *ws_port_server_create(const struct ws_port_server_config *config,
                                             const struct ws_port_server_host *host);
// Every client sees the end of its connection.
void ws_port_server_destroy(struct ws_port_server *server);

// For ws_server_set_displays, ws_server_input and ws_server_vsync, and for whoever looks at
// it. Its clients are the transport's: the caller neither connects nor disconnects any.
struct ws_server *ws_port_server_logic(struct ws_port_server *server);

enum ws_port_source {
    WS_PORT_SOURCE_INPUT,   // looked at between any two messages, and while a frame is made. Then
                            // `ready` may call ws_server_input and nothing else of the server
    WS_PORT_SOURCE_DISPLAY, // looked at between any two messages
};

// Calls `ready` for each message that comes to a port of the caller's, which may not be guarded, up
// to WS_PORT_SOURCE_BYTES_MAX with its trailer. A longer one is dropped. The message is destroyed
// afterwards; rights that `ready` keeps it takes out. false: no memory, or too many sources.
#define WS_PORT_SOURCES_MAX 32u
#define WS_PORT_SOURCE_BYTES_MAX 4096u
bool ws_port_server_add_source(struct ws_port_server *server, mach_port_t port,
                               enum ws_port_source kind,
                               void (*ready)(void *context, mach_msg_header_t *message),
                               void *context);
// Before the port is destroyed. Not from within a `ready`.
void ws_port_server_remove_source(struct ws_port_server *server, mach_port_t port);

// One turn: all that sources have, a frame that is due, and one message of one client. It waits
// for something to do when `wait` is true; otherwise false is returned when there was nothing.
bool ws_port_server_turn(struct ws_port_server *server, bool wait);

struct ws_port_server_counts {
    size_t connections;
    size_t programs;
    size_t surfaces;
    uint64_t mapped; // bytes, of all programs
};
struct ws_port_server_counts ws_port_server_count(const struct ws_port_server *server);

#endif
