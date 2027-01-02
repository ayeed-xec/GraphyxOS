// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A model of the part of xnu's ports, messages and memory entries that SkyLight's transport uses
// (ADR-655): rights with their references, one name for a port in a task, queue limits, port sets
// that take their ports in turn, notifications, guards, and memory that is really mapped, so that a
// read of what is not mapped is a fault. The rules are those of Kernel/xnu/osfmk/ipc. It has no
// threads: a test says which task runs. Nothing it does depends on anything but the calls.

#ifndef KERNEL_H
#define KERNEL_H

#include <mach/mach.h>

#include "IOSurfaceShared.h"

void kernel_start(void);
void kernel_stop(void); // everything goes; a CHECK fails for whatever the tests left

// ---- tasks: 0 is always there ----

int task_new(uint32_t pid, uint32_t version, uint32_t user);
void task_run(int task);        // whose calls follow
void task_end(int task);        // it dies
bool task_was_killed(int task); // by a guard exception; it goes on, for the test to say so

size_t task_names(int task);    // in use
size_t task_mappings(int task); // of memory
// A send right to a port of one task for another, as launchd would give it.
mach_port_t right_give(int from, mach_port_t name, int to);
size_t port_messages(int task, mach_port_t name); // in its queue

// ---- things a hostile program may have, as rights of the running task ----

mach_port_t object_new(uint32_t type); // a kernel object
mach_port_t memory_new(size_t size, bool file, bool purgeable);
mach_port_t memory_new_in_pieces(size_t size); // a region for each page of it

// An IOSurface that lives as long as its right or whoever looked it up. `info` has its layout, and
// its number is given here. It is full of `pixel`.
mach_port_t iosurface_new(struct IOSurfaceInfo *info, uint32_t pixel, bool purgeable);
size_t iosurface_count(void);

// ---- failures and time ----

extern long kernel_countdown; // the call that can fail and brings it to 0 does; negative: none
extern bool kernel_failed;    // one did
extern unsigned long kernel_misuses; // calls with names that are not there, and the like
extern unsigned long kernel_calls;

void time_pass(uint64_t ns);
uint64_t time_now(void); // ns

#endif
