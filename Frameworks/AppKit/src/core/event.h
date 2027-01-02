/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

// One event in AppKit's own terms, without an object. NSEvent is written on top of it. The
// numbers of types, subtypes, phases and modifier flags are those of the public headers
// (NSEvent.h), so that NSEvent passes them on unchanged. Places are in AppKit's direction:
// y up. Only src/server makes a record from a server event (ADR-993, ADR-994).

#ifndef APPKIT_CORE_EVENT_H
#define APPKIT_CORE_EVENT_H

#include <stdint.h>

enum event_type {
    EVENT_LEFT_DOWN = 1,
    EVENT_LEFT_UP = 2,
    EVENT_RIGHT_DOWN = 3,
    EVENT_RIGHT_UP = 4,
    EVENT_MOUSE_MOVED = 5,
    EVENT_LEFT_DRAGGED = 6,
    EVENT_RIGHT_DRAGGED = 7,
    EVENT_MOUSE_ENTERED = 8,
    EVENT_MOUSE_EXITED = 9,
    EVENT_KEY_DOWN = 10,
    EVENT_KEY_UP = 11,
    EVENT_FLAGS_CHANGED = 12,
    EVENT_APPKIT_DEFINED = 13,
    EVENT_SYSTEM_DEFINED = 14,
    EVENT_APPLICATION_DEFINED = 15,
    EVENT_PERIODIC = 16,
    EVENT_CURSOR_UPDATE = 17,
    EVENT_SCROLL = 22,
    EVENT_OTHER_DOWN = 25,
    EVENT_OTHER_UP = 26,
    EVENT_OTHER_DRAGGED = 27,
};
#define EVENT_TYPE_MAX 63u // the highest number that has a bit in a mask

// The bit of a type in an NSEventMask. NSEventMaskAny is all bits.
#define EVENT_MASK(type) (UINT64_C(1) << (type))
#define EVENT_MASK_ANY UINT64_MAX

enum event_subtype { // of EVENT_APPKIT_DEFINED
    EVENT_SUBTYPE_ACTIVATED = 1,
    EVENT_SUBTYPE_DEACTIVATED = 2,
};

enum event_phase { // NSEventPhase
    EVENT_PHASE_NONE = 0,
    EVENT_PHASE_BEGAN = 1u << 0,
    EVENT_PHASE_STATIONARY = 1u << 1,
    EVENT_PHASE_CHANGED = 1u << 2,
    EVENT_PHASE_ENDED = 1u << 3,
    EVENT_PHASE_CANCELLED = 1u << 4,
    EVENT_PHASE_MAY_BEGIN = 1u << 5,
};

// A field that a type does not use is 0.
struct event_record {
    uint32_t type; // enum event_type, or another public type's number
    int16_t subtype;
    uint16_t button;    // 0 left, 1 right, 2 and up the others
    uint32_t window;    // the window's number; 0: none
    uint32_t number;    // the server's number of the event; 0 for one the program made
    uint64_t modifiers; // NSEventModifierFlags
    double timestamp;   // seconds since the machine started, without its sleep
    double window_x;    // points from the window's bottom left
    double window_y;
    double screen_x; // points from the primary screen's bottom left
    double screen_y;
    double delta_x; // as the device gave them: a pointer's y counts down, a wheel's away
    double delta_y; // from the user
    float pressure;
    uint16_t click_count;
    uint16_t key_code;
    uint8_t phase; // enum event_phase
    uint8_t momentum_phase;
    uint8_t repeat;
    // The NSEvent of this record, when there is one: always for an event the program posted,
    // for a server event once somebody looked at it. NULL: the record is all there is.
    void *object;
};

#endif
