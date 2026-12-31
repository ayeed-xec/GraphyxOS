// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Programs with the client half, joined to the machine with the real server (machine.h) by wires
// that carry one message at a time. Before any message the server can die, or a program's
// connection can break.

#ifndef PROGRAMS_H
#define PROGRAMS_H

#include "machine.h"
#include "ws_client.h"

#define PROGRAMS 2u
#define PROGRAM_WINDOWS 4u
#define PROGRAM_SURFACES 24u

struct wire_message {
    uint8_t *bytes;
    size_t length;
    void *memory;
};

struct wire {
    struct wire_message *messages;
    size_t first;
    size_t count;
    size_t capacity;
};

struct program_surface {
    uint32_t number; // 0 for none
    uint32_t width;
    uint32_t height;
    uint32_t *pixels; // the program's memory, that the server maps
};

struct program {
    uint32_t pid;
    struct ws_client *client;
    struct peer *peer;
    struct wire out;
    struct wire in;
    ws_window_id windows[PROGRAM_WINDOWS];
    struct program_surface surfaces[PROGRAM_SURFACES];
    uint32_t *commits; // the serials of those that have no end yet
    size_t commit_count;
    size_t commit_capacity;
    // By the notices read.
    bool active;
    uint32_t downs; // buttons
    ws_window_id entered;
    size_t events;
    size_t clicks;
    size_t restores; // times it was READY again
    size_t forgotten;
};

enum fault {
    FAULT_NONE,
    FAULT_SERVER_DIES,
    FAULT_CONNECTION_BREAKS, // of one program, and the server knows
    FAULT_CONNECTION_STALE,  // the server still holds the old one when the program is back
    FAULT_TWICE,             // the server dies, and soon again
    FAULTS,
};

struct trouble {
    enum fault fault;
    size_t at;   // before the message with this number, from 1
    size_t also; // and this one, for FAULT_TWICE
};

extern struct program P[PROGRAMS];
extern struct trouble trouble;
extern size_t carried; // messages, both ways

void programs_start(void); // both connected, nothing carried yet
void programs_stop(void);
void carry(void); // until nothing is under way
// Lets the machine go on until it is so. false, and a failure, when it takes too long.
#define UNTIL(condition)                                                                           \
    do {                                                                                           \
        int turns = 0;                                                                             \
        for (carry(); !(condition) && turns < 200; turns++) {                                      \
            refresh();                                                                             \
            carry();                                                                               \
        }                                                                                          \
        CHECK(condition);                                                                          \
    } while (0)

ws_window_id program_window(struct program *p);
struct program_surface *program_surface(struct program *p, uint32_t width, uint32_t height);
void program_surface_end(struct program *p, struct program_surface *surface);
void program_change(struct program *p, struct ws_op op);
void program_commit(struct program *p);
// Draws the next picture of a window into a surface that is free: `pixel` with a square of
// another colour that moves with `frame`. Only what changed is told as damage.
void program_draw(struct program *p, ws_window_id window, struct program_surface *pair[2],
                  uint32_t pixel, uint32_t frame);
bool all_ready(void);
bool all_ended(void); // no commit waits for its end

#endif
