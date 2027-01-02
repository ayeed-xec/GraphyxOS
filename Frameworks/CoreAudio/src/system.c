// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "system.h"

#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/semaphore.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <stdlib.h>

uint64_t system_now(void)
{
    return mach_absolute_time();
}

double system_ticks_per_second(void)
{
    mach_timebase_info_data_t info = {1, 1};
    mach_timebase_info(&info);
    return 1e9 * info.denom / info.numer;
}

void system_wait_until(uint64_t ticks)
{
    mach_wait_until(ticks);
}

bool system_event_init(struct system_event *event)
{
    semaphore_t semaphore = MACH_PORT_NULL;
    if (semaphore_create(mach_task_self(), &semaphore, SYNC_POLICY_FIFO, 0) != KERN_SUCCESS) {
        return false;
    }
    event->handle = semaphore;
    return true;
}

void system_event_signal(struct system_event *event)
{
    semaphore_signal((semaphore_t)event->handle);
}

void system_event_wait(struct system_event *event)
{
    while (semaphore_wait((semaphore_t)event->handle) == KERN_ABORTED) {
    }
}

struct start {
    const char *name;
    void (*body)(void *);
    void *context;
};

static void *begin(void *argument)
{
    const struct start start = *(struct start *)argument;
    free(argument);
    pthread_setname_np(start.name);
    start.body(start.context);
    return NULL;
}

bool system_thread(const char *name, void (*body)(void *context), void *context)
{
    struct start *start = malloc(sizeof *start);
    if (start == NULL) {
        return false;
    }
    *start = (struct start){name, body, context};
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    pthread_t thread;
    const int error = pthread_create(&thread, &attributes, begin, start);
    pthread_attr_destroy(&attributes);
    if (error != 0) {
        free(start);
    }
    return error == 0;
}

uint64_t system_this_thread(void)
{
    return (uintptr_t)pthread_self();
}

bool system_same_thread(uint64_t thread)
{
    return thread == system_this_thread();
}

void system_real_time(uint64_t period)
{
    const uint64_t most = UINT32_MAX / 2;
    const uint32_t ticks = (uint32_t)(period < most ? period : most);
    // Programs may use all of the time that they have; what the kernel sets aside for them is half.
    thread_time_constraint_policy_data_t policy = {
        .period = ticks, .computation = ticks / 2, .constraint = ticks, .preemptible = TRUE};
    const mach_port_t thread = pthread_mach_thread_np(pthread_self());
    thread_policy_set(thread, THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&policy,
                      THREAD_TIME_CONSTRAINT_POLICY_COUNT);
}
