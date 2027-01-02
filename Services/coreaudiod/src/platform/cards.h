// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Where the cards come from. There is one of these for the drivers of the system, and one in
// Tests/images/audio that plays into nothing and looks at what it was given.

#ifndef CARDS_H
#define CARDS_H

#include <mach/mach.h>
#include <stdbool.h>

#include "control.h"

// Finds the cards that are there, and puts a port into `set` on which it hears of others.
void cards_begin(struct control *control, mach_port_t set);
// A message that came to a port which is neither the service's nor a program's. The caller ends it.
void cards_message(mach_msg_header_t *message);

// For struct control_calls.
bool cards_start(void *context, uint32_t card);
void cards_stop(void *context, uint32_t card);
bool cards_set(void *context, uint32_t card, double rate, uint32_t format,
               struct engine_card *changed);
void cards_lost(void *context, uint32_t card);

#endif
