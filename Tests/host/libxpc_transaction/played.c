/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "played.h"

#include "kernel.h"
#include "message.h"
#include "model.h"

#include <errno.h>
#include <libproc.h>
#include <os/object.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct shared *shared;
int working;
int taken;
int finished;

static int load(const int *value)
{
    return __atomic_load_n(value, __ATOMIC_ACQUIRE);
}

/* The process is over: nothing may have been at work. */
static _Noreturn void process_end(int *how, int status)
{
    __atomic_add_fetch(how, 1, __ATOMIC_RELAXED);
    if (load(&working) != 0 || load(&taken) != load(&finished)) {
        __atomic_add_fetch(&shared->cut_off, 1, __ATOMIC_RELAXED);
    }
    shared->end = clock_now();
    _exit(status);
}

void played_exit(int status)
{
    process_end(&shared->left, status);
}

/* ---- the kernel ---- */

static struct kernel_process self;
static pthread_mutex_t kernel_lock = PTHREAD_MUTEX_INITIALIZER;
static bool kill_due;
bool set_user_id;
int kernel_calls;
int kernel_repeats;
bool late_kill;
bool no_kill;
int pauses_broken;
int pauses;
void (*in_kernel)(void);

/* With the lock held, so that nothing happens between the decision and the end. */
static void deliver_kill(void)
{
    if (late_kill) {
        kill_due = true;
    }
    else if (!no_kill) {
        process_end(&shared->killed, 128 + SIGKILL);
    }
}

int proc_track_dirty(pid_t pid, uint32_t flags)
{
    bool kill;
    int error;

    if (pid != getpid()) {
        return EPERM;
    }
    pthread_mutex_lock(&kernel_lock);
    error = kernel_track(&self, flags, &kill);
    if (kill) {
        deliver_kill();
    }
    pthread_mutex_unlock(&kernel_lock);
    return error;
}

int proc_set_dirty(pid_t pid, bool dirty)
{
    void (*function)(void) = in_kernel;
    bool kill;
    int error;

    if (pid != getpid()) {
        return EPERM;
    }
    if (function != NULL) {
        in_kernel = NULL;
        function();
    }
    pthread_mutex_lock(&kernel_lock);
    kernel_calls++;
    error = kernel_set(&self, true, dirty, &kill);
    kernel_repeats += error == EALREADY;
    if (kill) {
        deliver_kill();
    }
    pthread_mutex_unlock(&kernel_lock);
    return error;
}

uint32_t kernel_flags(void)
{
    uint32_t flags;

    pthread_mutex_lock(&kernel_lock);
    flags = kernel_get(&self);
    pthread_mutex_unlock(&kernel_lock);
    return flags;
}

bool kernel_busy(void)
{
    return (kernel_flags() & PROC_DIRTY_IS_DIRTY) != 0;
}

int ask_to_end(void)
{
    int sig;

    pthread_mutex_lock(&kernel_lock);
    sig = kernel_terminate(&self);
    if (sig == SIGKILL) {
        deliver_kill();
    }
    pthread_mutex_unlock(&kernel_lock);
    return sig;
}

void memory_is_short(void)
{
    pthread_mutex_lock(&kernel_lock);
    if (kernel_kill_idle(&self)) {
        deliver_kill();
    }
    pthread_mutex_unlock(&kernel_lock);
}

void forget_kernel(void)
{
    kernel_new_proc(&self);
    pthread_mutex_init(&kernel_lock, NULL);
}

int issetugid(void)
{
    return set_user_id;
}

int played_nanosleep(const struct timespec *time, struct timespec *left)
{
    pauses++;
    if (pauses_broken > 0) {
        pauses_broken--;
        *left = *time;
        errno = EINTR;
        return -1;
    }
    if (kill_due) {
        process_end(&shared->killed, 128 + SIGKILL);
    }
    return 0;
}

/* ---- time ---- */

struct timer {
    uint64_t due;
    dispatch_function_t function;
    void *context;
};

static pthread_mutex_t clock_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t now = 1;
static struct timer timers[8];
static size_t timer_count;
int timers_set;

uint64_t clock_now(void)
{
    return __atomic_load_n(&now, __ATOMIC_ACQUIRE);
}

dispatch_time_t dispatch_time(dispatch_time_t when, int64_t delta)
{
    return (when == DISPATCH_TIME_NOW ? clock_now() : when) + (uint64_t)delta;
}

dispatch_queue_t dispatch_get_global_queue(intptr_t identifier, uintptr_t flags)
{
    (void)identifier;
    (void)flags;
    return NULL;
}

void dispatch_after_f(dispatch_time_t when, dispatch_queue_t queue, void *context,
                      dispatch_function_t work)
{
    (void)queue;
    pthread_mutex_lock(&clock_lock);
    if (timer_count == sizeof(timers) / sizeof(timers[0])) {
        abort();
    }
    timers[timer_count++] = (struct timer){when, work, context};
    __atomic_add_fetch(&timers_set, 1, __ATOMIC_ACQ_REL);
    pthread_mutex_unlock(&clock_lock);
}

void clock_advance(uint64_t ns)
{
    uint64_t end = clock_now() + ns;

    for (;;) {
        struct timer *first = NULL;
        struct timer due;

        pthread_mutex_lock(&clock_lock);
        for (size_t i = 0; i < timer_count; i++) {
            if (timers[i].due <= end && (first == NULL || timers[i].due < first->due)) {
                first = &timers[i];
            }
        }
        if (first == NULL) {
            __atomic_store_n(&now, end, __ATOMIC_RELEASE);
            pthread_mutex_unlock(&clock_lock);
            return;
        }
        due = *first;
        *first = timers[--timer_count];
        if (due.due > clock_now()) {
            __atomic_store_n(&now, due.due, __ATOMIC_RELEASE);
        }
        pthread_mutex_unlock(&clock_lock);
        due.function(due.context);
    }
}

/* ---- memory ---- */

static long fail_countdown;
static bool failed;
static long live;

void fail_at(long nth)
{
    __atomic_store_n(&failed, false, __ATOMIC_RELEASE);
    __atomic_store_n(&fail_countdown, nth, __ATOMIC_RELEASE);
}

bool has_failed(void)
{
    return __atomic_load_n(&failed, __ATOMIC_ACQUIRE);
}

long live_memory(void)
{
    return __atomic_load_n(&live, __ATOMIC_ACQUIRE);
}

static bool fails_now(void)
{
    if (__atomic_load_n(&fail_countdown, __ATOMIC_ACQUIRE) > 0 &&
        __atomic_sub_fetch(&fail_countdown, 1, __ATOMIC_ACQ_REL) == 0) {
        __atomic_store_n(&failed, true, __ATOMIC_RELEASE);
        return true;
    }
    return false;
}

static void *counted(void *memory)
{
    __atomic_add_fetch(&live, memory != NULL, __ATOMIC_RELAXED);
    return memory;
}

void *played_malloc(size_t size)
{
    return fails_now() ? NULL : counted(malloc(size));
}

void *played_calloc(size_t count, size_t size)
{
    return fails_now() ? NULL : counted(calloc(count, size));
}

void *played_realloc(void *memory, size_t size)
{
    if (fails_now()) {
        return NULL;
    }
    return memory == NULL ? counted(malloc(size)) : realloc(memory, size);
}

char *played_strdup(const char *string)
{
    return fails_now() ? NULL : counted(strdup(string));
}

void played_free(void *memory)
{
    __atomic_sub_fetch(&live, memory != NULL, __ATOMIC_RELAXED);
    free(memory);
}

/* ---- objects of libdispatch with a context ---- */

struct dispatch_object {
    int references;
    void *context;
    dispatch_function_t finalizer;
};

static int objects;

int live_objects(void)
{
    return __atomic_load_n(&objects, __ATOMIC_ACQUIRE);
}

struct dispatch_object *played_object_create(intptr_t value)
{
    struct dispatch_object *object = calloc(1, sizeof(*object));

    (void)value;
    object->references = 1;
    __atomic_add_fetch(&objects, 1, __ATOMIC_RELAXED);
    return object;
}

void dispatch_set_context(struct dispatch_object *object, void *context)
{
    object->context = context;
}

void *dispatch_get_context(struct dispatch_object *object)
{
    return object->context;
}

void dispatch_set_finalizer_f(struct dispatch_object *object, dispatch_function_t finalizer)
{
    object->finalizer = finalizer;
}

void *os_retain(void *object)
{
    __atomic_add_fetch(&((struct dispatch_object *)object)->references, 1, __ATOMIC_RELAXED);
    return object;
}

void os_release(void *object)
{
    struct dispatch_object *o = object;
    dispatch_function_t finalizer;
    void *context;

    if (__atomic_sub_fetch(&o->references, 1, __ATOMIC_ACQ_REL) != 0) {
        return;
    }
    finalizer = o->finalizer;
    context = o->context;
    free(o);
    __atomic_sub_fetch(&objects, 1, __ATOMIC_RELEASE);
    /* As _dispatch_dispose does: none without a context. */
    if (finalizer != NULL && context != NULL) {
        finalizer(context);
    }
}

/* ---- mach_msg ---- */

/*
 * The model of ports knows no MACH_RCV_LARGE. A message that a receive with it looks at waits
 * here, for this thread, which is the only one that reads the port. Until it is received for
 * good it counts as being in the port.
 */
static _Thread_local unsigned char waiting[XPC_RECEIVE_BUFFER] __attribute__((aligned(8)));
static _Thread_local bool is_waiting;

mach_msg_return_t played_mach_msg(mach_msg_header_t *message, mach_msg_option_t option,
                                  mach_msg_size_t send_size, mach_msg_size_t receive_limit,
                                  mach_port_t receive_name, mach_msg_timeout_t timeout,
                                  mach_port_t notify)
{
    mach_msg_header_t *header = (mach_msg_header_t *)(void *)waiting;

    if ((option & MACH_RCV_LARGE) != 0) {
        mach_msg_return_t kr = MACH_MSG_SUCCESS;

        if (!is_waiting) {
            memset(waiting, 0, sizeof(waiting));
            kr = mach_msg(header, option & ~MACH_RCV_LARGE, send_size, sizeof(waiting),
                          receive_name, timeout, notify);
        }
        is_waiting = kr == MACH_MSG_SUCCESS;
        if (is_waiting) {
            message->msgh_size = header->msgh_size;
        }
        return is_waiting ? MACH_RCV_TOO_LARGE : kr;
    }
    if (!is_waiting) {
        return mach_msg(message, option, send_size, receive_limit, receive_name, timeout, notify);
    }
    is_waiting = false;
    memcpy(message, waiting, sizeof(waiting));
    if (message->msgh_id == (mach_msg_id_t)XPC_MESSAGE_ID) {
        __atomic_add_fetch(&taken, 1, __ATOMIC_ACQ_REL);
    }
    return MACH_MSG_SUCCESS;
}
