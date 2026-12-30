// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Types shared by the window server and its client library. Everything under ws_ is
// private to SkyLight (ADR-07, ADR-400); applications see only the exported functions.
// The design is Docs/design/WINDOWSERVER.md.

#ifndef WS_TYPES_H
#define WS_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint32_t ws_window_id; // 0 is no window
typedef uint32_t ws_client_id; // 0 is no client

// A place in global coordinates: whole points, origin at the top left of the main
// display, y downward. Empty when either side is 0.
struct ws_rect {
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
};

// Within these limits no sum or product of a place and a size overflows 64 bits, and no
// edge overflows 32. macOS takes positions of 100,000 and sizes of 20,000 points
// (Docs/spec/windowserver.md, claim 13).
#define WS_COORD_MAX (1 << 24) // -WS_COORD_MAX <= x, y <= WS_COORD_MAX
#define WS_SIZE_MAX (1 << 20)  // 0 <= width, height <= WS_SIZE_MAX

static inline bool ws_rect_valid(struct ws_rect r)
{
    return r.x >= -WS_COORD_MAX && r.x <= WS_COORD_MAX && r.y >= -WS_COORD_MAX &&
           r.y <= WS_COORD_MAX && r.width >= 0 && r.width <= WS_SIZE_MAX && r.height >= 0 &&
           r.height <= WS_SIZE_MAX;
}

static inline bool ws_rect_empty(struct ws_rect r)
{
    return r.width <= 0 || r.height <= 0;
}

static inline bool ws_rect_contains(struct ws_rect r, double x, double y)
{
    return x >= r.x && y >= r.y && x < (double)r.x + r.width && y < (double)r.y + r.height;
}

// The common part, or an all-zero rectangle when there is none.
static inline struct ws_rect ws_rect_intersect(struct ws_rect a, struct ws_rect b)
{
    int32_t left = a.x > b.x ? a.x : b.x;
    int32_t top = a.y > b.y ? a.y : b.y;
    int32_t right = a.x + a.width < b.x + b.width ? a.x + a.width : b.x + b.width;
    int32_t bottom = a.y + a.height < b.y + b.height ? a.y + a.height : b.y + b.height;
    if (right <= left || bottom <= top)
        return (struct ws_rect){0, 0, 0, 0};
    return (struct ws_rect){left, top, right - left, bottom - top};
}

// One display. Its pixels are bounds times scale. The first display given is the main one,
// and its top left is 0, 0.
struct ws_display {
    uint32_t id; // never 0
    struct ws_rect bounds;
    uint32_t scale;       // 1..4
    uint32_t refresh_mhz; // thousandths of a hertz: 60000 is 60 Hz
};
#define WS_DISPLAYS_MAX 16u

// How far a shadow reaches outside a window, in points. Ours, not measured on macOS.
#define WS_SHADOW_MARGIN 24

enum ws_status {
    WS_OK = 0,
    WS_ERR_INVALID,   // a value outside what the interface allows
    WS_ERR_TRUNCATED, // a message shorter than it claims
    WS_ERR_VERSION,   // no protocol version in common
    WS_ERR_NOT_FOUND, // no such window or surface
    WS_ERR_NOT_OWNER, // the window is another client's
    WS_ERR_LIMIT,     // a fixed limit is reached
    WS_ERR_NO_MEMORY,
    WS_ERR_OFFLINE, // the client half has no server now; ask again when it is READY
};

enum ws_window_flags {
    WS_WINDOW_OPAQUE = 1u << 0,        // every pixel of its surface covers what is below
    WS_WINDOW_SHADOW = 1u << 1,        // the server draws a shadow outside its bounds
    WS_WINDOW_IGNORES_MOUSE = 1u << 2, // the pointer goes to what is below
    WS_WINDOW_PRIVATE = 1u << 3,       // its pixels are never given to another client
};
#define WS_WINDOW_FLAGS_ALL 0xfu

// One change to one window. A commit carries many; all of them happen or none does.
enum ws_op_kind {
    WS_OP_SET_BOUNDS = 1,
    WS_OP_SET_LEVEL,
    WS_OP_ORDER,
    WS_OP_SET_ALPHA,
    WS_OP_SET_FLAGS,
    WS_OP_SET_SURFACE,
    WS_OP_DESTROY,
};

enum ws_place {
    WS_PLACE_OUT = 0, // off the screen; `relative` must be 0
    WS_PLACE_ABOVE,   // just above `relative`, or in front of everything when it is 0
    WS_PLACE_BELOW,   // just below `relative`, or behind everything when it is 0
};

struct ws_op {
    uint16_t kind; // enum ws_op_kind
    ws_window_id window;
    union {
        struct ws_rect bounds;
        int32_t level;
        struct {
            uint32_t place; // enum ws_place
            ws_window_id relative;
        } order;
        float alpha; // limited to 0..1; not-a-number and infinity are refused
        uint32_t flags;
        struct {
            uint32_t surface; // the surface's number; 0 takes the contents away
            uint32_t width;   // pixels
            uint32_t height;
            struct ws_rect damage; // pixels, from the surface's top left: where the new
                                   // picture differs from the window's last one
        } contents;
    } u;
};

// The modifier bits of an event. The values are those of the public NSEventModifierFlags,
// so that AppKit passes them on unchanged. Other bits are 0.
enum ws_modifier {
    WS_MOD_CAPS_LOCK = 1u << 16,
    WS_MOD_SHIFT = 1u << 17,
    WS_MOD_CONTROL = 1u << 18,
    WS_MOD_OPTION = 1u << 19,
    WS_MOD_COMMAND = 1u << 20,
    WS_MOD_KEYPAD = 1u << 21, // the key is on the keypad
    WS_MOD_FUNCTION = 1u << 23,
};

// Every time in SkyLight is nanoseconds of mach_absolute_time: it rises from the start of
// the machine and stands still while it sleeps. 0 means no time.

enum ws_event_type {
    WS_EVENT_MOUSE_DOWN = 1,
    WS_EVENT_MOUSE_UP,
    WS_EVENT_MOUSE_MOVED,
    WS_EVENT_MOUSE_DRAGGED,
    WS_EVENT_MOUSE_ENTERED,
    WS_EVENT_MOUSE_EXITED,
    WS_EVENT_SCROLL,
    WS_EVENT_KEY_DOWN,
    WS_EVENT_KEY_UP,
    WS_EVENT_FLAGS_CHANGED,
    WS_EVENT_APP_ACTIVATED,
    WS_EVENT_APP_DEACTIVATED,
};

// One input event as a client gets it. The server sends key codes and modifiers only; the
// client makes characters from them. Every type has type, modifiers, number and time_ns.
// `window` is 0 only for APP_ types, and for keys while the client has no key window. The
// other fields are 0 except these:
//   MOUSE_DOWN, MOUSE_UP       button, x, y, window_x, window_y, pressure, click_count
//   MOUSE_DRAGGED              the same (click_count is the down's), delta_x, delta_y
//   MOUSE_MOVED                x, y, window_x, window_y, delta_x, delta_y
//   MOUSE_ENTERED, _EXITED     x, y, window_x, window_y
//   SCROLL                     x, y, window_x, window_y, delta_x, delta_y, phase, momentum_phase
//   KEY_DOWN, KEY_UP           key_code; repeat for a down
//   FLAGS_CHANGED              key_code
// The router keeps this. The wire format checks only that numbers are finite, enumerations
// known and unused bytes 0.
struct ws_event {
    uint16_t type;      // enum ws_event_type
    uint16_t button;    // 0 left, 1 right, 2 and up the others
    uint32_t modifiers; // enum ws_modifier
    ws_window_id window;
    uint32_t number;  // rises with every event the server makes; never 0
    uint64_t time_ns; // when the device reported it, not when it is delivered
    double x;         // global points
    double y;
    double window_x; // points from the window's top left
    double window_y;
    double delta_x;
    double delta_y;
    float pressure; // 0..1
    uint16_t click_count;
    uint16_t key_code; // the virtual key code of the public HIToolbox Events.h
    uint8_t repeat;    // 1 for a key-down the server made from a held key
    uint8_t phase;     // scrolling: the device's phase bits, passed through
    uint8_t momentum_phase;
};

#endif
