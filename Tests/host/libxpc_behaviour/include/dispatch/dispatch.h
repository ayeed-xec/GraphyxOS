/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The part of libdispatch that libxpc uses; dispatch.c implements it. */

#ifndef DISPATCH_DISPATCH_H
#define DISPATCH_DISPATCH_H

#include <stdint.h>

typedef struct dispatch_object *dispatch_queue_t;
typedef struct dispatch_object *dispatch_semaphore_t;
typedef void (^dispatch_block_t)(void);
typedef void (*dispatch_function_t)(void *context);
typedef uint64_t dispatch_time_t;

#define DISPATCH_QUEUE_SERIAL ((void *)0)
#define DISPATCH_TIME_FOREVER (~0ull)

dispatch_queue_t dispatch_queue_create(const char *label, void *attributes);
void dispatch_set_target_queue(dispatch_queue_t queue, dispatch_queue_t target);
void dispatch_async_f(dispatch_queue_t queue, void *context, dispatch_function_t work);
dispatch_semaphore_t dispatch_semaphore_create(intptr_t value);
intptr_t dispatch_semaphore_signal(dispatch_semaphore_t semaphore);
intptr_t dispatch_semaphore_wait(dispatch_semaphore_t semaphore, dispatch_time_t timeout);
void dispatch_retain(struct dispatch_object *object);
void dispatch_release(struct dispatch_object *object);
dispatch_queue_t dispatch_get_main_queue(void);
_Noreturn void dispatch_main(void);

#endif
