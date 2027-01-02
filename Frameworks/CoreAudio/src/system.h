// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What the framework needs of the system below it: time, threads, and waiting. The tests have their
// own, whose clock they turn.

#ifndef SYSTEM_H
#define SYSTEM_H

#include <stdbool.h>
#include <stdint.h>

uint64_t system_now(void); // in ticks, those of mach_absolute_time
double system_ticks_per_second(void);
void system_wait_until(uint64_t ticks);

// A signal is never lost: who waits later goes on at once. Signalling takes no lock.
struct system_event {
    uintptr_t handle;
};
bool system_event_init(struct system_event *event);
void system_event_signal(struct system_event *event);
void system_event_wait(struct system_event *event);

// A thread that ends when its body returns. Nobody waits for that.
bool system_thread(const char *name, void (*body)(void *context), void *context);
bool system_same_thread(uint64_t thread); // whether that is the one that runs now
uint64_t system_this_thread(void);
// The thread that runs now has to do its work within `period` ticks, again and again.
void system_real_time(uint64_t period);

#endif
