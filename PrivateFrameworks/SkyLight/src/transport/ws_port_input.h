// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The keyboards and mice of a window server (WS-23, ADR-663, ADR-664): reads the events of every
// event service of IOHIDFamily and gives them to ws_server_input. What is decided about them is in
// ws_hid_merge; here are the calls. One thread uses it, the server's.
//
// A device that somebody else holds, or that the kernel has no memory to open, is tried again. An
// image without IOHIDFamily has no devices, which is no failure.

#ifndef WS_PORT_INPUT_H
#define WS_PORT_INPUT_H

#include "ws_port_displays.h"

struct ws_port_input; // opaque

// NULL: no memory, or no IOKit. `displays` says where the pointer may go.
struct ws_port_input *ws_port_input_create(const struct ws_port_displays *displays);
// The server is destroyed first.
void ws_port_input_destroy(struct ws_port_input *input);

// Opens the devices there are. false: no memory.
bool ws_port_input_start(struct ws_port_input *input, struct ws_port_server *server);
// After every ws_port_server_turn: takes up devices that came, and lets go of those that went.
void ws_port_input_settle(struct ws_port_input *input);

struct ws_port_input_counts {
    size_t devices;                     // that are open
    uint64_t malformed, unused, losses; // as in ws_hid_merge
};
struct ws_port_input_counts ws_port_input_count(const struct ws_port_input *input);

#endif
