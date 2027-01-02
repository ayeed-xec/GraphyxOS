// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Who wants to hear of changes, and the thread that tells them.

#ifndef LISTENERS_H
#define LISTENERS_H

#include <CoreAudio/CoreAudio.h>
#include <stdbool.h>
#include <stddef.h>

// Makes the thread, the first time.
bool notices_begin(void);

// A message of the service that answers no question. It is copied. Any thread may call it.
void notices_take(const void *message, size_t size);
// The service was restarted, and everything may be another now.
void notices_restarted(void);
// A callback needed too long. The thread of the sound calls it, so it neither waits nor takes
// memory.
void notices_wake(void);
// Tells of everything that has come since. What the thread does when it is woken.
void notices_tell(void);

// NULL: our own thread. Otherwise listeners are called from that loop.
OSStatus notices_set_run_loop(const void *loop);
const void *notices_run_loop(void);

enum listener_kind {
    LISTENER_PROC,
    LISTENER_BLOCK,
    LISTENER_HARDWARE, // the three kinds from before there were objects
    LISTENER_DEVICE,
    LISTENER_STREAM,
};

struct listener {
    enum listener_kind kind;
    AudioObjectID object;
    AudioObjectPropertyAddress address; // may have wildcards
    const void *proc;                   // or the block
    void *data;
    dispatch_queue_t queue; // only of a block
};

OSStatus listeners_add(const struct listener *listener);
// With `any_data`, whatever the data is: the old functions did not ask for it.
OSStatus listeners_remove(const struct listener *listener, bool any_data);
void listeners_remove_all(void);

#endif
