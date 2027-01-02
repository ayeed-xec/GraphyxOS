/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "side.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHANGES_MAX 64u /* in one answer */
#define QUEUE_MAX 64u   /* events that wait for the job */

struct subscription {
    struct subscription *next;
    uint64_t token;
    char *name;
    xpc_object_t descriptor;
    uint32_t uid;
    int32_t asid;
    bool own; /* the job's, by events-set */
};

struct event {
    struct event *next;
    uint64_t id;
    char *name;
    xpc_object_t payload;
};

struct stream {
    struct stream *next;
    char *name;
    struct subscription *subscriptions; /* the oldest first */
    /* For the publisher's process. */
    xpc_object_t changes; /* those it has not seen */
    xpc_object_t last;    /* the answer that it has not named yet, or NULL */
    uint64_t serial;      /* of the last answer with changes */
    bool barrier_due;
    bool barrier_always;
    bool nameless;
    int nothing[SIDE_OPS];
    uint64_t next_serial; /* of the events-next that may wait */
    uint64_t limit;
    /* For the subscriber's. */
    struct event *events;
    struct event **events_end;
    struct event *handed;
    unsigned queued;
    int again[SIDE_OPS]; /* answers that were given once more */
    uint64_t take_serial;
    int errors[SIDE_OPS];
    int counts[SIDE_OPS];
    enum side_op first;
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; /* launchd has one thread */
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static struct stream *streams;
static uint64_t tokens;
static uint64_t events;
static int waiting;
static int requests;
static int malformed;
static bool open;
static unsigned epoch; /* counts the launchds: a request that waited for an earlier one is lost */
static bool cancel_all;
static uint32_t own_uid;
static int32_t own_asid;

static const char *const names[SIDE_OPS] = {"events-next", "events-fire", "events-take",
                                            "events-set", "events-limit"};

static void *must(void *memory)
{
    if (memory == NULL) {
        abort();
    }
    return memory;
}

/* The lock is held. */
static struct stream *stream_of(const char *name)
{
    struct stream *s = streams;

    while (s != NULL && strcmp(s->name, name) != 0) {
        s = s->next;
    }
    if (s == NULL) {
        s = must(calloc(1, sizeof(*s)));
        s->name = must(strdup(name));
        s->changes = must(xpc_array_create_empty());
        s->barrier_due = true;
        s->events_end = &s->events;
        s->first = SIDE_OPS;
        s->next = streams;
        streams = s;
    }
    return s;
}

static void event_free(struct event *event)
{
    if (event != NULL) {
        xpc_release(event->payload);
        free(event->name);
        free(event);
    }
}

static void subscription_free(struct subscription *subscription)
{
    xpc_release(subscription->descriptor);
    free(subscription->name);
    free(subscription);
}

void side_begin(void)
{
    pthread_mutex_lock(&lock);
    tokens = 0;
    waiting = 0;
    requests = 0;
    malformed = 0;
    cancel_all = false;
    own_uid = 501;
    own_asid = 100007;
    open = true;
    pthread_mutex_unlock(&lock);
}

int side_end(void)
{
    int left;

    pthread_mutex_lock(&lock);
    open = false;
    epoch++;
    pthread_cond_broadcast(&changed);
    left = (waiting != 0) + (malformed != 0);
    if (left != 0) {
        printf("side.c: %d requests wait, %d were malformed\n", waiting, malformed);
    }
    while (streams != NULL) {
        struct stream *s = streams;

        streams = s->next;
        while (s->subscriptions != NULL) {
            struct subscription *subscription = s->subscriptions;

            s->subscriptions = subscription->next;
            subscription_free(subscription);
        }
        while (s->events != NULL) {
            struct event *event = s->events;

            s->events = event->next;
            event_free(event);
        }
        event_free(s->handed);
        xpc_release(s->changes);
        xpc_release(s->last);
        free(s->name);
        free(s);
    }
    pthread_mutex_unlock(&lock);
    return left;
}

void side_forked(void)
{
    pthread_mutex_init(&lock, NULL);
    pthread_cond_init(&changed, NULL);
    waiting = 0;
}

void side_own(uint32_t uid, int32_t asid)
{
    pthread_mutex_lock(&lock);
    own_uid = uid;
    own_asid = asid;
    pthread_mutex_unlock(&lock);
}

void side_cancel_all(void)
{
    pthread_mutex_lock(&lock);
    cancel_all = true;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
}

void side_close(void)
{
    pthread_mutex_lock(&lock);
    open = false;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
}

int side_waiting(void)
{
    int count;

    pthread_mutex_lock(&lock);
    count = waiting;
    pthread_mutex_unlock(&lock);
    return count;
}

int side_requests(void)
{
    int count;

    pthread_mutex_lock(&lock);
    count = requests;
    pthread_mutex_unlock(&lock);
    return count;
}

int side_count(const char *stream, enum side_op op)
{
    int count;

    pthread_mutex_lock(&lock);
    count = stream_of(stream)->counts[op];
    pthread_mutex_unlock(&lock);
    return count;
}

enum side_op side_first(const char *stream)
{
    enum side_op first;

    pthread_mutex_lock(&lock);
    first = stream_of(stream)->first;
    pthread_mutex_unlock(&lock);
    return first;
}

int side_pending(const char *stream)
{
    int count;

    pthread_mutex_lock(&lock);
    count = (int)xpc_array_get_count(stream_of(stream)->changes);
    pthread_mutex_unlock(&lock);
    return count;
}

int side_malformed(void)
{
    int count;

    pthread_mutex_lock(&lock);
    count = malformed;
    pthread_mutex_unlock(&lock);
    return count;
}

/* With the lock held: one more change for the publisher. */
static void note_change(struct stream *s, const struct subscription *subscription, uint64_t token)
{
    xpc_object_t entry = must(xpc_dictionary_create(NULL, NULL, 0));

    xpc_dictionary_set_bool(entry, "add", subscription != NULL);
    xpc_dictionary_set_uint64(entry, "token", token);
    if (subscription != NULL) {
        xpc_dictionary_set_value(entry, "descriptor", subscription->descriptor);
        if (!s->nameless) {
            xpc_dictionary_set_uint64(entry, "uid", subscription->uid);
            xpc_dictionary_set_int64(entry, "asid", subscription->asid);
        }
    }
    xpc_array_append_value(s->changes, entry);
    xpc_release(entry);
    pthread_cond_broadcast(&changed);
}

/* With the lock held. */
static uint64_t subscribe(struct stream *s, const char *name, xpc_object_t descriptor, uint32_t uid,
                          int32_t asid, bool own)
{
    struct subscription *subscription = must(calloc(1, sizeof(*subscription)));
    struct subscription **link = &s->subscriptions;

    subscription->token = ++tokens;
    subscription->name = must(strdup(name));
    subscription->descriptor = must(xpc_copy(descriptor));
    subscription->uid = uid;
    subscription->asid = asid;
    subscription->own = own;
    while (*link != NULL) {
        link = &(*link)->next;
    }
    *link = subscription;
    note_change(s, subscription, subscription->token);
    return subscription->token;
}

/* With the lock held. */
static void unsubscribe(struct stream *s, struct subscription **link)
{
    struct subscription *subscription = *link;

    *link = subscription->next;
    note_change(s, NULL, subscription->token);
    subscription_free(subscription);
}

uint64_t side_subscribe(const char *stream, const char *name, xpc_object_t descriptor, uint32_t uid,
                        int32_t asid)
{
    uint64_t token;

    pthread_mutex_lock(&lock);
    token = subscribe(stream_of(stream), name, descriptor, uid, asid, false);
    pthread_mutex_unlock(&lock);
    return token;
}

void side_unsubscribe(const char *stream, uint64_t token)
{
    struct subscription **link;
    struct stream *s;

    pthread_mutex_lock(&lock);
    s = stream_of(stream);
    link = &s->subscriptions;
    while (*link != NULL && (*link)->token != token) {
        link = &(*link)->next;
    }
    if (*link != NULL) {
        unsubscribe(s, link);
    }
    pthread_mutex_unlock(&lock);
}

void side_publisher_new(const char *stream)
{
    struct stream *s;

    pthread_mutex_lock(&lock);
    s = stream_of(stream);
    s->next_serial++;
    xpc_release(s->changes);
    s->changes = must(xpc_array_create_empty());
    /* It starts from nothing. */
    xpc_release(s->last);
    s->last = NULL;
    s->serial = 0;
    for (struct subscription *subscription = s->subscriptions; subscription != NULL;
         subscription = subscription->next) {
        note_change(s, subscription, subscription->token);
    }
    s->barrier_due = true;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
}

void side_barrier_always(const char *stream)
{
    pthread_mutex_lock(&lock);
    stream_of(stream)->barrier_always = true;
    pthread_mutex_unlock(&lock);
}

void side_refuse(const char *stream, enum side_op op, int error)
{
    pthread_mutex_lock(&lock);
    stream_of(stream)->errors[op] = error;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
}

void side_cancel(const char *stream, enum side_op op)
{
    struct stream *s;

    pthread_mutex_lock(&lock);
    s = stream_of(stream);
    if (op == SIDE_NEXT) {
        s->next_serial++;
    }
    else {
        s->take_serial++;
    }
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
}

void side_nameless(const char *stream)
{
    pthread_mutex_lock(&lock);
    stream_of(stream)->nameless = true;
    pthread_mutex_unlock(&lock);
}

void side_answer_nothing(const char *stream, enum side_op op, int times)
{
    pthread_mutex_lock(&lock);
    stream_of(stream)->nothing[op] = times;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
}

/* With the lock held. */
static void push(struct stream *s, const char *name, xpc_object_t payload)
{
    struct event *event = must(calloc(1, sizeof(*event)));

    event->id = ++events;
    event->name = must(strdup(name));
    event->payload = payload != NULL ? must(xpc_copy(payload)) : NULL;
    *s->events_end = event;
    s->events_end = &event->next;
    s->queued++;
    pthread_cond_broadcast(&changed);
}

void side_push(const char *stream, const char *name, xpc_object_t payload)
{
    pthread_mutex_lock(&lock);
    push(stream_of(stream), name, payload);
    pthread_mutex_unlock(&lock);
}

int side_queued(const char *stream)
{
    struct stream *s;
    int count;

    pthread_mutex_lock(&lock);
    s = stream_of(stream);
    count = (int)s->queued + (s->handed != NULL);
    pthread_mutex_unlock(&lock);
    return count;
}

int side_again(const char *stream, enum side_op op)
{
    int count;

    pthread_mutex_lock(&lock);
    count = stream_of(stream)->again[op];
    pthread_mutex_unlock(&lock);
    return count;
}

uint64_t side_limit(const char *stream)
{
    uint64_t limit;

    pthread_mutex_lock(&lock);
    limit = stream_of(stream)->limit;
    pthread_mutex_unlock(&lock);
    return limit;
}

/* With the lock held. */
static struct subscription **own_entry(struct stream *s, const char *name)
{
    struct subscription **link = &s->subscriptions;

    while (*link != NULL && !((*link)->own && strcmp((*link)->name, name) == 0)) {
        link = &(*link)->next;
    }
    return link;
}

xpc_object_t side_entry(const char *stream, const char *name, uint64_t *token)
{
    struct subscription *subscription;
    xpc_object_t copy = NULL;

    pthread_mutex_lock(&lock);
    subscription = *own_entry(stream_of(stream), name);
    if (subscription != NULL) {
        copy = must(xpc_copy(subscription->descriptor));
        *token = subscription->token;
    }
    pthread_mutex_unlock(&lock);
    return copy;
}

int side_subscriptions(const char *stream)
{
    int count = 0;

    pthread_mutex_lock(&lock);
    for (struct subscription *subscription = stream_of(stream)->subscriptions; subscription != NULL;
         subscription = subscription->next) {
        count++;
    }
    pthread_mutex_unlock(&lock);
    return count;
}

/* ---- the requests ---- */

static xpc_object_t answer(int error)
{
    xpc_object_t reply = must(xpc_dictionary_create(NULL, NULL, 0));

    xpc_dictionary_set_uint64(reply, "version", 1);
    xpc_dictionary_set_int64(reply, "error", error);
    return reply;
}

static void wait_for_change(void)
{
    waiting++;
    pthread_cond_wait(&changed, &lock);
    waiting--;
}

/* Whether the request has these keys and no other. */
static bool has_only(xpc_object_t request, size_t count)
{
    return xpc_dictionary_get_count(request) == 3 + count;
}

/*
 * What the request names of the answers before it, under this key: a number that is not 0,
 * or nothing, and then 0. False for anything else, and for another key.
 */
static bool says(xpc_object_t request, const char *key, uint64_t *number)
{
    xpc_object_t value = xpc_dictionary_get_value(request, key);

    *number = 0;
    if (value == NULL) {
        return has_only(request, 0);
    }
    if (xpc_get_type(value) != XPC_TYPE_UINT64 || xpc_uint64_get_value(value) == 0) {
        return false;
    }
    *number = xpc_uint64_get_value(value);
    return has_only(request, 1);
}

static xpc_object_t next(struct stream *s, xpc_object_t request)
{
    uint64_t serial = ++s->next_serial;
    unsigned mine = epoch;
    xpc_object_t reply;
    xpc_object_t changes;
    uint64_t after;
    size_t count;

    if (!says(request, "after", &after)) {
        malformed++;
        return answer(EINVAL);
    }
    /* Only the serial of the last answer says that the process has it. */
    if (s->last != NULL && after == s->serial) {
        xpc_release(s->last);
        s->last = NULL;
    }
    /* The older one of the stream is answered with ECANCELED. */
    pthread_cond_broadcast(&changed);
    for (;;) {
        if (!open || epoch != mine) {
            return NULL;
        }
        if (cancel_all || s->next_serial != serial) {
            return answer(ECANCELED);
        }
        if (s->errors[SIDE_NEXT] != 0) {
            return answer(s->errors[SIDE_NEXT]);
        }
        if (s->nothing[SIDE_NEXT] > 0) {
            s->nothing[SIDE_NEXT]--;
            reply = answer(0);
            changes = must(xpc_array_create_empty());
            xpc_dictionary_set_value(reply, "changes", changes);
            xpc_dictionary_set_bool(reply, "barrier", false);
            xpc_release(changes);
            return reply;
        }
        if (s->last != NULL) {
            /* The same answer again, and what came since waits. */
            s->again[SIDE_NEXT]++;
            return xpc_retain(s->last);
        }
        count = xpc_array_get_count(s->changes);
        if (count != 0 || s->barrier_due) {
            break;
        }
        wait_for_change();
    }
    reply = answer(0);
    changes = must(xpc_array_create_empty());
    for (size_t i = 0; i < count; i++) {
        if (i < CHANGES_MAX) {
            xpc_array_append_value(changes, xpc_array_get_value(s->changes, i));
        }
    }
    if (count > CHANGES_MAX) {
        xpc_object_t rest = must(xpc_array_create_empty());

        for (size_t i = CHANGES_MAX; i < count; i++) {
            xpc_array_append_value(rest, xpc_array_get_value(s->changes, i));
        }
        xpc_release(s->changes);
        s->changes = rest;
    }
    else {
        xpc_release(s->changes);
        s->changes = must(xpc_array_create_empty());
        /* With the last of those that were there. */
        xpc_dictionary_set_bool(reply, "barrier", s->barrier_due || s->barrier_always);
        s->barrier_due = false;
    }
    if (xpc_dictionary_get_value(reply, "barrier") == NULL) {
        xpc_dictionary_set_bool(reply, "barrier", false);
    }
    xpc_dictionary_set_value(reply, "changes", changes);
    xpc_release(changes);
    xpc_dictionary_set_uint64(reply, "serial", ++s->serial);
    s->last = xpc_retain(reply);
    return reply;
}

static xpc_object_t take(struct stream *s, xpc_object_t request)
{
    uint64_t serial = ++s->take_serial;
    unsigned mine = epoch;
    struct event *event;
    xpc_object_t reply;
    uint64_t handled;

    if (!says(request, "handled", &handled)) {
        malformed++;
        return answer(EINVAL);
    }
    /* Only its id says that the event which was handed out is handled. */
    if (s->handed != NULL && handled == s->handed->id) {
        event_free(s->handed);
        s->handed = NULL;
    }
    pthread_cond_broadcast(&changed);
    for (;;) {
        if (!open || epoch != mine) {
            return NULL;
        }
        if (cancel_all || s->take_serial != serial) {
            return answer(ECANCELED);
        }
        if (s->errors[SIDE_TAKE] != 0) {
            return answer(s->errors[SIDE_TAKE]);
        }
        if (s->nothing[SIDE_TAKE] > 0) {
            s->nothing[SIDE_TAKE]--;
            return answer(0);
        }
        if (s->handed != NULL || s->events != NULL) {
            break;
        }
        wait_for_change();
    }
    if (s->handed != NULL) {
        /* It was not said to be handled: the same one again. */
        s->again[SIDE_TAKE]++;
        event = s->handed;
    }
    else {
        event = s->events;
        s->events = event->next;
        if (s->events == NULL) {
            s->events_end = &s->events;
        }
        event->next = NULL;
        s->queued--;
        s->handed = event;
    }
    reply = answer(0);
    xpc_dictionary_set_string(reply, "name", event->name);
    xpc_dictionary_set_uint64(reply, "id", event->id);
    if (event->payload != NULL) {
        xpc_dictionary_set_value(reply, "payload", event->payload);
    }
    return reply;
}

static xpc_object_t fire(struct stream *s, xpc_object_t request)
{
    xpc_object_t token = xpc_dictionary_get_value(request, "token");
    xpc_object_t payload = xpc_dictionary_get_value(request, "payload");
    struct subscription *subscription = s->subscriptions;

    if (!has_only(request, 2) || token == NULL || xpc_get_type(token) != XPC_TYPE_UINT64 ||
        payload == NULL || xpc_get_type(payload) != XPC_TYPE_DICTIONARY) {
        malformed++;
        return answer(EINVAL);
    }
    if (s->errors[SIDE_FIRE] != 0) {
        return answer(s->errors[SIDE_FIRE]);
    }
    while (subscription != NULL && subscription->token != xpc_uint64_get_value(token)) {
        subscription = subscription->next;
    }
    if (subscription == NULL) {
        return answer(ESRCH);
    }
    if (s->queued >= (s->limit != 0 ? s->limit : QUEUE_MAX)) {
        return answer(ENOBUFS);
    }
    push(s, subscription->name, payload);
    return answer(0);
}

static xpc_object_t set(struct stream *s, xpc_object_t request)
{
    const char *name = xpc_dictionary_get_string(request, "name");
    xpc_object_t descriptor = xpc_dictionary_get_value(request, "descriptor");
    struct subscription **link;

    if (name == NULL || !has_only(request, 1 + (descriptor != NULL)) ||
        (descriptor != NULL && xpc_get_type(descriptor) != XPC_TYPE_DICTIONARY)) {
        malformed++;
        return answer(EINVAL);
    }
    if (s->errors[SIDE_SET] != 0) {
        return answer(s->errors[SIDE_SET]);
    }
    /* Replacing an entry removes the old token and gives a new one. */
    link = own_entry(s, name);
    if (*link != NULL) {
        unsubscribe(s, link);
    }
    if (descriptor != NULL) {
        (void)subscribe(s, name, descriptor, own_uid, own_asid, true);
    }
    return answer(0);
}

static xpc_object_t limit(struct stream *s, xpc_object_t request)
{
    xpc_object_t queued = xpc_dictionary_get_value(request, "queued");

    if (!has_only(request, 1) || queued == NULL || xpc_get_type(queued) != XPC_TYPE_UINT64) {
        malformed++;
        return answer(EINVAL);
    }
    /* It cannot raise the number above launchd's own. */
    s->limit = xpc_uint64_get_value(queued) < QUEUE_MAX ? xpc_uint64_get_value(queued) : QUEUE_MAX;
    return answer(0);
}

xpc_object_t side_exchange(xpc_object_t request)
{
    static xpc_object_t (*const handlers[SIDE_OPS])(struct stream *,
                                                    xpc_object_t) = {next, fire, take, set, limit};
    xpc_object_t version = xpc_dictionary_get_value(request, "version");
    const char *operation = xpc_dictionary_get_string(request, "op");
    const char *stream = xpc_dictionary_get_string(request, "stream");
    xpc_object_t reply = NULL;
    int op = 0;

    pthread_mutex_lock(&lock);
    if (!open) {
        pthread_mutex_unlock(&lock);
        return NULL;
    }
    requests++;
    while (op < SIDE_OPS && (operation == NULL || strcmp(operation, names[op]) != 0)) {
        op++;
    }
    if (version == NULL || xpc_get_type(version) != XPC_TYPE_UINT64 ||
        xpc_uint64_get_value(version) != 1 || stream == NULL || op == SIDE_OPS) {
        malformed++;
        reply = answer(EINVAL);
    }
    else {
        struct stream *s = stream_of(stream);

        s->counts[op]++;
        if (s->first == SIDE_OPS) {
            s->first = (enum side_op)op;
        }
        reply = handlers[op](s, request);
    }
    pthread_mutex_unlock(&lock);
    return reply;
}
