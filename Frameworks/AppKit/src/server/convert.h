/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

// Places and events between the window server's terms and AppKit's (ADR-994). The server
// counts whole points from the top left of the main display with y down; AppKit counts from
// the bottom left of the primary screen with y up, in fractions. Nothing outside src/server
// knows the server's direction. Pure functions without objects, tested on the host.

#ifndef APPKIT_SERVER_CONVERT_H
#define APPKIT_SERVER_CONVERT_H

#include "../core/event.h"
#include "ws_types.h"

#include <stdbool.h>

// A rectangle in AppKit's screen coordinates: x, y is its bottom left.
struct screen_rect {
    double x, y, width, height;
};

// `primary_height` is the height of the main display in points, everywhere below.

struct screen_rect convert_rect_from_server(struct ws_rect rect, int32_t primary_height);

// Each edge goes to the nearest whole point, a half upwards on the screen and to the right,
// so that two windows that share an edge still share it. (How macOS rounds is not measured.)
// A side above 0 stays at least 1. What is beyond the server's limits is brought to them: a
// program may put a window very far away to hide it. False for a number that is not finite
// and for a negative side.
bool convert_rect_to_server(struct screen_rect rect, int32_t primary_height, struct ws_rect *out);

// `window_height` is the height of the event's window as the server has it; it is not used
// for an event without a place. False for a type this code does not know: the server is
// newer, and the event is skipped.
bool convert_event(const struct ws_event *event, int32_t primary_height, int32_t window_height,
                   struct event_record *out);

// The device's phase bits (IOHIDEventPhaseBits) as NSEventPhase. Bits that are not known give
// nothing.
uint8_t convert_phase(uint8_t device_phase);

#endif
