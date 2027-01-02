// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The programs that are connected, and what they say. All of it is the control thread's.

#ifndef PROGRAMS_H
#define PROGRAMS_H

#include <mach/mach.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "control.h"
#include "port.h"

// What to ask for in every receive: who sent it.
#define PROGRAMS_RECEIVE                                                                           \
    (MACH_RCV_MSG | MACH_RCV_TRAILER_TYPE(MACH_MSG_TRAILER_FORMAT_0) |                             \
     MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT))

// Ports of programs are put into `set`.
void programs_begin(struct control *control, mach_port_t set);

// A message to one of the names of the service, received with the options above. The caller ends it
// with mach_msg_destroy, here and below.
void programs_connect(mach_msg_header_t *message);
// A message to the port of a program. False when it is not one of those.
bool programs_message(mach_msg_header_t *message);

// For struct control_calls.
void programs_tell(void *context, uint32_t client, const void *message, size_t size);
void *programs_share(void *context, uint32_t client, uint32_t card, size_t size);
void programs_unshare(void *context, uint32_t client, uint32_t card, void *memory, size_t size);
struct audio_clock_page *programs_page(void *context, uint32_t card);
void programs_unpage(void *context, uint32_t card, struct audio_clock_page *page);

// Looks who is at the screen, and lets their programs be heard and nobody else's.
void programs_look(void);

#endif
