// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * Event streams. launchd keeps the subscriptions and the events that wait (Docs/spec/launchd.md,
 * "Event streams"); the handlers are here. Each stream that has a handler, and each publisher,
 * has a thread that asks launchd and is answered once; what the answer holds is handed to the
 * handler on its queue, and the thread asks again when the handler has returned. Each request
 * names the answer that the handler has taken in, the event by its id and the changes by their
 * serial: launchd gives the same answer again until it is named, so an answer that is lost on
 * its way is not lost, and nothing is handled that the handler did not see.
 */

#include <errno.h>
#include <mach/mach_init.h>
#include <time.h>
#include <xpc/events.h>
#include <xpc/private.h>
#include <xpc/transaction.h>

#include "internal.h"

#define CONTROL_VERSION 1u
#define PAUSE_MIN_MS 10u
#define PAUSE_MAX_MS 10000u
#define TRIES 6 /* of a request that somebody waits for: 0.3 s at most */
/*
 * Then launchd is not there: two minutes. Not for EAGAIN, with which launchd says that it is
 * there and has no place for the request now: that is asked again for as long as it lasts,
 * with the longest pause between.
 */
#define WORKER_TRIES 20
#define VALUE_MAX 4096u /* bytes of a descriptor or a payload, as sent */
#define VALUE_DEPTH 8u  /* containers in one another, the outer dictionary too */
#define BUCKETS_MIN 16u

/* Who is called for a stream. One may be replaced while an event is on its way to it. */
struct target {
    unsigned references; /* under the lock: the stream's, and one for a call */
    dispatch_queue_t queue;
    xpc_handler_t handler;
};

/* A stream that has a handler, as long as its thread asks. */
struct stream {
    struct stream *next;
    struct events *all;
    char *name;
    struct target *target; /* under the lock */
    bool renewed; /* under the lock: the target was replaced, and its thread has not seen it */
    dispatch_semaphore_t handled;
    /* The one call that is under way. */
    struct target *called;
    xpc_object_t event;
};

struct subscription {
    struct subscription *next;
    uint64_t token;
    uid_t uid;
    int asid;
};

/* There is no call that ends one: it lives as long as the process. */
struct _xpc_event_publisher_s {
    struct _xpc_event_publisher_s *next;
    uint32_t fork_generation;
    char *stream;
    pthread_mutex_t lock;
    /* Set before it is active, and not changed until its thread has ended. */
    dispatch_queue_t queue;
    xpc_event_publisher_handler_t handler;
    xpc_event_publisher_error_handler_t error_handler;
    dispatch_semaphore_t handled;
    /* The subscriptions that the handler knows, by token. Under the lock. */
    struct subscription **buckets;
    size_t bucket_count;
    size_t count;
    xpc_object_t reply; /* the answer whose changes are handed out */
    int error;
    uint32_t queued;
    bool limited; /* `queued` is to be sent when it becomes active */
    bool active;
    bool ended;   /* nothing more is asked */
    bool barrier; /* the handler was told of it */
};

/* Of one process: a child of fork makes its own. */
struct events {
    uint32_t fork_generation;
    pthread_mutex_t lock;
    struct stream *streams;
    struct _xpc_event_publisher_s *publishers; /* all that were made: none ends */
};

static struct events *current;

static struct events *events_get(bool create)
{
    struct events *all = __atomic_load_n(&current, __ATOMIC_ACQUIRE);
    struct events *made;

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
    /* The parent's is left as it is: its lock may be held by a thread that is not here. */
    if (!__atomic_compare_exchange_n(&current, &all, made, false, __ATOMIC_ACQ_REL,
                                     __ATOMIC_ACQUIRE)) {
        pthread_mutex_destroy(&made->lock);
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

/* NULL without memory for all of it. */
static xpc_object_t request_create(const char *operation, const char *stream)
{
    xpc_object_t request = xpc_dictionary_create(NULL, NULL, 0);

    if (request != NULL) {
        xpc_dictionary_set_uint64(request, "version", CONTROL_VERSION);
        xpc_dictionary_set_string(request, "op", operation);
        xpc_dictionary_set_string(request, "stream", stream);
        if (xpc_dictionary_get_count(request) == 3) {
            return request;
        }
        xpc_release(request);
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
 * A request that somebody waits for, and that launchd may get twice: an answer can be lost,
 * and memory can be short on both sides. The answer is that of the last one.
 */
static int send_request(xpc_object_t request)
{
    xpc_object_t answer = NULL;
    bool answered;
    int error = ENOMEM;

    for (unsigned tries = 0; request != NULL && tries < TRIES; tries++) {
        if (tries > 0) {
            pause_for(tries - 1);
        }
        error = send_once(request, &answer, &answered);
        xpc_release(answer);
        if (answered && error != ENOMEM && error != EAGAIN) {
            break;
        }
    }
    return error;
}

/* Whether launchd said no for good: asking again gets the same. */
static bool refused(bool answered, int error)
{
    return answered && error != ENOMEM && error != EAGAIN;
}

/* A number that launchd sent as either kind of integer. */
static bool get_number(xpc_object_t dictionary, const char *key, uint64_t *out)
{
    xpc_object_t value = xpc_dictionary_get_value(dictionary, key);

    if (value != NULL && xpc_get_type(value) == XPC_TYPE_UINT64) {
        *out = xpc_uint64_get_value(value);
        return true;
    }
    if (value != NULL && xpc_get_type(value) == XPC_TYPE_INT64) {
        *out = (uint64_t)xpc_int64_get_value(value);
        return true;
    }
    return false;
}

/* ---- plain values ---- */

/*
 * Adds the bytes of the value as the wire has it to *size. False for a value that launchd
 * does not take in a descriptor or a payload: one that is not plain, is too deep or too long.
 */
static bool plain_size(xpc_object_t value, unsigned depth, size_t *size)
{
    const struct _xpc_object_s *o = value;
    xpc_type_t type = o->type;
    bool length = false;
    size_t more;

    if (type == XPC_TYPE_NULL) {
        more = 0;
    }
    else if (type == XPC_TYPE_BOOL) {
        more = 1;
    }
    else if (type == XPC_TYPE_INT64 || type == XPC_TYPE_UINT64 || type == XPC_TYPE_DOUBLE ||
             type == XPC_TYPE_DATE) {
        more = 8;
    }
    else if (type == XPC_TYPE_STRING) {
        more = o->u.string.len;
        length = true;
    }
    else if (type == XPC_TYPE_DATA) {
        more = o->u.data.len;
        length = true;
    }
    else if (type == XPC_TYPE_UUID) {
        more = sizeof(o->u.uuid);
    }
    else if (type == XPC_TYPE_ARRAY || type == XPC_TYPE_DICTIONARY) {
        more = 4;
        if (depth == VALUE_DEPTH) {
            return false;
        }
    }
    else {
        /* A port, a descriptor of a file, shared memory, a connection, an endpoint. */
        return false;
    }
    /* A length can be near the end of size_t: it is looked at before it is added. */
    if (more > VALUE_MAX) {
        return false;
    }
    /* The tag is one byte, a length four. */
    more += 1 + (length ? 4 : 0);
    if (*size + more > VALUE_MAX) {
        return false;
    }
    *size += more;
    if (type == XPC_TYPE_ARRAY) {
        for (size_t i = 0; i < o->u.array.count; i++) {
            if (!plain_size(o->u.array.items[i], depth + 1, size)) {
                return false;
            }
        }
    }
    else if (type == XPC_TYPE_DICTIONARY) {
        for (size_t i = 0; i < o->u.dict.count; i++) {
            size_t key = strlen(o->u.dict.entries[i].key);

            if (key > VALUE_MAX || *size + 4 + key > VALUE_MAX) {
                return false;
            }
            *size += 4 + key;
            if (!plain_size(o->u.dict.entries[i].value, depth + 1, size)) {
                return false;
            }
        }
    }
    return true;
}

/* Whether it can be a descriptor or a payload. */
static bool is_plain(xpc_object_t dictionary)
{
    size_t size = 0;

    return dictionary != NULL && xpc_get_type(dictionary) == XPC_TYPE_DICTIONARY &&
           plain_size(dictionary, 0, &size);
}

/* ---- the subscriber ---- */

/* The lock is held. */
static struct stream *find(struct events *all, const char *name)
{
    struct stream *s = all->streams;

    while (s != NULL && strcmp(s->name, name) != 0) {
        s = s->next;
    }
    return s;
}

static struct target *target_create(dispatch_queue_t queue, xpc_handler_t handler)
{
    struct target *target = xpc_calloc(1, sizeof(*target));

    if (target == NULL) {
        return NULL;
    }
    target->references = 1;
    target->handler = Block_copy(handler);
    if (queue != NULL) {
        dispatch_retain(queue);
        target->queue = queue;
    }
    else {
        target->queue = dispatch_queue_create("xpc.events", DISPATCH_QUEUE_SERIAL);
    }
    if (target->handler == NULL || target->queue == NULL) {
        if (target->handler != NULL) {
            Block_release(target->handler);
        }
        if (target->queue != NULL) {
            dispatch_release(target->queue);
        }
        free(target);
        return NULL;
    }
    return target;
}

static void target_release(struct events *all, struct target *target)
{
    bool last;

    pthread_mutex_lock(&all->lock);
    last = --target->references == 0;
    pthread_mutex_unlock(&all->lock);
    if (last) {
        /* Not under the lock: the handler's block can release anything. */
        Block_release(target->handler);
        dispatch_release(target->queue);
        free(target);
    }
}

static void stream_free(struct stream *s)
{
    if (s->target != NULL) {
        target_release(s->all, s->target);
    }
    if (s->handled != NULL) {
        dispatch_release(s->handled);
    }
    free(s->name);
    free(s);
}

/* Takes it out of the table: the next handler of the stream begins anew. */
static void unlink_stream(struct stream *s)
{
    struct events *all = s->all;
    struct stream **link;

    pthread_mutex_lock(&all->lock);
    link = &all->streams;
    while (*link != s) {
        link = &(*link)->next;
    }
    *link = s->next;
    pthread_mutex_unlock(&all->lock);
}

/*
 * The thread of the stream ends. In one step with the look at the handler: one that was set
 * since the thread last looked is either seen here, and the thread goes on for it as a new
 * one would, or comes after this and makes a new stream. False when the thread goes on.
 */
static bool end_stream(struct stream *s)
{
    struct events *all = s->all;
    struct stream **link;

    pthread_mutex_lock(&all->lock);
    if (s->renewed) {
        s->renewed = false;
        pthread_mutex_unlock(&all->lock);
        return false;
    }
    link = &all->streams;
    while (*link != s) {
        link = &(*link)->next;
    }
    *link = s->next;
    pthread_mutex_unlock(&all->lock);
    return true;
}

/* On the handler's queue. */
static void call_handler(void *context)
{
    struct stream *s = context;
    dispatch_semaphore_t handled = s->handled;

    s->called->handler(s->event);
    xpc_release(s->event);
    target_release(s->all, s->called);
    xpc_transaction_end();
    /* Its thread goes on, and may let go of the stream. */
    dispatch_retain(handled);
    dispatch_semaphore_signal(handled);
    dispatch_release(handled);
}

/*
 * What the handler gets: the payload with the name of the entry, which the event is not
 * handed out without. It waits for the memory: launchd would only give the same event again.
 */
static xpc_object_t event_create(xpc_object_t reply, const char *name)
{
    xpc_object_t payload = xpc_dictionary_get_value(reply, "payload");
    xpc_object_t event;

    for (unsigned tries = 0;; tries++) {
        if (payload != NULL && xpc_get_type(payload) == XPC_TYPE_DICTIONARY) {
            event = xpc_retain(payload);
        }
        else {
            event = xpc_dictionary_create(NULL, NULL, 0);
        }
        if (event != NULL) {
            /* The entry's name, also when the publisher sent that key. */
            xpc_dictionary_set_string(event, XPC_EVENT_KEY_NAME, name);
            if (xpc_dictionary_get_string(event, XPC_EVENT_KEY_NAME) != NULL &&
                strcmp(xpc_dictionary_get_string(event, XPC_EVENT_KEY_NAME), name) == 0) {
                return event;
            }
            xpc_release(event);
        }
        pause_for(tries);
    }
}

/* Calls the handler with the event of the answer and waits until it has returned. */
static void hand_out(struct stream *s, xpc_object_t reply, const char *name)
{
    struct events *all = s->all;

    s->event = event_create(reply, name);
    pthread_mutex_lock(&all->lock);
    s->called = s->target;
    s->called->references++;
    pthread_mutex_unlock(&all->lock);
    /* An event in its handler is work. */
    xpc_transaction_begin();
    dispatch_async_f(s->called->queue, s, call_handler);
    dispatch_semaphore_wait(s->handled, DISPATCH_TIME_FOREVER);
}

/*
 * Whether the thread of a stream or of a publisher asks once more after a request that
 * failed, and pauses before it does.
 */
static bool try_again(bool answered, int error, unsigned *failures)
{
    if (refused(answered, error)) {
        return false;
    }
    if (*failures == WORKER_TRIES) {
        if (!answered || error != EAGAIN) {
            return false;
        }
        /* launchd is there: as long as it says so, with the longest pause. */
        --*failures;
    }
    pause_for((*failures)++);
    return true;
}

/* The thread of a stream. When it ends, the stream has no handler any more. */
static void *take(void *context)
{
    struct stream *s = context;
    unsigned failures = 0;
    uint64_t handled = 0; /* the id of the last event whose handler has returned */

    for (;;) {
        xpc_object_t request = request_create("events-take", s->name);
        xpc_object_t reply = NULL;
        const char *name = NULL;
        bool answered = false;
        int error = ENOMEM;
        uint64_t id = 0;

        /* Only this says that the event was handled; without it launchd gives it again. */
        if (request != NULL && handled != 0) {
            xpc_dictionary_set_uint64(request, "handled", handled);
            if (xpc_dictionary_get_count(request) != 4) {
                xpc_release(request);
                request = NULL;
            }
        }
        if (request != NULL) {
            error = send_once(request, &reply, &answered);
        }
        if (error == 0) {
            name = xpc_dictionary_get_string(reply, "name");
            /* An event without an id could never be said to be handled. */
            if (name == NULL || !get_number(reply, "id", &id) || id == 0) {
                name = NULL;
                error = EBADMSG;
                answered = false;
            }
        }
        if (name != NULL) {
            failures = 0;
            hand_out(s, reply, name);
            handled = id;
        }
        xpc_release(reply);
        xpc_release(request);
        if (name != NULL) {
            continue;
        }
        /* ECANCELED: another request of this process took the place of this one. */
        if (try_again(answered, error, &failures)) {
            continue;
        }
        if (end_stream(s)) {
            break;
        }
        /* A handler that was set meanwhile is asked for as by a new thread. */
        failures = 0;
    }
    stream_free(s);
    return NULL;
}

static bool start(void *(*function)(void *), void *context)
{
    pthread_attr_t attributes;
    pthread_t thread;
    bool started = false;

    if (pthread_attr_init(&attributes) == 0) {
        (void)pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
        started = pthread_create(&thread, &attributes, function, context) == 0;
        pthread_attr_destroy(&attributes);
    }
    return started;
}

void xpc_set_event_stream_handler(const char *stream, dispatch_queue_t queue, xpc_handler_t handler)
{
    struct events *all = events_get(true);
    struct target *target;
    struct target *old = NULL;
    struct stream *made;
    struct stream *s;

    if (all == NULL || stream == NULL || handler == NULL) {
        return;
    }
    target = target_create(queue, handler);
    made = xpc_calloc(1, sizeof(*made));
    if (made != NULL) {
        made->all = all;
        made->name = xpc_strdup(stream);
        made->handled = dispatch_semaphore_create(0);
    }
    if (target == NULL || made == NULL || made->name == NULL || made->handled == NULL) {
        if (target != NULL) {
            target_release(all, target);
        }
        if (made != NULL) {
            stream_free(made);
        }
        return;
    }
    pthread_mutex_lock(&all->lock);
    s = find(all, stream);
    if (s != NULL) {
        /* Its thread asks already: the next event goes to the new handler. */
        old = s->target;
        s->target = target;
        s->renewed = true;
    }
    else {
        made->target = target;
        made->next = all->streams;
        all->streams = made;
    }
    pthread_mutex_unlock(&all->lock);
    if (s != NULL) {
        target_release(all, old);
        stream_free(made);
    }
    else if (!start(take, made)) {
        unlink_stream(made);
        stream_free(made);
    }
}

void xpc_set_event(const char *stream, const char *name, xpc_object_t descriptor)
{
    xpc_object_t request;
    size_t count = 4 + (descriptor != NULL);

    /* What launchd would refuse is not sent. */
    if (stream == NULL || name == NULL || (descriptor != NULL && !is_plain(descriptor))) {
        return;
    }
    request = request_create("events-set", stream);
    if (request != NULL) {
        xpc_dictionary_set_string(request, "name", name);
        if (descriptor != NULL) {
            xpc_dictionary_set_value(request, "descriptor", descriptor);
        }
        if (xpc_dictionary_get_count(request) == count) {
            (void)send_request(request);
        }
    }
    xpc_release(request);
}

/* ---- the publisher ---- */

static size_t bucket_of(const struct _xpc_event_publisher_s *p, uint64_t token)
{
    /* Tokens count up: the multiplication spreads them. */
    return (size_t)((token * 0x9e3779b97f4a7c15ull) >> 32) & (p->bucket_count - 1);
}

/* The lock is held. */
static struct subscription **find_subscription(struct _xpc_event_publisher_s *p, uint64_t token)
{
    struct subscription **link;

    if (p->bucket_count == 0) {
        return NULL;
    }
    link = &p->buckets[bucket_of(p, token)];
    while (*link != NULL && (*link)->token != token) {
        link = &(*link)->next;
    }
    return *link != NULL ? link : NULL;
}

/* With the lock held: room for one more, as far as there is memory. */
static void grow(struct _xpc_event_publisher_s *p)
{
    size_t count = p->bucket_count != 0 ? p->bucket_count * 2 : BUCKETS_MIN;
    struct subscription **buckets;
    struct subscription **old = p->buckets;
    size_t old_count = p->bucket_count;

    if (p->count < p->bucket_count) {
        return;
    }
    buckets = xpc_calloc(count, sizeof(*buckets));
    if (buckets == NULL) {
        return;
    }
    p->buckets = buckets;
    p->bucket_count = count;
    for (size_t i = 0; i < old_count; i++) {
        while (old[i] != NULL) {
            struct subscription *subscription = old[i];
            struct subscription **to = &buckets[bucket_of(p, subscription->token)];

            old[i] = subscription->next;
            subscription->next = *to;
            *to = subscription;
        }
    }
    free(old);
}

/* Without memory the handler still hears of it, and nobody can ask who it is. */
static void remember(struct _xpc_event_publisher_s *p, uint64_t token, uid_t uid, int asid)
{
    struct subscription *made = xpc_calloc(1, sizeof(*made));
    struct subscription **link;

    pthread_mutex_lock(&p->lock);
    link = find_subscription(p, token);
    if (link != NULL) {
        (*link)->uid = uid;
        (*link)->asid = asid;
    }
    else if (made != NULL) {
        grow(p);
        if (p->bucket_count != 0) {
            link = &p->buckets[bucket_of(p, token)];
            made->token = token;
            made->uid = uid;
            made->asid = asid;
            made->next = *link;
            *link = made;
            p->count++;
            made = NULL;
        }
    }
    pthread_mutex_unlock(&p->lock);
    free(made);
}

static void forget(struct _xpc_event_publisher_s *p, uint64_t token)
{
    struct subscription *subscription = NULL;
    struct subscription **link;

    pthread_mutex_lock(&p->lock);
    link = find_subscription(p, token);
    if (link != NULL) {
        subscription = *link;
        *link = subscription->next;
        p->count--;
    }
    pthread_mutex_unlock(&p->lock);
    free(subscription);
}

static void change(struct _xpc_event_publisher_s *p, xpc_object_t entry)
{
    xpc_object_t add = xpc_dictionary_get_value(entry, "add");
    xpc_object_t descriptor = xpc_dictionary_get_value(entry, "descriptor");
    uint64_t token;
    uint64_t uid = (uid_t)-1;
    uint64_t asid = (uint64_t)-1;

    if (add == NULL || xpc_get_type(add) != XPC_TYPE_BOOL || !get_number(entry, "token", &token)) {
        return;
    }
    if (!xpc_bool_get_value(add)) {
        if (p->handler != NULL) {
            p->handler(XPC_EVENT_PUBLISHER_ACTION_REMOVE, token, NULL);
        }
        /* The handler could still ask whose it was. */
        forget(p, token);
        return;
    }
    if (descriptor == NULL || xpc_get_type(descriptor) != XPC_TYPE_DICTIONARY) {
        return;
    }
    /* One that launchd did not name is nobody, not root. */
    (void)get_number(entry, "uid", &uid);
    (void)get_number(entry, "asid", &asid);
    remember(p, token, (uid_t)uid, (int)asid);
    if (p->handler != NULL) {
        p->handler(XPC_EVENT_PUBLISHER_ACTION_ADD, token, descriptor);
    }
}

static void signal_handled(struct _xpc_event_publisher_s *p)
{
    dispatch_semaphore_t handled = p->handled;

    /* Its thread goes on, and may let go of the semaphore. */
    dispatch_retain(handled);
    dispatch_semaphore_signal(handled);
    dispatch_release(handled);
}

/* On the publisher's queue: the changes of one answer, in their order. */
static void call_changes(void *context)
{
    struct _xpc_event_publisher_s *p = context;
    xpc_object_t changes = xpc_dictionary_get_value(p->reply, "changes");

    if (changes != NULL && xpc_get_type(changes) == XPC_TYPE_ARRAY) {
        size_t count = xpc_array_get_count(changes);

        for (size_t i = 0; i < count; i++) {
            xpc_object_t entry = xpc_array_get_value(changes, i);

            if (entry != NULL && xpc_get_type(entry) == XPC_TYPE_DICTIONARY) {
                change(p, entry);
            }
        }
    }
    /* Once: what comes later is a change like any other. */
    if (xpc_dictionary_get_bool(p->reply, "barrier") && !p->barrier) {
        p->barrier = true;
        if (p->handler != NULL) {
            p->handler(XPC_EVENT_PUBLISHER_ACTION_INITIAL_BARRIER, 0, NULL);
        }
    }
    xpc_transaction_end();
    signal_handled(p);
}

static void call_error(void *context)
{
    struct _xpc_event_publisher_s *p = context;

    p->error_handler(p->error);
    signal_handled(p);
}

/* Whether the answer tells the publisher anything. */
static bool has_news(const struct _xpc_event_publisher_s *p, xpc_object_t reply)
{
    xpc_object_t changes = xpc_dictionary_get_value(reply, "changes");

    return (changes != NULL && xpc_get_type(changes) == XPC_TYPE_ARRAY &&
            xpc_array_get_count(changes) != 0) ||
           (xpc_dictionary_get_bool(reply, "barrier") && !p->barrier);
}

static void send_limit(const struct _xpc_event_publisher_s *p, uint32_t queued)
{
    xpc_object_t request = request_create("events-limit", p->stream);

    if (request != NULL) {
        xpc_dictionary_set_uint64(request, "queued", queued);
        if (xpc_dictionary_get_count(request) == 4) {
            (void)send_request(request);
        }
    }
    xpc_release(request);
}

/* Nothing more is asked: what the handlers kept alive is let go of. */
static void end(struct _xpc_event_publisher_s *p, int error)
{
    struct subscription **buckets;
    size_t bucket_count;

    pthread_mutex_lock(&p->lock);
    p->ended = true;
    p->error = error;
    buckets = p->buckets;
    bucket_count = p->bucket_count;
    p->buckets = NULL;
    p->bucket_count = 0;
    p->count = 0;
    pthread_mutex_unlock(&p->lock);
    for (size_t i = 0; i < bucket_count; i++) {
        while (buckets[i] != NULL) {
            struct subscription *subscription = buckets[i];

            buckets[i] = subscription->next;
            free(subscription);
        }
    }
    free(buckets);
    if (p->handler != NULL) {
        Block_release(p->handler);
    }
    if (p->error_handler != NULL) {
        Block_release(p->error_handler);
    }
    dispatch_release(p->queue);
    dispatch_release(p->handled);
    p->handler = NULL;
    p->error_handler = NULL;
    p->queue = NULL;
    p->handled = NULL;
}

/* The thread of a publisher. */
static void *publish(void *context)
{
    struct _xpc_event_publisher_s *p = context;
    unsigned failures = 0;
    uint64_t after = 0; /* the serial of the last answer that the handler has taken in */
    uint32_t queued;
    bool limited;
    int error;

    pthread_mutex_lock(&p->lock);
    limited = p->limited;
    queued = p->queued;
    pthread_mutex_unlock(&p->lock);
    if (limited) {
        send_limit(p, queued);
    }
    for (;;) {
        xpc_object_t request = request_create("events-next", p->stream);
        xpc_object_t reply = NULL;
        bool answered = false;
        uint64_t serial = 0;
        bool news;

        error = ENOMEM;
        /* Only this says that the changes were taken in; without it launchd gives them again. */
        if (request != NULL && after != 0) {
            xpc_dictionary_set_uint64(request, "after", after);
            if (xpc_dictionary_get_count(request) != 4) {
                xpc_release(request);
                request = NULL;
            }
        }
        if (request != NULL) {
            error = send_once(request, &reply, &answered);
        }
        /* Changes without a serial could never be said to be taken in. */
        news =
            error == 0 && has_news(p, reply) && get_number(reply, "serial", &serial) && serial != 0;
        if (news) {
            failures = 0;
            /* The changes are work until the handler has them. */
            xpc_transaction_begin();
            p->reply = reply;
            dispatch_async_f(p->queue, p, call_changes);
            dispatch_semaphore_wait(p->handled, DISPATCH_TIME_FOREVER);
            p->reply = NULL;
            after = serial;
        }
        else if (error == 0) {
            /* launchd keeps a request that it has nothing for: this is not its answer. */
            error = EBADMSG;
            answered = false;
        }
        xpc_release(reply);
        xpc_release(request);
        if (news) {
            continue;
        }
        if (!try_again(answered, error, &failures)) {
            break;
        }
    }
    /* ECANCELED: another request of this process took the place of this one. */
    if (error != ECANCELED && p->error_handler != NULL) {
        p->error = error;
        dispatch_async_f(p->queue, p, call_error);
        dispatch_semaphore_wait(p->handled, DISPATCH_TIME_FOREVER);
    }
    end(p, error);
    return NULL;
}

/* One of this process, or NULL. */
static struct _xpc_event_publisher_s *own(xpc_event_publisher_t publisher)
{
    if (publisher == NULL || publisher->fork_generation != xpc_fork_generation()) {
        return NULL;
    }
    return publisher;
}

xpc_event_publisher_t xpc_event_publisher_create(const char *stream, dispatch_queue_t queue)
{
    struct events *all = events_get(true);
    struct _xpc_event_publisher_s *p = xpc_calloc(1, sizeof(*p));

    /* It is never NULL: a publisher that cannot begin has nothing to go on with. */
    if (all == NULL || p == NULL) {
        abort();
    }
    p->fork_generation = xpc_fork_generation();
    p->stream = xpc_strdup(stream != NULL ? stream : "");
    p->handled = dispatch_semaphore_create(0);
    if (queue != NULL) {
        dispatch_retain(queue);
        p->queue = queue;
    }
    else {
        p->queue = dispatch_queue_create("xpc.events", DISPATCH_QUEUE_SERIAL);
    }
    if (p->stream == NULL || p->handled == NULL || p->queue == NULL) {
        abort();
    }
    pthread_mutex_init(&p->lock, NULL);
    pthread_mutex_lock(&all->lock);
    p->next = all->publishers;
    all->publishers = p;
    pthread_mutex_unlock(&all->lock);
    return p;
}

void xpc_event_publisher_set_handler(xpc_event_publisher_t publisher,
                                     xpc_event_publisher_handler_t handler)
{
    struct _xpc_event_publisher_s *p = own(publisher);
    xpc_event_publisher_handler_t copy;
    xpc_event_publisher_handler_t old = NULL;
    bool set;

    if (p == NULL) {
        return;
    }
    copy = handler != NULL ? Block_copy(handler) : NULL;
    pthread_mutex_lock(&p->lock);
    set = !p->active;
    if (set) {
        old = p->handler;
        p->handler = copy;
    }
    pthread_mutex_unlock(&p->lock);
    old = set ? old : copy;
    if (old != NULL) {
        Block_release(old);
    }
}

void xpc_event_publisher_set_error_handler(xpc_event_publisher_t publisher,
                                           xpc_event_publisher_error_handler_t handler)
{
    struct _xpc_event_publisher_s *p = own(publisher);
    xpc_event_publisher_error_handler_t copy;
    xpc_event_publisher_error_handler_t old = NULL;
    bool set;

    if (p == NULL) {
        return;
    }
    copy = handler != NULL ? Block_copy(handler) : NULL;
    pthread_mutex_lock(&p->lock);
    set = !p->active;
    if (set) {
        old = p->error_handler;
        p->error_handler = copy;
    }
    pthread_mutex_unlock(&p->lock);
    old = set ? old : copy;
    if (old != NULL) {
        Block_release(old);
    }
}

void xpc_event_publisher_set_throttling(xpc_event_publisher_t publisher, uint32_t queued)
{
    struct _xpc_event_publisher_s *p = own(publisher);
    bool active;

    if (p == NULL) {
        return;
    }
    pthread_mutex_lock(&p->lock);
    active = p->active;
    if (!active) {
        /* Its thread sends it first. */
        p->queued = queued;
        p->limited = true;
    }
    pthread_mutex_unlock(&p->lock);
    if (active) {
        send_limit(p, queued);
    }
}

void xpc_event_publisher_activate(xpc_event_publisher_t publisher)
{
    struct _xpc_event_publisher_s *p = own(publisher);
    bool begin;

    if (p == NULL) {
        return;
    }
    pthread_mutex_lock(&p->lock);
    begin = !p->active;
    p->active = true;
    pthread_mutex_unlock(&p->lock);
    if (begin && !start(publish, p)) {
        /* The next call tries again. */
        pthread_mutex_lock(&p->lock);
        p->active = false;
        pthread_mutex_unlock(&p->lock);
    }
}

int xpc_event_publisher_fire(xpc_event_publisher_t publisher, uint64_t event_token,
                             xpc_object_t payload)
{
    struct _xpc_event_publisher_s *p = own(publisher);
    xpc_object_t request;
    bool active;
    int error = ENOMEM;

    if (publisher == NULL || !is_plain(payload)) {
        return EINVAL;
    }
    if (p == NULL) {
        /* A child of the publisher's process is not the publisher. */
        return EPERM;
    }
    pthread_mutex_lock(&p->lock);
    active = p->active;
    pthread_mutex_unlock(&p->lock);
    if (!active) {
        /* It was told of no subscription yet. */
        return ESRCH;
    }
    /* In the caller's thread, which may be the handler's queue: the answer needs no queue. */
    request = request_create("events-fire", p->stream);
    if (request != NULL) {
        xpc_dictionary_set_uint64(request, "token", event_token);
        xpc_dictionary_set_value(request, "payload", payload);
        if (xpc_dictionary_get_count(request) == 5) {
            error = send_request(request);
        }
    }
    xpc_release(request);
    return error;
}

int xpc_event_publisher_fire_noboost(xpc_event_publisher_t publisher, uint64_t event_token,
                                     xpc_object_t payload)
{
    return xpc_event_publisher_fire(publisher, event_token, payload);
}

int xpc_event_publisher_get_subscriber_asid(xpc_event_publisher_t publisher, uint64_t event_token)
{
    struct _xpc_event_publisher_s *p = own(publisher);
    struct subscription **link;
    int asid = -1;

    if (p == NULL) {
        return -1;
    }
    pthread_mutex_lock(&p->lock);
    link = find_subscription(p, event_token);
    if (link != NULL) {
        asid = (*link)->asid;
    }
    pthread_mutex_unlock(&p->lock);
    return asid;
}

uid_t xpc_event_publisher_get_subscriber_uid(xpc_event_publisher_t publisher, uint64_t event_token)
{
    struct _xpc_event_publisher_s *p = own(publisher);
    struct subscription **link;
    uid_t uid = (uid_t)-1;

    if (p == NULL) {
        return (uid_t)-1;
    }
    pthread_mutex_lock(&p->lock);
    link = find_subscription(p, event_token);
    if (link != NULL) {
        uid = (*link)->uid;
    }
    pthread_mutex_unlock(&p->lock);
    return uid;
}
