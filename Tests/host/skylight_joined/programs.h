// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Programs with the client half, and a script that they play. They do not know what is between them
// and the server: on a host it is wires.c, and in a booted system Mach's ports
// (Tests/images/windowserver).

#ifndef PROGRAMS_H
#define PROGRAMS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ops.h"
#include "testing.h"
#include "ws_client.h"

#define PROGRAMS 2u
#define PROGRAM_WINDOWS 4u
#define PROGRAM_SURFACES 24u

struct program_surface {
    uint32_t number; // 0 for none
    uint32_t width;
    uint32_t height;
    void *memory; // the program's, that the server maps
    uint32_t *pixels;
};

struct program {
    uint32_t pid;
    struct ws_client *client;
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
    size_t restores;           // times it was READY again
    uint32_t offline;          // times it had no window because the server was gone
    struct ws_display display; // the main one, of the last list that was asked for
};

extern struct program P[PROGRAMS];

// ---- what the world of the test gives: wires.c, or the ports of a booted system ----

void programs_start(void); // both connected, nothing carried yet
void programs_stop(void);
void carry(void);   // until nothing is under way
void refresh(void); // time goes on to the next refresh of the display
void pointer(double x, double y);
void button(uint16_t number, bool down);
// Four bytes a pixel, no byte between the rows, all zero.
void *memory_new(uint32_t width, uint32_t height, uint32_t **pixels);
void memory_free(void *memory); // NULL is allowed
void trouble_over(void);        // whatever was to break has broken: what follows only looks
bool server_idle(void);         // no frame is due
uint64_t server_picture(void);  // the sum of the last frame
void server_check(const struct ws_cursor cursors[PROGRAMS]);

// ---- what programs do ----

#ifndef UNTIL_TURNS
#define UNTIL_TURNS 200
#endif
// Lets the machine go on until it is so. false, and a failure, when it takes too long.
#define UNTIL(condition)                                                                           \
    do {                                                                                           \
        bool so = false; /* asked once a turn, for asking may take the answer */                   \
        int turns = 0;                                                                             \
        for (carry(); !(so = (condition)) && turns < UNTIL_TURNS; turns++) {                       \
            refresh();                                                                             \
            carry();                                                                               \
        }                                                                                          \
        checks++;                                                                                  \
        if (!so)                                                                                   \
            check_failed(__FILE__, __LINE__, #condition);                                          \
    } while (0)

ws_window_id program_window(struct program *p);
// The most `offline` of any program since the caller set this to 0. Each time takes a server that
// ends, so it cannot be more than ended: a server that is never there must not pass.
extern uint32_t programs_offline;
struct program_surface *program_surface(struct program *p, uint32_t width, uint32_t height);
void program_surface_end(struct program *p, struct program_surface *surface);
void program_change(struct program *p, struct ws_op op);
void program_commit(struct program *p);
// Draws the next picture of a window into a surface that is free: `pixel` with a square of
// another colour that moves with `frame`. Only what changed is told as damage.
void program_draw(struct program *p, ws_window_id window, struct program_surface *pair[2],
                  uint32_t pixel, uint32_t frame);
void program_read(struct program *p); // its notices
void programs_forget(void);           // the last of their memory
uint64_t picture_sum(const uint32_t *pixels, size_t count);
bool all_ready(void);
bool all_ended(void); // no commit waits for its end

// Two programs play it. Whatever breaks on the way, it ends with this picture in every world.
uint64_t script_play(void);
#define SCRIPT_PICTURE UINT64_C(0x185AEA4B3760EC65)

#endif
