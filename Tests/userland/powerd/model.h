// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The system around powerd, as system.c plays it: one thread, a clock of its own, and programs that
// exist by their process number alone. Objects are those of CoreFoundation's stand-in, those of XPC
// too. Anything that powerd does wrong with an object, a block or memory from a message stops the
// test.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Starts powerd: its main(), up to the point where it waits for messages.
void model_start(void);
// Calls a function where powerd takes its Mach messages, and then runs what it left to do.
void model_serve(void (*function)(void *), void *context);
// Runs what was put on queues.
void model_drain(void);
// Lets the clock go on, with the timers that are due.
void model_advance(uint64_t seconds);
// A process ends.
void model_process_ends(int pid);
// How many processes that have ended powerd still keeps something of.
size_t model_process_remains(void);

// A program's connection to powerd's XPC service. powerd hears of the second one when it ends.
void *model_connect(int pid, unsigned euid);
void model_send(void *connection, const void *message);
void model_disconnect(void *connection);
// The answer to the oldest question powerd asked a program; an error without a reply. False if
// there is no question.
bool model_answer(const void *reply);

// Whether the sender of a message has every entitlement, or none.
void model_entitle(bool all);
// What the kernel tells everybody who listens to the root domain.
void model_kernel_says(uint32_t message, void *argument);
// What it asks those that may object to sleep.
void model_kernel_asks(uint32_t message, long identifier);

// The object that stands for these bytes as a property list, or NULL. names.h has the strings that
// have a number.
const void *model_object(const uint8_t *from, size_t size);
size_t model_name(const char *name);
// The last object that powerd made a property list of, for an answer.
const void *model_last_list(void);

// The memory of a message: what comes with one, and what is still there.
uintptr_t model_memory(const void *bytes, size_t size);
size_t model_memory_live(void);

_Noreturn void model_stop(const char *why);
