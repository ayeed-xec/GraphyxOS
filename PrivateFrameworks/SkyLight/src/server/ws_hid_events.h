// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What the kernel's event service of a HID device says: the queue that it shares with its one
// reader, and the events in it (Docs/spec/iohid.md, ADR-624). Nothing that is read is taken to be
// right before it was checked. No calls.

#ifndef WS_HID_EVENTS_H
#define WS_HID_EVENTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ---- the queue ----

struct ws_hid_queue {
    uint8_t *memory; // three numbers, size, head and tail, and then `size` bytes
    uint32_t size;
    // The kernel drops an event that has no room and does not say so. That happens only while the
    // queue is nearly full, and only the reader empties it: so it was more than half full at some
    // ws_hid_queue_take after the loss. The reader sets this to false when it has made good.
    bool crowded;
};

// false: the memory is too small for what it says of itself, or not aligned.
bool ws_hid_queue_init(struct ws_hid_queue *queue, void *memory, size_t mapped);

// Takes the oldest event: copies what fits into `out` and gives its whole length in *length.
// false: the queue is empty, and the kernel sends a message with the next event. Positions in the
// queue that make no sense empty it, as if all had been lost, and give a length of 0.
bool ws_hid_queue_take(struct ws_hid_queue *queue, void *out, size_t room, size_t *length);

// ---- an event ----

#define WS_HID_EVENT_BYTES 60u // of an event, all that is looked at

enum ws_hid_event_type {
    WS_HID_EVENT_OTHER, // one that the server has no use for
    WS_HID_EVENT_KEY,
    WS_HID_EVENT_POINTER,
    WS_HID_EVENT_SCROLL,
};

struct ws_hid_event {
    enum ws_hid_event_type type;
    uint64_t time;       // in units of mach_absolute_time
    uint16_t usage_page; // KEY
    uint16_t usage;
    bool down;
    bool absolute;    // POINTER: x and y are a place, from 0 to 1, and not a move
    uint32_t buttons; // POINTER: all that are down
    double x;         // POINTER and SCROLL
    double y;
};

// `length` is of what was copied. false: it is not an event, or too short for its type.
bool ws_hid_event_read(const void *bytes, size_t length, struct ws_hid_event *out);

#endif
