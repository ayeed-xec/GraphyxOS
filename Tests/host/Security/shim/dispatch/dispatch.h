/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef HOST_DISPATCH_H
#define HOST_DISPATCH_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef void (^dispatch_block_t)(void);
typedef long dispatch_once_t;
typedef struct queue *dispatch_queue_t;
typedef struct queue_attr *dispatch_queue_attr_t;
typedef struct source *dispatch_source_t;
typedef struct semaphore *dispatch_semaphore_t;
typedef struct data *dispatch_data_t;
typedef uint64_t dispatch_time_t;
typedef int dispatch_runloop_handle_t;
#define DISPATCH_TIME_FOREVER (~0ull)
#define DISPATCH_TIME_NOW 0ull
#define DISPATCH_APPLY_AUTO ((dispatch_queue_t)0)
#define DISPATCH_APPLY_CURRENT_ROOT_QUEUE ((dispatch_queue_t)0)
#define DISPATCH_QUEUE_SERIAL ((dispatch_queue_attr_t)0)
#define DISPATCH_QUEUE_CONCURRENT ((dispatch_queue_attr_t)0)
#define DISPATCH_QUEUE_OVERCOMMIT 2
#define DISPATCH_QUEUE_PRIORITY_DEFAULT 0
#define DISPATCH_QUEUE_PRIORITY_HIGH 2
#define DISPATCH_QUEUE_PRIORITY_LOW (-2)
#define DISPATCH_QUEUE_PRIORITY_BACKGROUND (-32768)
#define DISPATCH_EXPORT extern
#define DISPATCH_SOURCE_TYPE_TIMER 0
#define NSEC_PER_SEC 1000000000ull
static inline void dispatch_once(dispatch_once_t *once, void (^block)(void))
{
    if (!*once) {
        *once = -1;
        block();
    }
}
static inline void dispatch_sync(dispatch_queue_t queue, void (^block)(void))
{
    (void)queue;
    block();
}
static inline void dispatch_barrier_sync(dispatch_queue_t queue, void (^block)(void))
{
    (void)queue;
    block();
}
static inline void dispatch_apply(size_t count, dispatch_queue_t queue, void (^block)(size_t))
{
    (void)queue;
    for (size_t i = 0; i < count; i++)
        block(i);
}
dispatch_queue_t dispatch_queue_create(const char *, dispatch_queue_attr_t);
dispatch_queue_t dispatch_get_global_queue(long, unsigned long);
dispatch_queue_t dispatch_get_main_queue(void);
void dispatch_release(void *);
void dispatch_retain(void *);
void dispatch_resume(void *);
void dispatch_async(dispatch_queue_t, void (^)(void));
dispatch_semaphore_t dispatch_semaphore_create(long);
long dispatch_semaphore_wait(dispatch_semaphore_t, dispatch_time_t);
long dispatch_semaphore_signal(dispatch_semaphore_t);
dispatch_time_t dispatch_time(dispatch_time_t, int64_t);
dispatch_source_t dispatch_source_create(int, uintptr_t, unsigned long, dispatch_queue_t);
void dispatch_source_set_timer(dispatch_source_t, dispatch_time_t, uint64_t, uint64_t);
void dispatch_source_set_event_handler(dispatch_source_t, void (^)(void));
void dispatch_source_set_cancel_handler(dispatch_source_t, void (^)(void));
void dispatch_source_cancel(dispatch_source_t);
#endif
