/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the library's transactions rest on, played for one process: the kernel (kernel.c), time,
 * libdispatch's timers and objects, and mach_msg() with MACH_RCV_LARGE. run.sh compiles
 * transaction.c, and all of the library for its memory, with these names.
 */

#ifndef PLAYED_H
#define PLAYED_H

#include <mach/mach.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

/* Memory that a case's process shares with the one that waits for its end. */
struct shared {
    int checks;
    int failures;
    int killed;   /* by SIGKILL */
    int left;     /* by itself */
    int cut_off;  /* ends while something was at work */
    int handled;  /* messages */
    uint64_t end; /* the time then */
    int numbers[4];
};
extern struct shared *shared;

/* Work that no end may cut off: between a begin and its end. */
extern int working;
/* Messages that the library took from the service's port, and those a handler is done with. */
extern int taken;
extern int finished;

/* The kernel. */
extern bool set_user_id;
extern int kernel_calls;   /* of proc_set_dirty */
extern int kernel_repeats; /* of those, EALREADY */
extern bool late_kill;     /* SIGKILL waits for the next pause */
extern bool no_kill;       /* it never comes */
extern int pauses_broken;  /* so many pauses end early, by a signal */
extern int pauses;
extern void (*in_kernel)(void); /* called once in the middle of proc_set_dirty */
bool kernel_busy(void);
uint32_t kernel_flags(void);
/* What launchd does; the signal. */
int ask_to_end(void);
void memory_is_short(void);
void forget_kernel(void);

/* Time. */
uint64_t clock_now(void);
void clock_advance(uint64_t ns);
extern int timers_set;

/* Memory of the library: the nth allocation from now on fails, in any thread; 0 for none. */
void fail_at(long nth);
bool has_failed(void);
long live_memory(void);
int live_objects(void);

void *played_malloc(size_t size);
void *played_calloc(size_t count, size_t size);
void *played_realloc(void *memory, size_t size);
char *played_strdup(const char *string);
void played_free(void *memory);
_Noreturn void played_exit(int status);
int played_nanosleep(const struct timespec *time, struct timespec *left);
struct dispatch_object *played_object_create(intptr_t value);
mach_msg_return_t played_mach_msg(mach_msg_header_t *message, mach_msg_option_t option,
                                  mach_msg_size_t send_size, mach_msg_size_t receive_limit,
                                  mach_port_t receive_name, mach_msg_timeout_t timeout,
                                  mach_port_t notify);

#endif
