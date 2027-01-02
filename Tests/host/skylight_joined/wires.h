// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The programs joined to the machine with the real server (machine.h) by wires that carry one
// message at a time. Before any message the server can die, or a program's connection can break.

#ifndef WIRES_H
#define WIRES_H

#include "machine.h"
#include "programs.h"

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

extern struct trouble trouble;
extern size_t carried;         // messages, both ways
extern size_t script_messages; // those of the last script, until its end

struct peer *program_peer(const struct program *p);

// The server dies and the next one starts, which no program knows of yet but that it has none.
void server_ends(void);
void program_returns(struct program *p); // it connects again
void carry_most(size_t messages);        // as carry, and it may stop before

#endif
