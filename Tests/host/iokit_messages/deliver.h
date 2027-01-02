// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A message as it arrives, in memory of its own size, and who was called for it.
#pragma once

#include "messages.h"

struct call {
    int calls; // in all
    int kind;  // the number of arguments of a completion, 100 matching, 200 interest
    void *refcon;
    uint32_t object; // iterator or service
    uint32_t type;   // message type or result
    void *argument;
    uint32_t count;
    uint64_t args[16];
};
extern struct call called;

// The functions whose addresses a registration puts into the reference.
void on_matching(void *refcon, io_iterator_t iterator);
void on_interest(void *refcon, io_service_t service, uint32_t type, void *argument);
extern void *const completions[4]; // for 0, 1, 2 and more arguments

// Gives the task one right to each port the message names, as receiving it does, and delivers it.
// False if a right was left or given back twice.
bool deliver(const void *bytes, size_t size);
