// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Turns what the input devices report into events for the right client, and keeps them
// until that client takes them. A slow client never holds up another one or the server.

#ifndef WS_ROUTER_H
#define WS_ROUTER_H

#include "../shared/ws_types.h"

// What the router needs of a window. Given front to back.
struct ws_target {
    ws_window_id window;
    ws_client_id client;
    struct ws_rect bounds;
    bool ignores_mouse;
};

enum ws_input_type {
    WS_INPUT_POINTER = 1, // the pointer is now at x, y; delta_x and delta_y are how it got there
    WS_INPUT_BUTTON,      // `button` went down or up at the pointer's place
    WS_INPUT_SCROLL,
    WS_INPUT_KEY,
    WS_INPUT_MODIFIERS, // `modifiers` changed; key_code is the key that did it
};

struct ws_input {
    uint16_t type; // enum ws_input_type
    uint16_t button;
    uint16_t key_code;
    uint8_t down;
    uint8_t repeat;
    uint8_t phase;
    uint8_t momentum_phase;
    uint32_t modifiers; // the state after this input, for every type
    uint64_t time_ns;
    double x; // POINTER only: global points, already kept within the displays
    double y;
    double delta_x; // POINTER and SCROLL
    double delta_y;
    float pressure;
};

struct ws_router_config {
    uint64_t double_click_ns; // longest time from one down to the next: default 500 ms
    double click_slop;        // furthest the pointer may stray, in points: default 4
    size_t queue_limit;       // events kept for one client: default 4096
};

struct ws_router; // opaque

// A NULL config, or a 0 in one, means the default. NULL when there is no memory.
struct ws_router *ws_router_create(const struct ws_router_config *config);
void ws_router_destroy(struct ws_router *router);

// Handles one input. Rules:
//   - every POINTER, BUTTON and SCROLL first does what ws_router_scene_changed does;
//   - the pointer's window is the first target that contains it and does not ignore the
//     mouse; a change of window sends EXITED to the old one, then ENTERED to the new one,
//     before the MOVED that caused it; none while a button is held. The pointer starts at
//     0, 0 and is over no window until the first POINTER;
//   - the first button down captures: its window is the one the hit test gives under the
//     pointer, even when that window's ENTERED could not be queued (hover is then none),
//     and the activation below is named after it; until every button is up, all pointer,
//     button and scroll events go to that window, also outside its bounds, and moves are
//     DRAGGED, with the button that began the capture. A down on no window captures
//     "nothing", its drag and up go nowhere, and the active client stays. After the UP that
//     ends a capture come the EXITED and ENTERED that are due, with its time;
//   - window coordinates are the pointer minus the window's bounds in the list given; for a
//     window that is not in the list, minus its last known ones;
//   - a down on a window whose client is not the active one first makes it active: the
//     old client gets APP_DEACTIVATED, the new one APP_ACTIVATED, then the down;
//   - click_count is 1, or one more than the last click the client was sent (a click whose
//     DOWN was dropped is not counted) when button and window are the
//     same, time - last down is from 0 to double_click_ns, and it is not strayed. It stops at
//     65535. Strayed means more than click_slop in a straight line, in global points, from
//     the down: window places will not do, for a dragged window follows the pointer. An up
//     has its down's count, or 0 when the pointer strayed while it was held, even if it came
//     back; the next down then counts 1. Each held button keeps its own place and count;
//   - a DOWN of a button that is held and an UP of one that is not are ignored, WS_OK;
//   - keys and modifier changes go to the active client, with the key window's number,
//     or 0 when it has none; with no active client they are dropped. A key's release goes to
//     the client active at that moment, even if another one got the press;
//   - scrolling goes to the pointer's window, active or not;
//   - time_ns is the input's own. An event is numbered when it is made.
//   - modifiers remembers the state after the last input; EXITED, ENTERED and APP_ events,
//     including those made by ws_router_scene_changed and ws_router_activate, carry it.
// Joining: a MOVED, DRAGGED or SCROLL replaces the client's newest queued event when that
// has the same type, window, button, modifiers, phase and momentum phase; it keeps the
// replaced event's number, has the new time and place, and the sum of the deltas, so the
// distance adds and the phase boundaries stay. Nothing else is ever joined, so several
// moves can wait with other events between them. macOS gave one (claim 44); this
// difference is wanted, since it keeps the order.
// Full queue: the oldest MOVED or DRAGGED makes room, else the oldest SCROLL, else the
// oldest ENTERED whose EXITED is also queued, with that EXITED, else the oldest key press
// whose KEY_DOWN the client has not taken, with its kept place; this may take time in
// proportion to the queue. Failing all, the new event is dropped, and counted. An UP, a
// KEY_UP and an EXITED are never dropped, and neither is an APP_ event: a DOWN or a key
// press is queued only if a place for its UP or KEY_UP can be kept too, an ENTERED only
// with one for its EXITED, and one place is kept apart from normal events for an APP_
// event (when even that is full, a newest APP_ state replaces the opposite one waiting at
// the tail). Kept places count towards the limit and have their memory, and a client's key
// places stay within the limit. A KEY_UP moves its kept place to the active client when
// the active client changed since the press. An EXITED is sent only to a window whose
// ENTERED was queued. A first DOWN that is dropped captures "nothing"; a later one that is
// dropped leaves the capture as it is. In both cases its own UP is not sent, and the
// activation before it stands.
// WS_ERR_INVALID for an unknown type, a button above 31 or a number that is not finite.
// WS_ERR_NO_MEMORY leaves the router and every queue as they were.
enum ws_status ws_router_input(struct ws_router *router, const struct ws_input *input,
                               const struct ws_target *front_to_back, size_t count);

// The windows changed under a still pointer: sends the EXITED and ENTERED that are due.
enum ws_status ws_router_scene_changed(struct ws_router *router, uint64_t time_ns,
                                       const struct ws_target *front_to_back, size_t count);

// Makes a client the active one (0: nobody), as a click would. No event when it already is.
enum ws_status ws_router_activate(struct ws_router *router, ws_client_id client, uint64_t time_ns);
ws_client_id ws_router_active(const struct ws_router *router);

// The client says which of its windows gets keys (0: none).
enum ws_status ws_router_set_key_window(struct ws_router *router, ws_client_id client,
                                        ws_window_id window);

// The next event for a client; false when there is none.
bool ws_router_next(struct ws_router *router, ws_client_id client, struct ws_event *out);
size_t ws_router_pending(const struct ws_router *router, ws_client_id client);
// The client with the lowest number above `after` that has events waiting; 0 when there is none.
ws_client_id ws_router_waiting(const struct ws_router *router, ws_client_id after);
uint64_t ws_router_dropped(const struct ws_router *router, ws_client_id client);

// Windows of one client are gone, `windows` in ascending order. Their queued events go, except an
// UP or KEY_UP whose press, or an EXITED whose ENTERED, the client has already taken; a queued
// KEY_DOWN gives up its kept KEY_UP place. A capture by one becomes "nothing", but each DOWN the
// client has taken still gets its UP, with that window's number, when the button goes up. No EXITED
// is made. When one was the key window there is none. The client's queue alone is walked, a
// constant number of times however many windows go, with a temporary set of queued DOWN and ENTERED
// numbers; without memory for it the same decision is made in place, taking time in proportion to
// the square of the queue.
void ws_router_windows_gone(struct ws_router *router, ws_client_id client,
                            const ws_window_id *windows, size_t count);
// The client is gone: everything of it is forgotten and nothing is made. When it was active,
// nobody is.
void ws_router_client_gone(struct ws_router *router, ws_client_id client);

#endif
