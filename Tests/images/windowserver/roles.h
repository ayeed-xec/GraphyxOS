// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// One program, whose processes have parts to play. Process 1 (main.c) is what launchd is: it owns
// the service's port while no server has it, gives it to each new one, and gets it back from the
// kernel when that dies. It starts the others and ends them.

#ifndef ROLES_H
#define ROLES_H

#include <mach/mach.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "testing.h"

#define DISPLAY_WIDTH 64
#define DISPLAY_HEIGHT 48

// ---- to process 1, by the bootstrap port ----

#define CHECK_IN_ID 0x54530001

struct check_in {
    mach_msg_header_t header;
    uint32_t is_server;
};

struct check_in_reply { // two rights to receive for the server, to send for others
    mach_msg_header_t header;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t service;
    mach_msg_port_descriptor_t control;
    uint32_t epoch;
    uint32_t die_at; // the server ends itself before this turn, 0 for never
};

struct role {
    mach_port_t service;
    mach_port_t control;
    uint32_t epoch;
    uint32_t die_at;
};

struct role role_take(bool is_server);

// "Everything is drawn, and what comes now is compared." It answers when it will not end a server
// any more; one whose time to die has not come by then dies first.
#define TROUBLE_OVER_ID 0x54530003

// ---- to the server's control port: what is not the protocol's ----

#define CONTROL_ID 0x54530002

enum control_kind {
    CONTROL_POINTER = 1,
    CONTROL_BUTTON,
    CONTROL_ASK,
    CONTROL_END,
    CONTROL_MODE, // the display's size is to be x by y
    CONTROL_DIE,  // the server ends at once
    CONTROL_KEY,  // x is the key's code, y the modifiers then; `button` is 1 for a repeat
};

struct control {
    mach_msg_header_t header;
    uint32_t kind; // enum control_kind
    uint32_t button;
    uint32_t down;
    int32_t x;
    int32_t y;
    uint64_t time_ns;
};

struct state { // the answer to CONTROL_ASK
    mach_msg_header_t header;
    uint32_t epoch;
    uint32_t idle; // no frame is due
    uint32_t turns;
    uint32_t frames;
    uint32_t connections;
    uint32_t programs;
    uint32_t surfaces;
    uint32_t names; // rights of the server's task
    uint64_t mapped;
    uint64_t footprint; // bytes of the server's task
    uint64_t picture;
};

bool control_send(mach_port_t control, struct control what); // false: nobody takes it now
// false: no server answered in time.
bool state_ask(mach_port_t control, struct state *out, uint32_t milliseconds);

// ---- the parts ----

int server_main(void);
int display_server_main(void); // with the machine's display
int programs_main(void);       // plays the script once
int latency_main(void);
int display_single_main(void); // with whatever mode the display has
int display_modes_main(void);
int hostile_main(void);
int facts_main(void);  // what the transport takes the kernel to do
int victim_main(void); // sends to a kernel object, and must be ended for it
// The programs of the script, each with its connection, and nothing sent to the control port.
void programs_connect(void);
mach_port_t programs_control(void);
// The program stands still until the other one has its windows back from the next server.
void program_hold(size_t program);
// How they find the service: a send right to keep, or null. When this is NULL they ask process 1.
extern mach_port_t (*service_find)(void);
// A server's `seal`. Not a secret: what the tokens are worth is the epoch file's to test.
bool admits_all(uint32_t user);
void seal_plain(void *context, const uint8_t *bytes, size_t length, uint8_t out[32]);
uint32_t names_count(void);
uint64_t footprint(void);
// Waits until there is a message for a port or a port set, which stays there.
bool message_wait(mach_port_t port, uint32_t milliseconds);

// Where every second memory of a window comes from; NULL: from ws_port_memory_create as the others.
struct ws_port_memory;
extern struct ws_port_memory *(*memory_other)(uint32_t width, uint32_t height, uint32_t **pixels);
struct ws_port_memory *memory_of_surface(uint32_t width, uint32_t height, uint32_t **pixels);

#endif
