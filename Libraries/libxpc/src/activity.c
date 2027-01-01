// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * XPC activities. launchd keeps their time and state (Docs/spec/launchd.md, "XPC
 * activities"); the handlers are here. One thread asks launchd for the next activity to
 * run, and each activity has a serial queue of its own on which its handler is called.
 */

#include <errno.h>
#include <mach/mach_init.h>
#include <time.h>
#include <xpc/activity.h>
#include <xpc/private.h>

#include "internal.h"
#include "transaction.h"

#define CONTROL_VERSION 1u
#define PAUSE_MIN_MS 10u
#define PAUSE_MAX_MS 10000u
#define TRIES 6 /* of a request that somebody waits for: 0.3 s at most */
#define NO_STATE (-1)
#define WORKER_TRIES 20 /* then launchd is not there: two minutes */

XPC_EXPORT const char *const XPC_ACTIVITY_INTERVAL = "Interval";
XPC_EXPORT const char *const XPC_ACTIVITY_REPEATING = "Repeating";
XPC_EXPORT const char *const XPC_ACTIVITY_DELAY = "Delay";
XPC_EXPORT const char *const XPC_ACTIVITY_GRACE_PERIOD = "GracePeriod";
XPC_EXPORT const char *const XPC_ACTIVITY_PRIORITY = "Priority";
XPC_EXPORT const char *const XPC_ACTIVITY_ALLOW_BATTERY = "AllowBattery";
XPC_EXPORT const char *const XPC_ACTIVITY_REQUIRE_SCREEN_SLEEP = "RequireScreenSleep";
XPC_EXPORT const char *const XPC_ACTIVITY_PREVENT_DEVICE_SLEEP = "PreventDeviceSleep";
XPC_EXPORT const char *const XPC_ACTIVITY_REQUIRE_BATTERY_LEVEL = "RequireBatteryLevel";
XPC_EXPORT const char *const XPC_ACTIVITY_REQUIRE_HDD_SPINNING = "RequireHDDSpinning";
XPC_EXPORT const char *const XPC_ACTIVITY_PRIORITY_MAINTENANCE = "Maintenance";
XPC_EXPORT const char *const XPC_ACTIVITY_PRIORITY_UTILITY = "Utility";

XPC_EXPORT const int64_t XPC_ACTIVITY_INTERVAL_1_MIN = 60;
XPC_EXPORT const int64_t XPC_ACTIVITY_INTERVAL_5_MIN = 5 * 60;
XPC_EXPORT const int64_t XPC_ACTIVITY_INTERVAL_15_MIN = 15 * 60;
XPC_EXPORT const int64_t XPC_ACTIVITY_INTERVAL_30_MIN = 30 * 60;
XPC_EXPORT const int64_t XPC_ACTIVITY_INTERVAL_1_HOUR = 60 * 60;
XPC_EXPORT const int64_t XPC_ACTIVITY_INTERVAL_4_HOURS = 4 * 60 * 60;
XPC_EXPORT const int64_t XPC_ACTIVITY_INTERVAL_8_HOURS = 8 * 60 * 60;
XPC_EXPORT const int64_t XPC_ACTIVITY_INTERVAL_1_DAY = 24 * 60 * 60;
XPC_EXPORT const int64_t XPC_ACTIVITY_INTERVAL_7_DAYS = 7 * 24 * 60 * 60;

/* Known by its address; nobody can free it. */
static struct _xpc_object_s check_in = {
    .type = XPC_TYPE_DICTIONARY,
    .refcount = XPC_IMMORTAL_REFCOUNT,
};
XPC_EXPORT const xpc_object_t XPC_ACTIVITY_CHECK_IN = &check_in;

/*
 * The state is in u.i64. The rest is a dictionary in reply_connection, which xpc_release
 * lets go of for an object of any type.
 */
static const struct _xpc_type_s activity_type = {"activity"};
#define KEY_IDENTIFIER "identifier"
#define KEY_SERIAL "serial"
#define KEY_CRITERIA "criteria"

struct registration {
    struct registration *next;
    struct registration *next_live;
    unsigned references; /* under the lock: the table's, and one for each call */
    uint64_t serial;
    char *identifier;
    xpc_activity_handler_t handler;
    dispatch_queue_t queue;
    xpc_object_t criteria; /* or NULL: it checks in, or has none */
    bool checks_in;
    bool pending; /* launchd has not heard of it yet */
};

/* Of one process: a child of fork makes its own. */
struct activities {
    uint32_t fork_generation;
    pthread_mutex_t lock;
    /*
     * Held for a look at the table and the request that follows from it, so that launchd
     * hears of a registration and its end in that order; and for a report that a run has
     * ended, so that it is not repeated when the next run has begun. Taken before the lock.
     */
    pthread_mutex_t order;
    struct registration *registrations;
    struct registration *live; /* these, and those that ended but have a call under way */
    uint64_t serial;
    uint64_t accepted; /* how many registrations launchd took */
    bool worker;
};

struct call {
    struct activities *all;
    struct registration *registration;
};

static struct activities *current;

static struct activities *activities_get(bool create)
{
    struct activities *all = __atomic_load_n(&current, __ATOMIC_ACQUIRE);
    struct activities *made;

    if (all != NULL && all->fork_generation == xpc_fork_generation()) {
        return all;
    }
    if (!create) {
        return NULL;
    }
    made = xpc_calloc(1, sizeof(*made));
    if (made == NULL) {
        return NULL;
    }
    made->fork_generation = xpc_fork_generation();
    pthread_mutex_init(&made->lock, NULL);
    pthread_mutex_init(&made->order, NULL);
    /* The parent's is left as it is: its locks may be held by threads that are not here. */
    if (!__atomic_compare_exchange_n(&current, &all, made, false, __ATOMIC_ACQ_REL,
                                     __ATOMIC_ACQUIRE)) {
        pthread_mutex_destroy(&made->lock);
        pthread_mutex_destroy(&made->order);
        free(made);
        return all;
    }
    return made;
}

/* ---- requests ---- */

static void pause_for(unsigned tries)
{
    unsigned ms = PAUSE_MIN_MS;

    while (tries-- > 0 && ms < PAUSE_MAX_MS) {
        ms *= 2;
    }
    ms = ms < PAUSE_MAX_MS ? ms : PAUSE_MAX_MS;
    nanosleep(&(struct timespec){ms / 1000, (long)(ms % 1000) * 1000000}, NULL);
}

/* NULL without memory for all of it, after some tries: a report has to arrive. */
static xpc_object_t request_create(const char *operation, const char *identifier, int64_t state)
{
    size_t count = 2 + (identifier != NULL) + (state != NO_STATE);

    for (unsigned tries = 0; tries < TRIES; tries++) {
        xpc_object_t request = xpc_dictionary_create(NULL, NULL, 0);

        if (request != NULL) {
            xpc_dictionary_set_uint64(request, "version", CONTROL_VERSION);
            xpc_dictionary_set_string(request, "op", operation);
            if (identifier != NULL) {
                xpc_dictionary_set_string(request, "identifier", identifier);
            }
            if (state != NO_STATE) {
                xpc_dictionary_set_uint64(request, "state", (uint64_t)state);
            }
            if (xpc_dictionary_get_count(request) == count) {
                return request;
            }
            xpc_release(request);
        }
        pause_for(tries);
    }
    return NULL;
}

/*
 * One exchange. *answered says that launchd itself gave the error. *reply is for
 * xpc_release, and NULL without an answer.
 */
static int send_once(xpc_object_t request, xpc_object_t *reply, bool *answered)
{
    xpc_pipe_t pipe = xpc_pipe_create_from_port(bootstrap_port, XPC_PIPE_INSIDE);
    xpc_object_t error = NULL;
    int result;

    *reply = NULL;
    *answered = false;
    if (pipe == NULL) {
        return ENOMEM;
    }
    result = xpc_pipe_routine(pipe, request, reply);
    xpc_release(pipe);
    if (result != 0) {
        return result;
    }
    error = xpc_dictionary_get_value(*reply, "error");
    if (error == NULL || xpc_get_type(error) != XPC_TYPE_INT64) {
        return EIO;
    }
    *answered = true;
    return (int)xpc_int64_get_value(error);
}

/*
 * A request that launchd may get twice: an answer can be lost, and memory can be short on
 * both sides. The answer is that of the last one.
 */
static int send_request(xpc_object_t request, xpc_object_t *reply)
{
    xpc_object_t answer = NULL;
    bool answered;
    int error = ENOMEM;

    for (unsigned tries = 0; request != NULL && tries < TRIES; tries++) {
        if (tries > 0) {
            pause_for(tries - 1);
        }
        error = send_once(request, &answer, &answered);
        if (answered && error != ENOMEM && error != EAGAIN) {
            break;
        }
        xpc_release(answer);
        answer = NULL;
    }
    if (reply != NULL) {
        *reply = answer;
    }
    else {
        xpc_release(answer);
    }
    return error;
}

static int report(const char *identifier, xpc_activity_state_t state)
{
    xpc_object_t request = request_create("activity-state", identifier, state);
    int error = send_request(request, NULL);

    xpc_release(request);
    return error;
}

/* ---- criteria ---- */

static uint64_t get_seconds(xpc_object_t criteria, const char *key, uint64_t missing)
{
    xpc_object_t value = xpc_dictionary_get_value(criteria, key);

    if (value != NULL && xpc_get_type(value) == XPC_TYPE_INT64) {
        int64_t seconds = xpc_int64_get_value(value);

        return seconds > 0 ? (uint64_t)seconds : 0;
    }
    if (value != NULL && xpc_get_type(value) == XPC_TYPE_UINT64) {
        return xpc_uint64_get_value(value);
    }
    return missing;
}

/*
 * What an interval implies, and what launchd has to log because it cannot see it. False
 * without memory for all of it.
 */
static bool put_criteria(xpc_object_t request, xpc_object_t criteria)
{
    const char *const unsupported[] = {
        XPC_ACTIVITY_ALLOW_BATTERY,        XPC_ACTIVITY_REQUIRE_SCREEN_SLEEP,
        XPC_ACTIVITY_PREVENT_DEVICE_SLEEP, XPC_ACTIVITY_REQUIRE_BATTERY_LEVEL,
        XPC_ACTIVITY_REQUIRE_HDD_SPINNING, XPC_ACTIVITY_PRIORITY,
    };
    uint64_t interval = get_seconds(criteria, XPC_ACTIVITY_INTERVAL, 0);
    xpc_object_t repeating = xpc_dictionary_get_value(criteria, XPC_ACTIVITY_REPEATING);
    size_t count = xpc_dictionary_get_count(request) + 4;
    uint64_t named = 0;

    xpc_dictionary_set_uint64(request, "interval", interval);
    xpc_dictionary_set_uint64(request, "delay",
                              get_seconds(criteria, XPC_ACTIVITY_DELAY, interval / 2));
    xpc_dictionary_set_uint64(request, "grace_period",
                              get_seconds(criteria, XPC_ACTIVITY_GRACE_PERIOD, interval / 2));
    xpc_dictionary_set_bool(request, "repeating",
                            repeating != NULL && xpc_get_type(repeating) == XPC_TYPE_BOOL
                                ? xpc_bool_get_value(repeating)
                                : interval != 0);
    for (size_t i = 0; i < sizeof(unsupported) / sizeof(unsupported[0]); i++) {
        if (xpc_dictionary_get_value(criteria, unsupported[i]) != NULL) {
            named |= 1u << i;
        }
    }
    if (named != 0) {
        xpc_dictionary_set_uint64(request, "unsupported", named);
        count++;
    }
    return xpc_dictionary_get_count(request) == count;
}

/* From launchd, which has only the times. */
static xpc_object_t get_criteria(xpc_object_t reply)
{
    xpc_object_t criteria = xpc_dictionary_create(NULL, NULL, 0);

    if (criteria != NULL) {
        uint64_t interval = xpc_dictionary_get_uint64(reply, "interval");

        if (interval != 0) {
            xpc_dictionary_set_int64(criteria, XPC_ACTIVITY_INTERVAL, (int64_t)interval);
        }
        xpc_dictionary_set_bool(criteria, XPC_ACTIVITY_REPEATING,
                                xpc_dictionary_get_bool(reply, "repeating"));
        xpc_dictionary_set_int64(criteria, XPC_ACTIVITY_DELAY,
                                 (int64_t)xpc_dictionary_get_uint64(reply, "delay"));
        xpc_dictionary_set_int64(criteria, XPC_ACTIVITY_GRACE_PERIOD,
                                 (int64_t)xpc_dictionary_get_uint64(reply, "grace_period"));
    }
    return criteria;
}

/* ---- registrations ---- */

/* The lock is held. */
static struct registration *find(struct activities *all, const char *identifier)
{
    struct registration *r = all->registrations;

    while (r != NULL && strcmp(r->identifier, identifier) != 0) {
        r = r->next;
    }
    return r;
}

static void release(struct activities *all, struct registration *r)
{
    bool last;

    pthread_mutex_lock(&all->lock);
    last = --r->references == 0;
    if (last) {
        struct registration **link = &all->live;

        while (*link != r) {
            link = &(*link)->next_live;
        }
        *link = r->next_live;
    }
    pthread_mutex_unlock(&all->lock);
    if (last) {
        /* Not under the lock: the handler's block can release anything. */
        Block_release(r->handler);
        if (r->queue != NULL) {
            dispatch_release(r->queue);
        }
        xpc_release(r->criteria);
        free(r->identifier);
        free(r);
    }
}

/* Takes it out of the table if it is there. */
static void drop(struct activities *all, struct registration *r)
{
    struct registration **link;
    bool found;

    pthread_mutex_lock(&all->lock);
    link = &all->registrations;
    while (*link != NULL && *link != r) {
        link = &(*link)->next;
    }
    found = *link != NULL;
    if (found) {
        *link = r->next;
    }
    pthread_mutex_unlock(&all->lock);
    if (found) {
        release(all, r);
    }
}

static struct registration *registration_create(const char *identifier, xpc_object_t criteria,
                                                xpc_activity_handler_t handler)
{
    struct registration *r = xpc_calloc(1, sizeof(*r));

    if (r == NULL) {
        return NULL;
    }
    r->identifier = xpc_strdup(identifier);
    r->queue = dispatch_queue_create("xpc.activity", DISPATCH_QUEUE_SERIAL);
    r->handler = Block_copy(handler);
    r->checks_in = criteria == XPC_ACTIVITY_CHECK_IN;
    r->criteria = r->checks_in ? NULL : xpc_copy(criteria);
    if (r->identifier == NULL || r->queue == NULL || r->handler == NULL ||
        (r->criteria == NULL && !r->checks_in)) {
        if (r->handler != NULL) {
            Block_release(r->handler);
        }
        if (r->queue != NULL) {
            dispatch_release(r->queue);
        }
        xpc_release(r->criteria);
        free(r->identifier);
        free(r);
        return NULL;
    }
    return r;
}

/*
 * With the lock held, for a new registration. One handler of an activity at a time, also when
 * the old one has said DONE, or its registration has ended, and it is still at work: the new
 * one waits in the same queue. Returns the queue that it does not need, or NULL.
 */
static dispatch_queue_t join(struct activities *all, struct registration *r)
{
    dispatch_queue_t unused = NULL;

    for (struct registration *other = all->live; other != NULL; other = other->next_live) {
        if (strcmp(other->identifier, r->identifier) == 0) {
            unused = r->queue;
            r->queue = other->queue;
            dispatch_retain(r->queue);
            break;
        }
    }
    r->next_live = all->live;
    all->live = r;
    return unused;
}

/* The call has a reference to the registration already. */
static bool call_later(struct activities *all, struct registration *r, dispatch_function_t work)
{
    struct call *call = xpc_calloc(1, sizeof(*call));

    if (call == NULL) {
        return false;
    }
    call->all = all;
    call->registration = r;
    dispatch_async_f(r->queue, call, work);
    return true;
}

/* ---- activity objects ---- */

static struct _xpc_object_s *object_of(xpc_activity_t activity)
{
    struct _xpc_object_s *object = activity;

    return object != NULL && object->type == &activity_type ? object : NULL;
}

static xpc_object_t object_create(struct activities *all, const struct registration *r,
                                  xpc_activity_state_t state)
{
    struct _xpc_object_s *object = xpc_object_alloc(&activity_type);

    if (object == NULL) {
        return NULL;
    }
    object->u.i64 = state;
    object->reply_connection = xpc_dictionary_create(NULL, NULL, 0);
    if (object->reply_connection == NULL) {
        xpc_release(object);
        return NULL;
    }
    xpc_dictionary_set_string(object->reply_connection, KEY_IDENTIFIER, r->identifier);
    xpc_dictionary_set_uint64(object->reply_connection, KEY_SERIAL, r->serial);
    pthread_mutex_lock(&all->lock);
    if (r->criteria != NULL) {
        xpc_dictionary_set_value(object->reply_connection, KEY_CRITERIA, r->criteria);
    }
    pthread_mutex_unlock(&all->lock);
    if (xpc_dictionary_get_string(object->reply_connection, KEY_IDENTIFIER) == NULL) {
        xpc_release(object);
        return NULL;
    }
    return object;
}

static const char *identifier_of(const struct _xpc_object_s *object)
{
    return xpc_dictionary_get_string(object->reply_connection, KEY_IDENTIFIER);
}

/* The registration that the object is of, with a reference, unless it has ended. */
static struct registration *registration_of(struct activities *all,
                                            const struct _xpc_object_s *object)
{
    struct registration *r;

    pthread_mutex_lock(&all->lock);
    r = find(all, identifier_of(object));
    if (r != NULL && r->serial == xpc_dictionary_get_uint64(object->reply_connection, KEY_SERIAL)) {
        r->references++;
    }
    else {
        r = NULL;
    }
    pthread_mutex_unlock(&all->lock);
    return r;
}

xpc_activity_state_t xpc_activity_get_state(xpc_activity_t activity)
{
    struct _xpc_object_s *object = object_of(activity);

    return object != NULL ? (xpc_activity_state_t)__atomic_load_n(&object->u.i64, __ATOMIC_ACQUIRE)
                          : XPC_ACTIVITY_STATE_DONE;
}

/*
 * After DONE, with the order held: one that does not repeat is gone from launchd, unless
 * it got new criteria or is about to get them.
 */
static void forget_if_gone(struct activities *all, struct registration *r)
{
    xpc_object_t request;
    bool pending;

    pthread_mutex_lock(&all->lock);
    pending = r->pending;
    pthread_mutex_unlock(&all->lock);
    if (pending) {
        return;
    }
    request = request_create("activity-state", r->identifier, NO_STATE);
    if (send_request(request, NULL) == ENOENT) {
        drop(all, r);
    }
    xpc_release(request);
}

bool xpc_activity_set_state(xpc_activity_t activity, xpc_activity_state_t state)
{
    struct activities *all = activities_get(false);
    struct _xpc_object_s *object = object_of(activity);
    struct registration *r;
    int64_t from = XPC_ACTIVITY_STATE_RUN;

    if (object == NULL || all == NULL || xpc_object_is_foreign(object) ||
        (state != XPC_ACTIVITY_STATE_DEFER && state != XPC_ACTIVITY_STATE_CONTINUE &&
         state != XPC_ACTIVITY_STATE_DONE)) {
        return false;
    }
    if (!__atomic_compare_exchange_n(&object->u.i64, &from, state, false, __ATOMIC_ACQ_REL,
                                     __ATOMIC_ACQUIRE)) {
        /* From CONTINUE it can only end. */
        if (from != XPC_ACTIVITY_STATE_CONTINUE || state == XPC_ACTIVITY_STATE_CONTINUE ||
            !__atomic_compare_exchange_n(&object->u.i64, &from, state, false, __ATOMIC_ACQ_REL,
                                         __ATOMIC_ACQUIRE)) {
            return false;
        }
    }
    pthread_mutex_lock(&all->order);
    r = registration_of(all, object);
    /* NULL: unregistered meanwhile, so launchd knows nothing of it any more. */
    if (r != NULL) {
        (void)report(r->identifier, state);
        if (state == XPC_ACTIVITY_STATE_DONE) {
            forget_if_gone(all, r);
        }
    }
    pthread_mutex_unlock(&all->order);
    if (r != NULL) {
        release(all, r);
    }
    if (state != XPC_ACTIVITY_STATE_CONTINUE) {
        /* Last: the process may end with it, and launchd knows by now. */
        xpc_message_let_go(object);
    }
    return true;
}

bool xpc_activity_should_defer(xpc_activity_t activity)
{
    struct _xpc_object_s *object = object_of(activity);
    xpc_object_t request;
    xpc_object_t reply;
    bool defer;

    if (object == NULL || xpc_object_is_foreign(object)) {
        return false;
    }
    request = request_create("activity-state", identifier_of(object), NO_STATE);
    defer = send_request(request, &reply) == 0 && reply != NULL &&
            xpc_dictionary_get_bool(reply, "defer");
    xpc_release(reply);
    xpc_release(request);
    return defer;
}

/* ---- calls of the handler ---- */

static void run(void *context)
{
    struct call *call = context;
    struct activities *all = call->all;
    struct registration *r = call->registration;
    xpc_object_t object;

    free(call);
    object = object_create(all, r, XPC_ACTIVITY_STATE_RUN);
    if (object == NULL) {
        (void)report(r->identifier, XPC_ACTIVITY_STATE_DEFER);
    }
    else {
        /* Until it is done or put off, also when the handler has returned. */
        xpc_message_hold(object);
        r->handler(object);
        /* A handler that said nothing else has done its work. */
        if (xpc_activity_get_state(object) == XPC_ACTIVITY_STATE_RUN) {
            (void)xpc_activity_set_state(object, XPC_ACTIVITY_STATE_DONE);
        }
        xpc_release(object);
    }
    release(all, r);
    xpc_transaction_end();
}

/* The registration of an activity that launchd gave, with a reference, or NULL. */
static struct registration *take(struct activities *all, const char *identifier)
{
    struct registration *r;

    /* A registration that ends right now tells launchd before this goes on. */
    pthread_mutex_lock(&all->order);
    pthread_mutex_lock(&all->lock);
    r = find(all, identifier);
    if (r != NULL) {
        r->references++;
    }
    pthread_mutex_unlock(&all->lock);
    pthread_mutex_unlock(&all->order);
    return r;
}

static void give_out(struct activities *all, const char *identifier)
{
    struct registration *r = take(all, identifier);

    /* An activity that has begun is work; run() ends this one. */
    xpc_transaction_begin();
    /* launchd gives the same one again until it has this, in case its answer was lost. */
    if (report(identifier, XPC_ACTIVITY_STATE_RUN) == 0 && r != NULL && call_later(all, r, run)) {
        return;
    }
    if (r != NULL) {
        release(all, r);
    }
    (void)report(identifier, XPC_ACTIVITY_STATE_DEFER);
    xpc_transaction_end();
}

/* Whether the thread may end: nothing was registered since it saw `accepted`. */
static bool worker_ends(struct activities *all, uint64_t accepted)
{
    bool ends;

    pthread_mutex_lock(&all->lock);
    ends = all->accepted == accepted;
    if (ends) {
        all->worker = false;
    }
    pthread_mutex_unlock(&all->lock);
    return ends;
}

static void *work(void *context)
{
    struct activities *all = context;
    unsigned failures = 0;

    for (;;) {
        xpc_object_t request = request_create("activity-next", NULL, NO_STATE);
        xpc_object_t reply = NULL;
        const char *identifier = NULL;
        uint64_t accepted;
        bool answered = false;
        int error = ENOMEM;

        pthread_mutex_lock(&all->lock);
        accepted = all->accepted;
        pthread_mutex_unlock(&all->lock);
        if (request != NULL) {
            error = send_once(request, &reply, &answered);
        }
        if (error == 0) {
            identifier = xpc_dictionary_get_string(reply, "identifier");
        }
        if (identifier != NULL) {
            failures = 0;
            give_out(all, identifier);
        }
        xpc_release(reply);
        xpc_release(request);
        if (identifier != NULL) {
            continue;
        }
        if ((answered && error == ENOENT) || failures == WORKER_TRIES) {
            if (worker_ends(all, accepted)) {
                return NULL;
            }
            failures = 0;
        }
        else {
            pause_for(failures++);
        }
    }
}

/* launchd has an activity of this process: somebody has to ask for it. */
static void accepted(struct activities *all)
{
    pthread_attr_t attributes;
    pthread_t thread;
    bool start;

    pthread_mutex_lock(&all->lock);
    all->accepted++;
    start = !all->worker;
    all->worker = true;
    pthread_mutex_unlock(&all->lock);
    if (!start) {
        return;
    }
    if (pthread_attr_init(&attributes) == 0) {
        (void)pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
        start = pthread_create(&thread, &attributes, work, all) != 0;
        pthread_attr_destroy(&attributes);
    }
    if (start) {
        /* The next registration tries again. */
        pthread_mutex_lock(&all->lock);
        all->worker = false;
        pthread_mutex_unlock(&all->lock);
    }
}

static int send_criteria(const char *identifier, xpc_object_t criteria, xpc_object_t *reply)
{
    xpc_object_t request = NULL;
    int error;

    for (unsigned tries = 0; tries < TRIES && request == NULL; tries++) {
        bool complete = false;

        request = request_create("activity-set", identifier, NO_STATE);
        if (request != NULL && criteria == NULL) {
            xpc_dictionary_set_bool(request, "check_in", true);
            complete = xpc_dictionary_get_bool(request, "check_in");
        }
        else if (request != NULL) {
            complete = put_criteria(request, criteria);
        }
        if (!complete) {
            xpc_release(request);
            request = NULL;
            pause_for(tries);
        }
    }
    error = send_request(request, reply);
    xpc_release(request);
    return error;
}

/* The first work on the queue of a registration, so no RUN comes before a CHECK_IN. */
static void begin(void *context)
{
    struct call *call = context;
    struct activities *all = call->all;
    struct registration *r = call->registration;
    xpc_object_t reply = NULL;
    xpc_object_t object;
    bool is_current;
    int error = 0;

    free(call);
    pthread_mutex_lock(&all->order);
    pthread_mutex_lock(&all->lock);
    is_current = find(all, r->identifier) == r;
    pthread_mutex_unlock(&all->lock);
    if (is_current) {
        error = send_criteria(r->identifier, r->criteria, &reply);
        pthread_mutex_lock(&all->lock);
        r->pending = false;
        pthread_mutex_unlock(&all->lock);
    }
    pthread_mutex_unlock(&all->order);
    if (is_current && error != 0 && !(r->checks_in && error == ENOENT)) {
        drop(all, r);
        is_current = false;
    }
    if (is_current && error == 0) {
        if (r->checks_in) {
            xpc_object_t criteria = get_criteria(reply);

            pthread_mutex_lock(&all->lock);
            r->criteria = criteria;
            pthread_mutex_unlock(&all->lock);
        }
        accepted(all);
    }
    xpc_release(reply);
    if (is_current && r->checks_in) {
        object = object_create(all, r, XPC_ACTIVITY_STATE_CHECK_IN);
        if (object != NULL) {
            r->handler(object);
            xpc_release(object);
        }
    }
    release(all, r);
    xpc_transaction_end();
}

/* ---- the rest of the interface ---- */

void xpc_activity_register(const char *identifier, xpc_object_t criteria,
                           xpc_activity_handler_t handler)
{
    struct activities *all = activities_get(true);
    struct registration **link;
    struct registration *old;
    struct registration *r;
    dispatch_queue_t unused;

    if (all == NULL || identifier == NULL || handler == NULL || criteria == NULL ||
        xpc_get_type(criteria) != XPC_TYPE_DICTIONARY) {
        return;
    }
    r = registration_create(identifier, criteria, handler);
    if (r == NULL) {
        return;
    }
    r->references = 2;
    r->pending = true;
    pthread_mutex_lock(&all->lock);
    unused = join(all, r);
    r->serial = ++all->serial;
    link = &all->registrations;
    while (*link != NULL && strcmp((*link)->identifier, identifier) != 0) {
        link = &(*link)->next;
    }
    old = *link;
    if (old != NULL) {
        /* For launchd it is the same activity: an object of the old one can still end it. */
        r->serial = old->serial;
        *link = old->next;
    }
    r->next = all->registrations;
    all->registrations = r;
    pthread_mutex_unlock(&all->lock);
    if (unused != NULL) {
        dispatch_release(unused);
    }
    if (old != NULL) {
        release(all, old);
    }
    /* Until launchd has heard of it: a process that ended before would lose it. */
    xpc_transaction_begin();
    if (!call_later(all, r, begin)) {
        drop(all, r);
        release(all, r);
        xpc_transaction_end();
    }
}

void xpc_activity_unregister(const char *identifier)
{
    struct activities *all = activities_get(false);
    struct registration *r = NULL;
    xpc_object_t request;

    if (identifier == NULL) {
        return;
    }
    if (all != NULL) {
        pthread_mutex_lock(&all->order);
        pthread_mutex_lock(&all->lock);
        r = find(all, identifier);
        if (r != NULL) {
            r->references++;
        }
        pthread_mutex_unlock(&all->lock);
        if (r != NULL) {
            drop(all, r);
        }
    }
    /* Also one that an earlier process of the job registered. */
    request = request_create("activity-unset", identifier, NO_STATE);
    (void)send_request(request, NULL);
    xpc_release(request);
    if (all != NULL) {
        pthread_mutex_unlock(&all->order);
    }
    if (r != NULL) {
        /* Not under a lock: this can end the handler's block. */
        release(all, r);
    }
}

xpc_object_t xpc_activity_copy_criteria(xpc_activity_t activity)
{
    struct activities *all = activities_get(false);
    struct _xpc_object_s *object = object_of(activity);
    struct registration *r;
    xpc_object_t criteria;
    xpc_object_t copy;

    if (object == NULL || all == NULL || xpc_object_is_foreign(object)) {
        return NULL;
    }
    if (xpc_activity_get_state(activity) == XPC_ACTIVITY_STATE_DONE) {
        r = registration_of(all, object);
        if (r == NULL) {
            return NULL;
        }
        release(all, r);
    }
    pthread_mutex_lock(&all->lock);
    criteria = xpc_retain(xpc_dictionary_get_value(object->reply_connection, KEY_CRITERIA));
    pthread_mutex_unlock(&all->lock);
    copy = criteria != NULL ? xpc_copy(criteria) : NULL;
    xpc_release(criteria);
    return copy;
}

void xpc_activity_set_criteria(xpc_activity_t activity, xpc_object_t criteria)
{
    struct activities *all = activities_get(false);
    struct _xpc_object_s *object = object_of(activity);
    struct registration *r;
    xpc_object_t copy;
    xpc_object_t old = NULL;

    if (object == NULL || all == NULL || xpc_object_is_foreign(object) || criteria == NULL ||
        criteria == XPC_ACTIVITY_CHECK_IN || xpc_get_type(criteria) != XPC_TYPE_DICTIONARY) {
        return;
    }
    copy = xpc_copy(criteria);
    if (copy == NULL) {
        return;
    }
    pthread_mutex_lock(&all->order);
    r = registration_of(all, object);
    if (r != NULL && send_criteria(r->identifier, copy, NULL) == 0) {
        pthread_mutex_lock(&all->lock);
        old = r->criteria;
        r->criteria = xpc_retain(copy);
        xpc_dictionary_set_value(object->reply_connection, KEY_CRITERIA, copy);
        pthread_mutex_unlock(&all->lock);
        accepted(all);
    }
    pthread_mutex_unlock(&all->order);
    xpc_release(old);
    if (r != NULL) {
        release(all, r);
    }
    xpc_release(copy);
}
