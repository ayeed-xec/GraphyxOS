// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A server for the client half, as simple as possible, and written from ws_wire.h alone. It
// answers when a test tells it to, refuses what a test tells it to, and else does what it is asked
// with plain lists. It checks what a client may never do, and what the program is told; and it
// keeps what the program wished (`wished`), so that the two can be compared.

#ifndef STAND_H
#define STAND_H

#include <stdlib.h>
#include <string.h>

#include "testing.h"
#include "ws_client.h"

#define FOREIGN 0x00FFFFF0u // a window of another client, that is always there

struct scene_window {
    ws_window_id id;
    struct ws_window_info info;
    uint32_t surface;
    bool was_shown; // on screen, now or before
};

struct scene {
    struct scene_window *windows; // in no order
    size_t count;
    size_t capacity;
    ws_window_id *order; // on screen, front to back
    size_t order_count;
};

struct scene_window *scene_find(const struct scene *scene, ws_window_id id);
void scene_add(struct scene *scene, ws_window_id id);
void scene_apply(struct scene *scene, const struct ws_op *op);
bool scene_same(const struct scene *a, const struct scene *b); // but for `client`
bool scene_shows(const struct scene *scene, uint32_t surface);
void scene_free(struct scene *scene);

struct sent {
    uint8_t *bytes;
    size_t length;
    void *memory;
    struct ws_message message;
};

struct stand_surface {
    uint32_t number;
    uint32_t width;
    uint32_t height;
    bool held;    // shown by an accepted message and not let go
    bool removed; // and still shown
};

struct owed { // a commit without its PRESENTED
    uint32_t serial;
};

struct stand {
    struct ws_client *client;
    // the server
    uint32_t epoch;
    uint32_t greeted; // the epoch of the last WELCOME
    ws_client_id number;
    uint32_t next_window;
    bool up;           // there is a connection
    long sends_left;   // until `send` fails; negative: never
    struct sent *sent; // since the last connection
    size_t sent_count;
    size_t sent_capacity;
    size_t answered; // of them
    struct scene scene;
    struct stand_surface *surfaces;
    size_t surface_count;
    size_t surface_capacity;
    struct ws_cursor cursor;
    ws_window_id key;
    bool active;
    uint32_t last_applied; // COMMIT or SET_CURSOR
    struct owed *owed;
    size_t owed_count;
    size_t owed_capacity;
    uint32_t next_event;
    bool refused; // something was: what follows from it may be refused as well
    size_t refusals;
    size_t displays; // that LIST_DISPLAYS gives

    // the program
    struct scene wished;
    struct ws_message *notices; // read, for the test to look at
    size_t notice_count;
    size_t notice_capacity;
    uint32_t *commits; // the serials of those that have no end yet
    size_t commit_count;
    size_t commit_capacity;
    uint32_t downs; // buttons 0..31 that are down, by the events read
    uint32_t keys;  // the same
    ws_window_id entered;
    bool told_active;
    uintptr_t next_memory;
    size_t memories; // accepted by the client
    size_t forgotten;
};

extern struct stand S;

void stand_start(void); // a client that is offline
void stand_stop(void);
void stand_connect(void);
void stand_ready(void);        // start, connect and answer
void stand_lose(bool restart); // the connection; with it the server, or not

// Answers the oldest message. A status that is not WS_OK refuses it. false: there was none.
bool stand_answer(enum ws_status status);
void stand_answer_all(void);
void stand_present(uint64_t time); // everything owed
bool stand_present_one(uint64_t time);
void stand_release(void); // every surface that nothing shows
enum ws_status stand_give(const struct ws_message *message);
enum ws_status stand_event(struct ws_event event); // with a number
void stand_settle(void); // commits, answers, presents, releases and reads until nothing is left

const struct ws_message *stand_sent(size_t back); // 0: the last one
size_t stand_open(void);

// The program.
void program_read(void);                                  // all notices
bool program_told(uint16_t type, struct ws_message *out); // takes the oldest read of this type
void program_forget(void);                                // what was read
ws_window_id program_window(void);
uint32_t program_surface(uint32_t width, uint32_t height);
enum ws_status program_change(struct ws_op op); // and remembers it as wished
uint32_t program_commit(void);
enum ws_status program_remove(uint32_t surface);

struct ws_op op_bounds(ws_window_id window, int32_t x, int32_t y, int32_t width, int32_t height);
struct ws_op op_order(ws_window_id window, uint32_t place, ws_window_id relative);
struct ws_op op_level(ws_window_id window, int32_t level);
struct ws_op op_alpha(ws_window_id window, float alpha);
struct ws_op op_flags(ws_window_id window, uint32_t flags);
struct ws_op op_destroy(ws_window_id window);
// With full damage; surface 0 for none.
struct ws_op op_surface(ws_window_id window, uint32_t surface, uint32_t width, uint32_t height);

#endif
