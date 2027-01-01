// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The client's end of the protocol without its transport: it gathers changes into
// commits, keeps what is needed to build everything again after the server restarts, and
// sorts what arrives (ADR-594). SkyLight's exported functions are written on top of it. It does
// not lock: the caller does. No call blocks or reads a clock.

#ifndef WS_CLIENT_H
#define WS_CLIENT_H

#include "../shared/ws_wire.h"

struct ws_client_host {
    void *context;
    // Sends one message whole. `memory` is not NULL only for ADD_SURFACE: it is what the
    // caller gave to ws_client_add_surface, and the right to it goes with the message. After
    // a restart it is sent again. false: the server is gone. The client then sends nothing more
    // and its state is OFFLINE; the caller calls ws_client_lost.
    bool (*send)(void *context, const void *bytes, size_t length, void *memory);
    // The client will not send this memory again; the host may let its right go. Called once
    // for each memory that ws_client_add_surface accepted, at the latest by ws_client_destroy.
    void (*forget_memory)(void *context, void *memory);
    // Neither may call back into the client.
};

enum ws_client_state {
    WS_CLIENT_OFFLINE = 0,
    WS_CLIENT_GREETING,  // HELLO is sent
    WS_CLIENT_RESTORING, // asking for the old windows
    WS_CLIENT_READY,
    WS_CLIENT_REFUSED, // no version in common; do not connect again
};

struct ws_client; // opaque

struct ws_client *ws_client_create(const struct ws_client_host *host); // NULL: no memory
void ws_client_destroy(struct ws_client *client);

// The transport has a connection, the first or a later one: sends HELLO. The client keeps
// the token its last WELCOME carried and presents it with former_epoch and former_client in
// every HELLO after the first (ADR-401); its first HELLO has former_epoch 0 and an all-zero
// token. WS_ERR_INVALID when there is a connection that ws_client_lost did not end, WS_ERR_VERSION
// once REFUSED, WS_ERR_OFFLINE when `send` failed. What follows WELCOME, in this order, of what
// there is from before:
//   1. RESTORE_WINDOW for each window, with its ticket, and ADD_SURFACE for each surface, never
//      more than 256 without an answer. A window that is refused is forgotten and given as a
//      WINDOW_INFO notice with client 0. A refused surface is taken from its windows, which come
//      back without contents, and is given as a REPLY notice.
//   2. When all of these are answered, as many commits as WS_WIRE_MAX_OPS needs: every SET that
//      differs from a new window's state, surfaces with full damage, then the windows on screen
//      back to front, each with ORDER ABOVE 0. A window that is off the screen and was on it
//      gets ORDER ABOVE 0 and OUT in one commit, so that its bounds are told as before.
//   3. SET_KEY_WINDOW and SET_CURSOR as they last were, unless none and the arrow: that is so
//      too when the key window was refused or destroyed, or the cursor's surface was refused.
//      Then ACTIVATE with 1 when the last ws_client_activate asked for it, unless it was refused
//      or an activation event came after its answer; then, when the last such event given out
//      was APP_ACTIVATED. When that ws_client_activate asked to stop, no ACTIVATE is sent, and an
//      APP_DEACTIVATED is given out if the last event was APP_ACTIVATED. Neither event is ever
//      given out twice in a row.
//   4. READY, with a DISPLAYS_CHANGED notice.
// Changes made until then are part of the restore.
enum ws_status ws_client_connected(struct ws_client *client);

// The connection died. So that the program is not left waiting:
//   - each ws_client_request without its whole answer gets a REPLY with WS_ERR_OFFLINE; a
//     COMMIT does not, see below;
//   - each button and key whose down was given out and whose up was not gets an up, at the last
//     place, with the last event's time and click_count 0, each window that was entered an EXITED;
//   - commits without their PRESENTED, answered or not, get it with their own serial and the
//     restore's time when the last commit of the restore is PRESENTED, or with time 0 when it is
//     refused, or at READY when the restore has none; those of the restore itself are not given
//     out;
//   - surfaces that no window shows and that are not the cursor become free.
// Every window counts as not visible until a VISIBILITY says otherwise; one that was not read
// yet is taken back. Waiting changes and those made from here on are remembered and are part of
// the restore. Cannot fail. Nothing happens when there is no connection.
void ws_client_lost(struct ws_client *client);
enum ws_client_state ws_client_state(const struct ws_client *client);

// One message from the server.
//   WS_ERR_NO_MEMORY, WS_ERR_LIMIT: not taken and nothing was done; give the same message again,
//     before any later one. LIMIT is when the program has WS_CLIENT_EVENTS_MAX events unread.
//   WS_ERR_OFFLINE: there is no connection.
//   Anything else but WS_OK: it was no message a server may send now, and the connection must be
//     closed.
// SURFACE_RELEASED and VISIBILITY for a number the client no longer knows can cross with its
// removal: they are dropped and are WS_OK. Events are always given out.
#define WS_CLIENT_EVENTS_MAX 4096u
enum ws_status ws_client_receive(struct ws_client *client, const void *bytes, size_t length);

// Requests the caller waits for: send, give the serial, and later take the answer, which is
// given once: a WINDOW_INFO for a QUERY_WINDOW that finds its window, else a REPLY. That of a
// CREATE_WINDOW has the new window as its value. The REPLY of a list is given only when all of
// its entries have come; they are notices with the request's serial, so a list is whole or
// failed. `window` is for QUERY_WINDOW; for LIST_WINDOWS it is 0 or 1, the `all` of the wire.
// WS_ERR_OFFLINE unless READY, and when the sending finds the server dead. Any other type is
// WS_ERR_INVALID. WS_ERR_LIMIT with WS_CLIENT_REQUESTS_MAX whose answers were not taken, and, as
// for all that is sent at once, with too many messages that the server has not answered. A caller
// that waits must take notices all the while: with WS_CLIENT_EVENTS_MAX events unread nothing
// behind them is received, its answer too.
#define WS_CLIENT_REQUESTS_MAX 512u
enum ws_status ws_client_request(struct ws_client *client, uint16_t type, ws_window_id window,
                                 uint32_t *serial); // CREATE_WINDOW, QUERY_WINDOW, LIST_*
bool ws_client_take_reply(struct ws_client *client, uint32_t serial, struct ws_message *out);

// What needs no waiting: remembered, sent when READY, and otherwise with the restore. One message
// of each kind is under way at a time; of the wishes made meanwhile the last is sent. The window
// must be the client's own, or 0: else WS_ERR_NOT_FOUND.
enum ws_status ws_client_set_key_window(struct ws_client *client, ws_window_id window);
enum ws_status ws_client_activate(struct ws_client *client, bool active);

// Adds one change to the waiting commit. A later SET for the same window replaces an
// earlier one of its kind (for SET_SURFACE the damage is joined when the surface is the
// same, and full when it is not); ORDERs are all kept, in order; DESTROY removes the
// window's waiting SETs and is kept. The checks are those of ws_scene_apply that need no
// other client's windows, and those of ws_wire.h for a COMMIT's surface: WS_ERR_NOT_FOUND
// for one not added, WS_ERR_INVALID for another size. An ORDER beside another client's
// window, or one that is gone, is remembered as in front of (ABOVE) or behind (BELOW) all of the
// client's own, so the true place may differ after a restart. WS_ERR_LIMIT past WS_WIRE_MAX_OPS:
// commit first. While the client is not READY nothing waits: a change is at once part of the
// restore, and there is no limit.
enum ws_status ws_client_change(struct ws_client *client, const struct ws_op *op);

// Sends the waiting changes as one commit. *serial is 0 when there was nothing to send or
// the client is not READY. WS_ERR_LIMIT, with the changes still waiting, while
// WS_CLIENT_COMMITS_MAX commits have no PRESENTED yet. When the server refuses a commit, the
// refusal is given out as a REPLY notice and no PRESENTED follows. The client's belief and the
// server's scene then differ, so the client half sends commits of its own that make the server's
// what all commits sent so far would have made it, without the changes still waiting: DESTROY for
// each window whose DESTROY was refused, every SET (surface 0 too), ORDER OUT for each window off
// the screen, and ORDER ABOVE 0 for the others, back to front. Their PRESENTED is not given out.
// When one of these is refused as well, a REPLY notice says so and they are sent again only with
// the next ws_client_commit.
#define WS_CLIENT_COMMITS_MAX 896u
enum ws_status ws_client_commit(struct ws_client *client, uint32_t *serial);

// What the client believes of its own window, waiting changes included, as macOS shows a
// program its own changes before the server has them: `client` is its own number and `pid` 0,
// and the bounds are told also before it was on screen. NULL for an unknown number. Valid until
// the next call that changes the client.
const struct ws_window_info *ws_client_window(const struct ws_client *client, ws_window_id window);

// Gives the surface a number and adds it. `memory`, not NULL, is the host's name for its memory. A
// surface may be drawn into while ws_client_surface_free says true: it is not the remembered
// cursor, no waiting change and no commit sent shows it in the end, and the server has let go of
// it after the last message that showed it. Each time a surface in use becomes free the program
// gets one SURFACE_RELEASED, also when it was never sent; one it has not read when the surface is
// used again is taken back. A free surface can be shown again. When the server refuses the
// ADD_SURFACE, the surface is taken from its windows, waiting changes included, and from the
// cursor, which becomes the arrow, and is forgotten; the REPLY notice has its number as the
// value. WS_ERR_INVALID for a size or row length ws_wire.h does not allow, WS_ERR_LIMIT past
// WS_SURFACES_MAX.
enum ws_status ws_client_add_surface(struct ws_client *client, void *memory, uint32_t width,
                                     uint32_t height, uint32_t row_bytes, uint32_t *surface);

// WS_ERR_INVALID while the surface is a window's contents, waiting changes included, or the
// cursor: replace it first. Otherwise its number is unknown from here on, forget_memory is
// called, and its REMOVE_SURFACE is sent, but not before the commit that takes it from its last
// window.
enum ws_status ws_client_remove_surface(struct ws_client *client, uint32_t surface);
bool ws_client_surface_free(const struct ws_client *client, uint32_t surface);

// Remembered and sent like the key window. The checks are those of ws_wire.h.
enum ws_status ws_client_set_cursor(struct ws_client *client, const struct ws_cursor *cursor);

// What came unasked, in order: EVENT, VISIBILITY, SURFACE_RELEASED, PRESENTED,
// DISPLAYS_CHANGED, the WINDOW_INFO and DISPLAY_INFO of lists, and a REPLY that is not WS_OK to
// something the client half sent by itself (ADD, SET_CURSOR, SET_KEY_WINDOW, ACTIVATE, COMMIT).
// One with the serial of a ws_client_commit is of that COMMIT, and its value is the index of the op
// at fault among those that were sent, so without the changes that later ones replaced. In any
// other the value is the surface for an ADD and else 0. Its REPLYs that are WS_OK are used and
// forgotten. Of VISIBILITY only the last for each window waits, of SURFACE_RELEASED the last for
// each surface, of DISPLAYS_CHANGED one, and of the refusals of SET_CURSOR, SET_KEY_WINDOW and
// ACTIVATE the last of each, at the end of the order.
bool ws_client_next_notice(struct ws_client *client, struct ws_message *out);

#endif
