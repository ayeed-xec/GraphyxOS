// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The client's end of the protocol without its transport: it gathers changes into
// commits, keeps what is needed to build everything again after the server restarts, and
// sorts what arrives. SkyLight's exported functions are written on top of it. It does not
// lock: the caller does. No call blocks or reads a clock.

#ifndef WS_CLIENT_H
#define WS_CLIENT_H

#include "../shared/ws_wire.h"

struct ws_client_host {
    void *context;
    // Sends one message whole. `memory` is not NULL only for ADD_SURFACE: it is what the
    // caller gave to ws_client_add_surface, and the right to it goes with the message. After
    // a restart it is sent again. false: the server is gone; ws_client_lost follows.
    bool (*send)(void *context, const void *bytes, size_t length, void *memory);
    // The client will not send this memory again; the host may let its right go.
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

struct ws_client *ws_client_create(const struct ws_client_host *host);
void ws_client_destroy(struct ws_client *client);

// The transport has a connection, the first or a later one: sends HELLO. The client keeps
// the token its last WELCOME carried and presents it with former_epoch and former_client in
// every HELLO after the first (ADR-401); its first HELLO has former_epoch 0 and an all-zero
// token. What follows WELCOME
// when there is something from before, in this order:
//   1. RESTORE_WINDOW for each window and ADD_SURFACE for each surface, never more than 256
//      without an answer. A window that is refused is forgotten and given as a WINDOW_INFO
//      notice with client 0. A refused surface is taken from its windows, which come back
//      without contents, and is given as a REPLY notice.
//   2. As many commits as WS_WIRE_MAX_OPS needs: every SET first, surfaces with full damage,
//      then the windows on screen back to front, each with ORDER ABOVE 0.
//   3. SET_KEY_WINDOW and SET_CURSOR as they last were: 0 when the key window was refused or
//      destroyed, the arrow when the cursor's surface was refused. Then ACTIVATE with 1 when
//      the last ws_client_activate since the loss asked for it or, without one, when the last
//      activation event given out was APP_ACTIVATED. An APP_ACTIVATED is not given out while
//      the last one given out was APP_ACTIVATED too. After ws_client_activate(false) in that
//      time no ACTIVATE is sent, and an APP_DEACTIVATED is given out if the last one was
//      APP_ACTIVATED.
//   4. READY, with a DISPLAYS_CHANGED notice.
// Changes made meanwhile are waiting changes and go with the next ws_client_commit.
enum ws_status ws_client_connected(struct ws_client *client);

// The connection died. So that the program is not left waiting:
//   - each ws_client_request without its whole answer gets a REPLY with WS_ERR_OFFLINE; a
//     COMMIT does not, see below;
//   - each button and key whose down was given out and whose up was not gets an up, at the last
//     place, with the last event's time and click_count 0, and each window that was entered
//     an EXITED;
//   - commits without their PRESENTED get it, with their own serial, when the last commit of
//     the restore is PRESENTED, or at READY when the restore has none; those of the restore
//     itself are not given out;
//   - surfaces that are no window's contents and not the cursor become free, with a
//     SURFACE_RELEASED; so does, later, one that is replaced before the restore has sent it.
// Every window counts as not visible until a VISIBILITY says otherwise. Changes made from
// here on are remembered and are part of the restore.
void ws_client_lost(struct ws_client *client);
enum ws_client_state ws_client_state(const struct ws_client *client);

// One message from the server. Not WS_OK: it was no message a server may send, and the
// connection must be closed. SURFACE_RELEASED and VISIBILITY for a number the client no longer
// knows can cross with its removal: they are dropped and are WS_OK. Events are always given
// out.
enum ws_status ws_client_receive(struct ws_client *client, const void *bytes, size_t length);

// Requests the caller waits for: send, give the serial, and later take the answer, which is
// given once: a REPLY or a WINDOW_INFO. The REPLY of a list is given only when all of its
// entries have come; they are notices with the request's serial, so a list is whole or
// failed. `window` is for QUERY_WINDOW; for LIST_WINDOWS it is 0 or 1, the `all` of the wire.
// WS_ERR_OFFLINE unless READY. Any other type is WS_ERR_INVALID.
enum ws_status ws_client_request(struct ws_client *client, uint16_t type, ws_window_id window,
                                 uint32_t *serial); // CREATE_WINDOW, QUERY_WINDOW, LIST_*
bool ws_client_take_reply(struct ws_client *client, uint32_t serial, struct ws_message *out);

// What needs no waiting: remembered, sent when READY, and otherwise with the restore. The
// window must be the client's own, or 0.
enum ws_status ws_client_set_key_window(struct ws_client *client, ws_window_id window);
enum ws_status ws_client_activate(struct ws_client *client, bool active);

// Adds one change to the waiting commit. A later SET for the same window replaces an
// earlier one of its kind (for SET_SURFACE the damage is joined when the surface is the
// same, and full when it is not); ORDERs are all kept, in order; DESTROY removes the
// window's waiting SETs and is kept. The checks are those of ws_scene_apply that need no
// other client's windows, and those of ws_wire.h for a COMMIT's surface: WS_ERR_NOT_FOUND
// for one not added, WS_ERR_INVALID for another size. An ORDER beside another client's
// window is remembered as in front of (ABOVE) or behind (BELOW) all of the client's own, so
// the true place may differ after a restart. A surface that leaves the waiting commit
// unsent, and that nothing else shows or was sent to show, is free at once and gets its
// SURFACE_RELEASED from the client half. WS_ERR_LIMIT past WS_WIRE_MAX_OPS: commit first.
enum ws_status ws_client_change(struct ws_client *client, const struct ws_op *op);

// Sends the waiting changes as one commit. *serial is 0 when there was nothing to send or
// the client is not READY. When the server refuses it, the refusal is given out as a REPLY
// notice, no PRESENTED follows, and a surface that only refused commits showed is free, with
// a SURFACE_RELEASED. The client's belief and the server's scene then differ, so the client
// half sends commits of its own, without the changes still waiting: DESTROY for each window
// whose DESTROY was refused, every SET as in step 2 of a restart (surface 0 too), ORDER OUT
// for each window off the screen, and ORDER ABOVE 0 for the others, back to front. Their
// PRESENTED is not given out. When one of these is refused as well, they are sent again only
// with the next ws_client_commit.
enum ws_status ws_client_commit(struct ws_client *client, uint32_t *serial);

// What the client believes of its own window, waiting changes included, as macOS shows a
// program its own changes before the server has them. NULL for an unknown number.
const struct ws_window_info *ws_client_window(const struct ws_client *client, ws_window_id window);

// Gives the surface a number and adds it. `memory` is the host's name for its memory. A surface
// may be drawn into while ws_client_surface_free says true: it is not the remembered cursor,
// no waiting change shows it, and no COMMIT or SET_CURSOR that shows it was sent whose release
// has not come. A SURFACE_RELEASED counts only when no COMMIT or SET_CURSOR that shows the
// surface was sent after its commit_serial; otherwise it is dropped, since the surface is in
// use again. When the server refuses the ADD_SURFACE, the surface is taken from its windows,
// waiting changes included, and from the cursor, which becomes the arrow.
enum ws_status ws_client_add_surface(struct ws_client *client, void *memory, uint32_t width,
                                     uint32_t height, uint32_t row_bytes, uint32_t *surface);

// WS_ERR_INVALID while the surface is a window's contents, waiting changes included, or the
// cursor: replace it first. Otherwise its REMOVE_SURFACE follows the next commit, or goes at
// once when no change waits, and then forget_memory is called.
enum ws_status ws_client_remove_surface(struct ws_client *client, uint32_t surface);
bool ws_client_surface_free(const struct ws_client *client, uint32_t surface);

// Remembered and sent like the key window.
enum ws_status ws_client_set_cursor(struct ws_client *client, const struct ws_cursor *cursor);

// What came unasked, in order: EVENT, VISIBILITY, SURFACE_RELEASED, PRESENTED,
// DISPLAYS_CHANGED, the WINDOW_INFO and DISPLAY_INFO of lists, and a REPLY that is not WS_OK to
// something the client half sent by itself (ADD, REMOVE, SET_CURSOR, SET_KEY_WINDOW,
// ACTIVATE, COMMIT). Its REPLYs that are WS_OK are used and forgotten.
bool ws_client_next_notice(struct ws_client *client, struct ws_message *out);

#endif
