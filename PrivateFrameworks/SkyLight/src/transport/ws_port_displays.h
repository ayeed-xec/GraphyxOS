// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The displays of a window server (ADR-656, ADR-657): gives ws_port_server its buffers, shows the
// frames, and tells it of every refresh and of displays that come, go, change or sleep. They are
// put side by side from the left, in the order they came; the first is the main one. One thread
// uses it, the server's.

#ifndef WS_PORT_DISPLAYS_H
#define WS_PORT_DISPLAYS_H

#include "ws_port_server.h"

struct ws_port_displays; // opaque

struct ws_port_displays *ws_port_displays_create(void); // NULL: no memory, or no IOKit
// The server is destroyed first.
void ws_port_displays_destroy(struct ws_port_displays *displays);

// What the server is created with.
struct ws_port_server_host ws_port_displays_host(struct ws_port_displays *displays);
// Opens the displays there are and gives them to the server. false: no memory. No display is no
// failure: one may come, or be given back by a server that is being ended.
bool ws_port_displays_start(struct ws_port_displays *displays, struct ws_port_server *server);
// After every ws_port_server_turn: does what must not be done within one, and asks for the next
// refresh when somebody waits for it.
void ws_port_displays_settle(struct ws_port_displays *displays);

// Gives a display another size when the turn is over. Its frame that is on its way is lost, and all
// is drawn again. A size it has not leaves it as it is. false: there is no such display.
bool ws_port_displays_set_mode(struct ws_port_displays *displays, uint32_t display, uint32_t width,
                               uint32_t height);

// Where each of them is that is on, the main one first. Returns how many.
size_t ws_port_displays_bounds(const struct ws_port_displays *displays,
                               struct ws_rect out[WS_DISPLAYS_MAX]);
size_t ws_port_displays_count(const struct ws_port_displays *displays); // that are on
// Those of them whose driver swaps buffers. The others get a copy of each frame.
size_t ws_port_displays_swapped(const struct ws_port_displays *displays);

#endif
