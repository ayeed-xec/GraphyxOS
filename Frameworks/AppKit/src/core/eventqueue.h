/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

// The events that wait in the program: those the server sent and those the program posted,
// in one order. nextEventMatchingMask:untilDate:inMode:dequeue:, postEvent:atStart: and
// discardEventsMatchingMask:beforeEvent: are written on top of it.
// No global state, no clock, no system header beyond C11's. It does not lock: only the main
// thread has it, and postEvent:atStart: from another thread goes through the main run loop.
//
// Joining. When the newest event to arrive is still the last in the queue, and a new one from
// the server has the same type (a move, a drag or a scroll), window, button, modifiers and
// phases, they become one: with the new time, place, pressure and click count, the sum of
// the deltas, and the old number. This is the window server's own rule (ws_router.h), so a program
// that is behind sees the same as one whose events waited in the server. An event that has an
// object is never joined: somebody holds that object, and the program's own events stay as posted.

#ifndef APPKIT_CORE_EVENTQUEUE_H
#define APPKIT_CORE_EVENTQUEUE_H

#include "event.h"

#include <stdbool.h>
#include <stddef.h>

struct event_queue; // opaque

// `release` is called for the object of an event that the queue drops; never for one that
// was taken. It may call back into the queue, except to destroy it. NULL: nothing to do.
struct event_queue *event_queue_create(void (*release)(void *object)); // NULL: no memory
void event_queue_destroy(struct event_queue *queue);                   // NULL is allowed

// Makes sure that the next `count` posts cannot fail. The server part calls it before it
// takes events out of the connection, so that none, above all no button's up, is lost to
// a lack of memory: they stay in the connection. False: no memory, nothing changed.
bool event_queue_reserve(struct event_queue *queue, size_t count);

// Adds an event, last or first. The queue then owns the object. False, with the object still
// the caller's: no memory, or a type that is 0 or above EVENT_TYPE_MAX. An event that goes
// first is never joined.
bool event_queue_post(struct event_queue *queue, const struct event_record *event, bool first);

// Whether moves and drags are joined; they are at first (NSEvent.mouseCoalescingEnabled).
// Scrolling is joined in any case.
void event_queue_set_mouse_joining(struct event_queue *queue, bool joining);

// The first event whose type is in the mask, left in the queue, or NULL. The caller may give
// it an object, which the queue then owns. Valid until the queue is next changed.
struct event_record *event_queue_first(struct event_queue *queue, uint64_t mask);

// Takes that event out; its object is the caller's. *order, when not NULL, gets its place in
// the order of arrival, for event_queue_discard; never 0.
bool event_queue_take(struct event_queue *queue, uint64_t mask, struct event_record *event,
                      uint64_t *order);

// Drops every event whose type is in the mask and that arrived before the one with this
// order; 0 drops all that match. The time stamp does not serve here: a program may give its
// own events any time. Gives the number dropped.
size_t event_queue_discard(struct event_queue *queue, uint64_t mask, uint64_t order);

size_t event_queue_count(const struct event_queue *queue);

#endif
