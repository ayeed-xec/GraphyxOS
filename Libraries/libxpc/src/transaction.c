// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * Whether the process is busy (Docs/spec/launchd.md, "Transactions", ADR-432). The kernel is
 * told of the first transaction and of the last end, under the lock that also guards the
 * count: so it hears them in the order in which they happened, and a begin returns only when
 * the kernel knows. The process also leaves under that lock, which makes looking at the count
 * and leaving one step.
 */

#include "transaction.h"

#include <xpc/transaction.h>

/* The host model of the other suites has ports and queues, but no kernel that tracks. */
#if defined(__APPLE__) || __has_include(<os/object.h>)
#define HAVE_TRACKING 1
#include <errno.h>
#include <libproc.h>
#include <os/transaction_private.h>
#include <time.h>
#include <unistd.h>
#else
#define HAVE_TRACKING 0
#include <unistd.h>
#endif

static struct {
    pthread_mutex_t lock;
    size_t count;
    bool leaving; /* the process ends with its last transaction */
#if HAVE_TRACKING
    bool tracked; /* the kernel wants to know */
    bool busy;    /* and was told so */
    int64_t idle_ns;
    dispatch_time_t idle_end; /* when the process leaves if nothing begins */
    dispatch_time_t timer_end;
    bool timer; /* one is on its way, for timer_end */
#endif
} transactions = {.lock = PTHREAD_MUTEX_INITIALIZER};

/*
 * Not exit(): its handlers and destructors would run beside threads that go on, and wait for
 * ever if they begin a transaction. The system may end a process without a transaction by
 * SIGKILL at any time, so there is nothing in it that such handlers would have to save.
 */
static _Noreturn void leave(void)
{
    _exit(0);
}

#if HAVE_TRACKING

/*
 * EBUSY: the kernel has already ended this process while it was clean, and SIGKILL is on its
 * way. Work that starts now would be cut off, so nothing starts: whoever begins waits here, and
 * all others for the lock. Should the signal not come within a second, the process goes on and is
 * not tracked any more: one that hangs for ever would be worse.
 */
static void await_end(void)
{
    struct timespec left = {.tv_sec = 1};

    while (nanosleep(&left, &left) != 0 && errno == EINTR) {
    }
    transactions.tracked = false;
}

static void became_busy(void)
{
    int error;

    if (!transactions.tracked) {
        return;
    }
    error = proc_set_dirty(getpid(), true);
    transactions.busy = error == 0 || error == EALREADY;
    if (error == EBUSY) {
        await_end();
    }
    else if (error == EINVAL) {
        /* It is not tracked after all. */
        transactions.tracked = false;
    }
}

static void idle_check(void *context);

/* One timer at a time: under load it fires once in the idle time and is set again. */
static void set_timer(void)
{
    transactions.timer = true;
    transactions.timer_end = transactions.idle_end;
    dispatch_after_f(transactions.idle_end,
                     dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), NULL,
                     idle_check);
}

static void start_idle_time(void)
{
    if (transactions.idle_ns == 0) {
        return;
    }
    transactions.idle_end = dispatch_time(DISPATCH_TIME_NOW, transactions.idle_ns);
    if (!transactions.timer) {
        set_timer();
    }
}

static void idle_check(void *context)
{
    (void)context;
    pthread_mutex_lock(&transactions.lock);
    transactions.timer = false;
    if (transactions.count == 0) {
        if (transactions.timer_end == transactions.idle_end) {
            leave();
        }
        set_timer();
    }
    pthread_mutex_unlock(&transactions.lock);
}

static void became_idle(void)
{
    if (transactions.busy) {
        transactions.busy = false;
        /* Does not return when launchd has asked the process to end. */
        (void)proc_set_dirty(getpid(), false);
    }
    start_idle_time();
}

/* A decimal number and the character after it. */
static bool take_number(const char **cursor, char end, uint64_t limit, uint64_t *number)
{
    const char *c = *cursor;
    uint64_t value = 0;

    if (*c < '0' || *c > '9') {
        return false;
    }
    for (; *c >= '0' && *c <= '9'; c++) {
        value = value * 10 + (uint64_t)(*c - '0');
        if (value > limit) {
            return false;
        }
    }
    if (*c != end) {
        return false;
    }
    *cursor = c + (end != '\0');
    *number = value;
    return true;
}

void xpc_transaction_start(void)
{
    const char *value = getenv(XPC_TRANSACTIONS_VARIABLE);
    uint64_t pid;
    uint64_t flags;
    uint64_t seconds;

    /* Nobody may make a program with more rights than their own end early. */
    if (value == NULL || issetugid()) {
        return;
    }
    if (take_number(&value, ':', INT32_MAX, &pid) && take_number(&value, ':', UINT32_MAX, &flags) &&
        take_number(&value, '\0', INT64_MAX / NSEC_PER_SEC, &seconds) &&
        pid == (uint64_t)getpid()) {
        pthread_mutex_lock(&transactions.lock);
        transactions.tracked = flags != 0 && proc_track_dirty(getpid(), (uint32_t)flags) == 0;
        /* It runs from the first end of a transaction, or once the process can be asked. */
        transactions.idle_ns = (int64_t)(seconds * NSEC_PER_SEC);
        pthread_mutex_unlock(&transactions.lock);
    }
    (void)unsetenv(XPC_TRANSACTIONS_VARIABLE);
}

mach_msg_return_t xpc_transaction_receive(mach_msg_header_t *header, mach_msg_option_t options,
                                          mach_msg_size_t size, mach_port_t port,
                                          mach_msg_timeout_t timeout, bool *held)
{
    static bool listening;

    if (!__atomic_exchange_n(&listening, true, __ATOMIC_RELAXED)) {
        /* Not before: a program that takes long to start would never come to its messages. */
        pthread_mutex_lock(&transactions.lock);
        if (transactions.count == 0 && !transactions.timer) {
            start_idle_time();
        }
        pthread_mutex_unlock(&transactions.lock);
    }
    /* No message fits into a header with its trailer, and MACH_RCV_LARGE leaves it there. */
    mach_msg_return_t kr = mach_msg(header, options | MACH_RCV_LARGE, 0, sizeof(*header), port,
                                    timeout, MACH_PORT_NULL);

    *held = kr == MACH_RCV_TOO_LARGE;
    if (!*held) {
        return kr;
    }
    xpc_transaction_begin();
    return mach_msg(header, options, 0, size, port, 0, MACH_PORT_NULL);
}

/*
 * The object is one of libdispatch's own, so that os_release() and ARC work on it; its
 * finalizer ends the transaction. That runs on a queue, a moment after the release.
 */
static char no_description[] = "";

static void object_ended(void *context)
{
    if (context != no_description) {
        free(context);
    }
    xpc_transaction_end();
}

XPC_EXPORT os_transaction_t os_transaction_create(const char *description)
{
    dispatch_semaphore_t object = dispatch_semaphore_create(0);
    char *copy;

    if (object == NULL) {
        return NULL;
    }
    copy = xpc_strdup(description);
    xpc_transaction_begin();
    /* Without memory the transaction counts all the same. */
    dispatch_set_context(object, copy != NULL ? copy : no_description);
    dispatch_set_finalizer_f(object, object_ended);
    return (os_transaction_t)(void *)object;
}

XPC_EXPORT char *os_transaction_copy_description(os_transaction_t transaction)
{
    if (transaction == NULL) {
        return NULL;
    }
    return xpc_strdup(dispatch_get_context((dispatch_semaphore_t)(void *)transaction));
}

#else

static void became_busy(void) {}

static void became_idle(void) {}

void xpc_transaction_start(void) {}

mach_msg_return_t xpc_transaction_receive(mach_msg_header_t *header, mach_msg_option_t options,
                                          mach_msg_size_t size, mach_port_t port,
                                          mach_msg_timeout_t timeout, bool *held)
{
    *held = false;
    return mach_msg(header, options, 0, size, port, timeout, MACH_PORT_NULL);
}

#endif

void xpc_transaction_begin(void)
{
    pthread_mutex_lock(&transactions.lock);
    if (transactions.count++ == 0) {
        became_busy();
    }
    pthread_mutex_unlock(&transactions.lock);
}

/* One end too many is ignored. */
void xpc_transaction_end(void)
{
    pthread_mutex_lock(&transactions.lock);
    if (transactions.count != 0 && --transactions.count == 0) {
        if (transactions.leaving) {
            leave();
        }
        became_idle();
    }
    pthread_mutex_unlock(&transactions.lock);
}

void xpc_transaction_exit_clean(void)
{
    pthread_mutex_lock(&transactions.lock);
    transactions.leaving = true;
    if (transactions.count == 0) {
        leave();
    }
    pthread_mutex_unlock(&transactions.lock);
}

void xpc_transaction_fork_child(void)
{
    memset(&transactions, 0, sizeof(transactions));
    /* A thread that the child does not have may have held it. */
    pthread_mutex_init(&transactions.lock, NULL);
}

void xpc_message_hold(xpc_object_t message)
{
    __atomic_store_n(&xpc_message_begin, xpc_transaction_begin, __ATOMIC_RELEASE);
    __atomic_store_n(&xpc_message_end, xpc_transaction_end, __ATOMIC_RELEASE);
    xpc_transaction_begin();
    ((struct _xpc_object_s *)message)->message_flags |= XPC_MESSAGE_HELD;
}
