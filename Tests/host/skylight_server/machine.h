// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The machine around a window server, for the tests: clients' mailboxes, surfaces and displays
// with three buffers each. Everything the server does through its callbacks is checked against
// ws_server.h here, so that every test checks it. The picture of each frame can be compared with
// one drawn whole from what the server says of its windows.

#ifndef MACHINE_H
#define MACHINE_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "testing.h"
#include "ws_server.h"
#include "ws_shadow.h"

#define NOW_START UINT64_C(1000000000)
#define REFRESH_NS UINT64_C(16666666) // of 60 Hz
#define BACKGROUND 0xFF204060u
#define EPOCH 7u
#define BUFFERS 3u
#define SURFACES_MAX 12400u

struct mail {
    ws_client_id client;
    bool taken;
    struct ws_message message;
};

struct held_surface {
    ws_client_id client;
    struct ws_surface_info info;
    uint8_t *memory;
    bool shared; // the memory is the client's (peer_submit)
};

struct buffer {
    uint32_t *pixels; // of exactly the display's size
    uint64_t frame;   // the count of the frame in it, 0 for unknown contents
};

struct machine_display {
    struct ws_display display;
    struct buffer buffers[BUFFERS];
    uint32_t drawing;     // index + 1 between begin_frame and end_frame
    uint32_t last;        // index + 1 of the last frame's
    uint64_t frame_count; // successful ones
    uint64_t period;      // between two refreshes
    uint64_t next;        // the time of the next one
    uint64_t last_vsync;  // the last name end_frame was given
    uint64_t last_shown;
    uint64_t last_area; // pixels drawn in the last frame, in points
    uint64_t begun;
    uint64_t failed;
};

// What a test knows of a client beside what the server says.
#define PEERS_MAX 64u
struct peer {
    ws_client_id id; // 0 once it is disconnected
    struct ws_cursor cursor;
    uint32_t pid;
    uint32_t serial;
    uint8_t token[WS_WIRE_TOKEN_SIZE];
    long room;         // messages its mailbox still takes; negative: any number
    uint32_t requests; // that the server took
    uint32_t answers;
    uint32_t last_answer; // its serial
    uint32_t commits_done;
    uint32_t commits_presented;
    bool dead; // its next message is answered with WS_SEND_GONE
    bool told; // it was, so nothing more may come
    bool full; // it was told FULL, so nothing may come before writable
    // When there is one, what the server sends goes here and not to the mailbox.
    void (*wire)(void *context, const void *bytes, size_t length);
    void *wire_context;
};

// A COMMIT or SET_CURSOR whose REPLY has not come: what it does if it is accepted.
struct pending {
    ws_client_id client;
    uint32_t serial;
    bool is_cursor;
    struct ws_cursor cursor;
    struct ws_op *ops;
    size_t count;
};

struct contents { // what a window shows, as its commits said
    ws_window_id window;
    ws_client_id client;
    uint32_t surface;
};

struct machine {
    struct ws_server *server;
    uint32_t epoch;
    uint64_t now;
    struct mail *mail;
    size_t mail_count;
    size_t mail_capacity;
    struct held_surface *surfaces;
    size_t surface_count;
    size_t map_limit; // the largest surface the host maps, in bytes
    bool map_refuse;
    unsigned map_offset; // added to the address given
    bool map_null;
    uint8_t *offered; // the memory that comes with the ADD_SURFACE being received
    struct machine_display displays[WS_DISPLAYS_MAX];
    size_t display_count;
    unsigned buffers_busy; // begin_frame says no this many times
    bool forget_buffers;   // age 0 always
    bool buffers_in_turn;  // as a real display has them
    struct peer peers[PEERS_MAX];
    size_t peer_count;
    struct pending pending[1100];
    size_t pending_count;
    struct contents *contents;
    size_t contents_count;
    size_t contents_capacity;
    int32_t pointer_x;
    int32_t pointer_y;
    ws_client_id active; // by the events that were sent
    uint32_t active_number;
    struct peer *witness;
    void (*during)(void); // called while a frame is drawn
    bool unchecked;       // a client that is no peer may get mail that nobody keeps
};

extern struct machine M;

void machine_start(uint32_t epoch); // one display, 1, of 64 by 48 at 60 Hz
void machine_stop(void);            // nothing may be left mapped
void machine_restart(void);         // the server dies; a new one with the next epoch, no peers
void machine_config(struct ws_server_config *config, struct ws_server_host *host);
void machine_displays(const struct ws_display *displays, size_t count, enum ws_status expected);
enum ws_status machine_displays_try(const struct ws_display *displays, size_t count);
void seal_bytes(void *context, const uint8_t *bytes, size_t length,
                uint8_t out[WS_WIRE_TOKEN_SIZE]);

// The process of a pid as most tests have it: its version goes with it, and all have one user.
struct ws_program_id process(uint32_t pid);
struct peer *peer_connect(uint32_t pid); // connected only
struct peer *peer_connect_as(struct ws_program_id program);
struct peer *peer_ready(uint32_t pid);         // and greeted
void peer_reads(struct peer *peer, long room); // it has room for so many messages now
void peer_disconnect(struct peer *peer);

// Sends a request with the next serial, expects the server to take it, and returns its first
// answer, or a message of type 0 when none came.
struct ws_message ask(struct peer *peer, struct ws_message message);
enum ws_status ask_status(struct peer *peer, struct ws_message message); // of the REPLY
// A message as it is. `memory` comes with an ADD_SURFACE and is used as it is, not copied.
enum ws_status peer_submit(struct peer *peer, const void *bytes, size_t length, void *memory);
enum ws_status ask_raw(struct peer *peer, const struct ws_message *message);
struct ws_message answer_take(const struct peer *peer, uint32_t serial);
struct ws_message request(uint16_t type);

ws_window_id window_new(struct peer *peer, uint8_t ticket[WS_WIRE_TOKEN_SIZE]);
struct ws_message commit(struct peer *peer, const struct ws_op *ops, size_t count);
enum ws_status commit_ok(struct peer *peer, const struct ws_op *ops, size_t count);
struct ws_op op_bounds(ws_window_id window, int32_t x, int32_t y, int32_t width, int32_t height);
struct ws_op op_order(ws_window_id window, uint32_t place, ws_window_id relative);
struct ws_op op_level(ws_window_id window, int32_t level);
struct ws_op op_alpha(ws_window_id window, float alpha);
struct ws_op op_flags(ws_window_id window, uint32_t flags);
struct ws_op op_surface(ws_window_id window, uint32_t surface, uint32_t width, uint32_t height);
struct ws_op op_destroy(ws_window_id window);

enum ws_status surface_new(struct peer *peer, uint32_t surface, uint32_t width, uint32_t height,
                           uint32_t row_bytes);
void surface_fill(struct peer *peer, uint32_t surface, uint32_t pixel);
const struct ws_surface_info *surface_info(const struct peer *peer, uint32_t surface);
bool surface_held(const struct peer *peer, uint32_t surface);
// A window with contents of one colour, on screen in front.
ws_window_id window_shown(struct peer *peer, uint32_t surface, struct ws_rect bounds,
                          uint32_t pixel);

bool mail_take(const struct peer *peer, uint16_t type, struct ws_message *out); // the oldest
size_t mail_count(const struct peer *peer, uint16_t type);                      // 0: any type
void mail_drop(void);

void pointer(double x, double y);
void pointer_note(double x, double y); // the server took a pointer input of its own
void button(uint16_t number, bool down);

// Lets time go to the next refresh of a 60 Hz display: composes when the server asks, and reports
// every display's own refreshes.
void refresh(void);
// Every client reads its mail, all frames due are drawn, and then every display must show exactly
// what a whole drawing of the windows that LIST_WINDOWS gives does.
void picture_check(void);
enum ws_status cursor_set(struct peer *peer, struct ws_cursor cursor);
void cursor_try(struct peer *peer, struct ws_cursor cursor);
uint32_t pixel_at(uint32_t display, int32_t x, int32_t y); // of the last frame, in points

#endif
