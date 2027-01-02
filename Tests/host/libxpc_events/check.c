/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Libraries/libxpc/src/events.c: the interface of <xpc/events.h> and the publisher of
 * <xpc/private.h>, with a played launchd on the other side of the wire (side.c). run.sh compiles
 * the library with the names of the functions below, which also lose answers and count pauses.
 */

#include "busy.h"
#include "counted.h"
#include "internal.h"
#include "model.h"
#include "side.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <xpc/events.h>
#include <xpc/private.h>

XPC_EXPORT void xpc_atfork_child(void);

static int checks;
static int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        __atomic_add_fetch(&checks, 1, __ATOMIC_RELAXED);                                          \
        if (!(cond)) {                                                                             \
            __atomic_add_fetch(&failures, 1, __ATOMIC_RELAXED);                                    \
            printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #cond);                              \
        }                                                                                          \
    } while (0)

#define CHECK_INT(got, want)                                                                       \
    do {                                                                                           \
        long long g_ = (long long)(got);                                                           \
        long long w_ = (long long)(want);                                                          \
        __atomic_add_fetch(&checks, 1, __ATOMIC_RELAXED);                                          \
        if (g_ != w_) {                                                                            \
            __atomic_add_fetch(&failures, 1, __ATOMIC_RELAXED);                                    \
            printf("%s:%d: failed: %s = %lld, want %lld\n", __FILE__, __LINE__, #got, g_, w_);     \
        }                                                                                          \
    } while (0)

/* The other threads get this long to do what a check waits for. */
#define EVENTUALLY(cond)                                                                           \
    do {                                                                                           \
        for (int i_ = 0; i_ < 20000 && !(cond); i_++) {                                            \
            usleep(500);                                                                           \
        }                                                                                          \
        CHECK(cond);                                                                               \
    } while (0)

#define GET(variable) __atomic_load_n(&(variable), __ATOMIC_ACQUIRE)
#define SET(variable, value) __atomic_store_n(&(variable), value, __ATOMIC_RELEASE)

/* ---- the line to launchd ---- */

static unsigned lose_every; /* 0: none; else about one of so many exchanges fails */
static bool cut;            /* nobody is there */
static unsigned exchanges;
static unsigned lost;
static unsigned pauses;
static unsigned longest_ms;      /* the longest pause that was asked for */
static bool short_of_memory;     /* the library's thread has none for the next event */
static unsigned went_without;    /* how often */
static int lose_events;          /* so many answers with an event do not arrive */
static int lose_changes;         /* so many answers with changes */
static void (*at_refusal)(void); /* called once, in the thread that launchd said EPERM to */

xpc_pipe_t played_pipe_create(mach_port_t port, uint64_t flags);
int played_pipe_routine(xpc_pipe_t pipe, xpc_object_t message, xpc_object_t *reply);
int played_nanosleep(const struct timespec *time, struct timespec *left);

xpc_pipe_t played_pipe_create(mach_port_t port, uint64_t flags)
{
    (void)port;
    CHECK_INT(flags, XPC_PIPE_INSIDE);
    return xpc_dictionary_create(NULL, NULL, 0);
}

int played_nanosleep(const struct timespec *time, struct timespec *left)
{
    unsigned ms = (unsigned)(time->tv_sec * 1000 + time->tv_nsec / 1000000);

    (void)left;
    if (ms > GET(longest_ms)) {
        SET(longest_ms, ms);
    }
    __atomic_add_fetch(&pauses, 1, __ATOMIC_RELAXED);
    usleep(50);
    return 0;
}

int played_pipe_routine(xpc_pipe_t pipe, xpc_object_t message, xpc_object_t *reply)
{
    unsigned n = __atomic_add_fetch(&exchanges, 1, __ATOMIC_RELAXED) * 2654435761u;
    unsigned every = __atomic_load_n(&lose_every, __ATOMIC_RELAXED);
    /* The library tries six times: not all of them are to fail here. */
    static _Thread_local unsigned in_a_row;
    bool loses = every != 0 && in_a_row < 3 && (n >> 8) % every == 0;
    struct xpc_serialized request;
    xpc_object_t arrived;

    (void)pipe;
    *reply = NULL;
    in_a_row = loses ? in_a_row + 1 : 0;
    if (__atomic_load_n(&cut, __ATOMIC_RELAXED)) {
        return EPIPE;
    }
    if (loses && (n >> 20) % 2 == 0) {
        return EIO; /* it never arrived */
    }
    /* As bytes, as launchd gets it: without a port, and nothing that cannot be sent. */
    if (!xpc_serialize(message, 7, XPC_MSG_FLAG_REPLY_EXPECTED, &request)) {
        return EINVAL;
    }
    CHECK_INT(request.port_count, 0);
    /* launchd has its own memory. */
    counted_exempt(true);
    arrived = xpc_deserialize(request.data + sizeof(struct xpc_wire_header),
                              request.length - sizeof(struct xpc_wire_header), NULL, 0);
    *reply = arrived != NULL ? side_exchange(arrived) : NULL;
    xpc_release(arrived);
    counted_exempt(false);
    xpc_serialized_dispose(&request);
    if (*reply == NULL) {
        return EPIPE;
    }
    if (GET(at_refusal) != NULL && xpc_dictionary_get_int64(*reply, "error") == EPERM) {
        void (*function)(void) = __atomic_exchange_n(&at_refusal, NULL, __ATOMIC_ACQ_REL);

        if (function != NULL) {
            function();
        }
    }
    if ((xpc_dictionary_get_string(*reply, "name") != NULL &&
         __atomic_sub_fetch(&lose_events, 1, __ATOMIC_ACQ_REL) >= 0) ||
        (xpc_dictionary_get_value(*reply, "serial") != NULL &&
         __atomic_sub_fetch(&lose_changes, 1, __ATOMIC_ACQ_REL) >= 0)) {
        /* launchd gave it, and it is lost on its way. */
        xpc_release(*reply);
        *reply = NULL;
        return EIO;
    }
    if (loses && __atomic_load_n(&lose_every, __ATOMIC_RELAXED) != 0) {
        /* launchd did it, and nobody hears. Not one that waited until the losses were over. */
        __atomic_add_fetch(&lost, 1, __ATOMIC_RELAXED);
        xpc_release(*reply);
        *reply = NULL;
        return EIO;
    }
    if (GET(short_of_memory) && xpc_dictionary_get_string(*reply, "name") != NULL) {
        /* In this thread, which is the library's. */
        fail_allocation(1);
        __atomic_add_fetch(&went_without, 1, __ATOMIC_RELAXED);
    }
    return 0;
}

/* ---- */

enum { RECORDED = 4096 };

/* What the handlers of one publisher were called with. */
struct record {
    xpc_event_publisher_t publisher;
    pthread_mutex_t lock;
    int count;
    int actions[RECORDED];
    uint64_t tokens[RECORDED];
    int adds;
    int removes;
    int barriers;
    int errors;
    int error;
    int inside;
};

static void record_init(struct record *r)
{
    memset(r, 0, sizeof(*r));
    pthread_mutex_init(&r->lock, NULL);
}

static void note(struct record *r, xpc_event_publisher_action_t action, uint64_t token)
{
    pthread_mutex_lock(&r->lock);
    if (r->count < RECORDED) {
        r->actions[r->count] = (int)action;
        r->tokens[r->count] = token;
    }
    r->count++;
    r->adds += action == XPC_EVENT_PUBLISHER_ACTION_ADD;
    r->removes += action == XPC_EVENT_PUBLISHER_ACTION_REMOVE;
    r->barriers += action == XPC_EVENT_PUBLISHER_ACTION_INITIAL_BARRIER;
    pthread_mutex_unlock(&r->lock);
}

static int count_of(struct record *r)
{
    int count;

    pthread_mutex_lock(&r->lock);
    count = r->count;
    pthread_mutex_unlock(&r->lock);
    return count;
}

static int barriers_of(struct record *r)
{
    int count;

    pthread_mutex_lock(&r->lock);
    count = r->barriers;
    pthread_mutex_unlock(&r->lock);
    return count;
}

static int removes_of(struct record *r)
{
    int count;

    pthread_mutex_lock(&r->lock);
    count = r->removes;
    pthread_mutex_unlock(&r->lock);
    return count;
}

static int adds_of(struct record *r)
{
    int count;

    pthread_mutex_lock(&r->lock);
    count = r->adds;
    pthread_mutex_unlock(&r->lock);
    return count;
}

static int errors_of(struct record *r)
{
    int count;

    pthread_mutex_lock(&r->lock);
    count = r->errors;
    pthread_mutex_unlock(&r->lock);
    return count;
}

static bool was(struct record *r, int index, xpc_event_publisher_action_t action, uint64_t token)
{
    bool same;

    pthread_mutex_lock(&r->lock);
    same = index < r->count && index < RECORDED && r->actions[index] == (int)action &&
           r->tokens[index] == token;
    pthread_mutex_unlock(&r->lock);
    return same;
}

#define UID_OF(n) (600u + (uint32_t)(n))
#define ASID_OF(n) (100 + (int)(n))

static xpc_object_t descriptor_of(int n)
{
    xpc_object_t descriptor = xpc_dictionary_create(NULL, NULL, 0);

    xpc_dictionary_set_int64(descriptor, "n", n);
    xpc_dictionary_set_string(descriptor, "Notification", "com.example.changed");
    return descriptor;
}

static uint64_t subscribe(const char *stream, const char *name, int n)
{
    xpc_object_t descriptor = descriptor_of(n);
    uint64_t token = side_subscribe(stream, name, descriptor, UID_OF(n), ASID_OF(n));

    xpc_release(descriptor);
    return token;
}

/* A publisher whose handlers write down what they are called with, and check what they can. */
static xpc_event_publisher_t publisher_of(const char *stream, dispatch_queue_t queue,
                                          struct record *r)
{
    xpc_event_publisher_t publisher = xpc_event_publisher_create(stream, queue);

    CHECK(publisher != NULL);
    record_init(r);
    r->publisher = publisher;
    xpc_event_publisher_set_handler(
        publisher, ^(xpc_event_publisher_action_t action, uint64_t token, xpc_object_t descriptor) {
          CHECK_INT(__atomic_add_fetch(&r->inside, 1, __ATOMIC_ACQ_REL), 1);
          if (action == XPC_EVENT_PUBLISHER_ACTION_ADD) {
              int64_t n = xpc_dictionary_get_int64(descriptor, "n");

              CHECK(descriptor != NULL && xpc_get_type(descriptor) == XPC_TYPE_DICTIONARY);
              CHECK(xpc_dictionary_get_string(descriptor, "Notification") != NULL);
              /* Who it is can be asked from the first call on. */
              CHECK_INT(xpc_event_publisher_get_subscriber_uid(r->publisher, token), UID_OF(n));
              CHECK_INT(xpc_event_publisher_get_subscriber_asid(r->publisher, token), ASID_OF(n));
          }
          else {
              CHECK(descriptor == NULL);
          }
          if (action == XPC_EVENT_PUBLISHER_ACTION_INITIAL_BARRIER) {
              CHECK_INT(token, 0);
          }
          __atomic_sub_fetch(&r->inside, 1, __ATOMIC_ACQ_REL);
          note(r, action, token);
        });
    xpc_event_publisher_set_error_handler(publisher, ^(int error) {
      pthread_mutex_lock(&r->lock);
      r->errors++;
      r->error = error;
      pthread_mutex_unlock(&r->lock);
    });
    return publisher;
}

static xpc_object_t payload_of(int64_t seq)
{
    xpc_object_t payload = xpc_dictionary_create(NULL, NULL, 0);

    xpc_dictionary_set_int64(payload, "seq", seq);
    return payload;
}

/* What the handler of a stream was called with. */
struct taken {
    int calls;
    int inside;
    int out_of_order;
    int misnamed;
    bool hold; /* the handler does not return */
    const char *const *names;
};

static void take(struct taken *t, xpc_object_t event)
{
    int call = GET(t->calls);
    const char *name = xpc_dictionary_get_string(event, XPC_EVENT_KEY_NAME);

    CHECK_INT(__atomic_add_fetch(&t->inside, 1, __ATOMIC_ACQ_REL), 1);
    CHECK(xpc_get_type(event) == XPC_TYPE_DICTIONARY);
    CHECK(name != NULL);
    if (t->names != NULL && (name == NULL || strcmp(name, t->names[call]) != 0)) {
        __atomic_add_fetch(&t->misnamed, 1, __ATOMIC_RELAXED);
    }
    if (xpc_dictionary_get_value(event, "seq") != NULL &&
        xpc_dictionary_get_int64(event, "seq") != call) {
        __atomic_add_fetch(&t->out_of_order, 1, __ATOMIC_RELAXED);
    }
    while (GET(t->hold)) {
        usleep(200);
    }
    __atomic_sub_fetch(&t->inside, 1, __ATOMIC_ACQ_REL);
    __atomic_add_fetch(&t->calls, 1, __ATOMIC_RELEASE);
}

static void begin(void)
{
    side_begin();
    SET(cut, false);
    SET(lose_every, 0);
    SET(short_of_memory, false);
    SET(lose_events, 0);
    SET(lose_changes, 0);
}

/* The library has nothing any more: no block, no queue, no request, no work. */
static void finish(void)
{
    SET(lose_every, 0);
    side_cancel_all();
    EVENTUALLY(side_waiting() == 0);
    EVENTUALLY(blocks_live() == 0);
    EVENTUALLY(dispatch_live() == 0);
    EVENTUALLY(busy() == 0);
    CHECK_INT(side_malformed(), 0);
    __atomic_add_fetch(&failures, side_end(), __ATOMIC_RELAXED);
    SET(cut, false);
}

/* ---- the publisher ---- */

/* Those that were there, then the barrier once, then each change as it comes. */
static void test_publisher(void)
{
    static struct record r;
    dispatch_queue_t queue = dispatch_queue_create("publisher", NULL);
    xpc_object_t payload = payload_of(0);
    xpc_event_publisher_t publisher;
    uint64_t tokens[8];
    int blocks;

    begin();
    tokens[1] = subscribe("s", "a", 1);
    tokens[2] = subscribe("s", "b", 2);
    tokens[3] = subscribe("s", "c", 3);
    publisher = publisher_of("s", queue, &r);
    /* Nothing happens before it is active. */
    usleep(20000);
    CHECK_INT(xpc_event_publisher_fire(publisher, tokens[1], payload), ESRCH);
    CHECK_INT(xpc_event_publisher_get_subscriber_asid(publisher, tokens[1]), -1);
    CHECK_INT(side_requests(), 0);
    xpc_event_publisher_activate(publisher);
    xpc_event_publisher_activate(publisher);
    EVENTUALLY(barriers_of(&r) == 1);
    CHECK_INT(count_of(&r), 4);
    CHECK(was(&r, 0, XPC_EVENT_PUBLISHER_ACTION_ADD, tokens[1]));
    CHECK(was(&r, 1, XPC_EVENT_PUBLISHER_ACTION_ADD, tokens[2]));
    CHECK(was(&r, 2, XPC_EVENT_PUBLISHER_ACTION_ADD, tokens[3]));
    CHECK(was(&r, 3, XPC_EVENT_PUBLISHER_ACTION_INITIAL_BARRIER, 0));
    /* One request waits, whatever was activated twice; no limit was sent. */
    EVENTUALLY(side_waiting() == 1);
    CHECK_INT(side_count("s", SIDE_NEXT), 2);
    CHECK_INT(side_first("s"), SIDE_NEXT);
    CHECK_INT(side_count("s", SIDE_LIMIT), 0);
    CHECK_INT(busy(), 0);

    tokens[4] = subscribe("s", "d", 4);
    EVENTUALLY(count_of(&r) == 5);
    CHECK(was(&r, 4, XPC_EVENT_PUBLISHER_ACTION_ADD, tokens[4]));
    side_unsubscribe("s", tokens[2]);
    EVENTUALLY(count_of(&r) == 6);
    CHECK(was(&r, 5, XPC_EVENT_PUBLISHER_ACTION_REMOVE, tokens[2]));
    /* Who they are, by token; not one that was removed, and not one that never was. */
    EVENTUALLY(xpc_event_publisher_get_subscriber_asid(publisher, tokens[2]) == -1);
    CHECK(xpc_event_publisher_get_subscriber_uid(publisher, tokens[2]) == (uid_t)-1);
    CHECK_INT(xpc_event_publisher_get_subscriber_asid(publisher, tokens[1]), ASID_OF(1));
    CHECK_INT(xpc_event_publisher_get_subscriber_uid(publisher, tokens[1]), UID_OF(1));
    CHECK_INT(xpc_event_publisher_get_subscriber_asid(publisher, tokens[4]), ASID_OF(4));
    CHECK_INT(xpc_event_publisher_get_subscriber_uid(publisher, tokens[4]), UID_OF(4));
    CHECK_INT(xpc_event_publisher_get_subscriber_asid(publisher, 999), -1);
    CHECK(xpc_event_publisher_get_subscriber_uid(publisher, 999) == (uid_t)-1);
    CHECK_INT(xpc_event_publisher_get_subscriber_asid(NULL, tokens[1]), -1);
    CHECK(xpc_event_publisher_get_subscriber_uid(NULL, tokens[1]) == (uid_t)-1);

    /* launchd says the barrier again: the handler heard of it. */
    side_barrier_always("s");
    tokens[5] = subscribe("s", "e", 5);
    EVENTUALLY(count_of(&r) == 7);
    tokens[6] = subscribe("s", "f", 6);
    EVENTUALLY(count_of(&r) == 8);
    CHECK(was(&r, 7, XPC_EVENT_PUBLISHER_ACTION_ADD, tokens[6]));
    CHECK_INT(barriers_of(&r), 1);

    /* Its handlers are those that it had when it became active. */
    blocks = blocks_live();
    xpc_event_publisher_set_handler(
        publisher, ^(xpc_event_publisher_action_t action, uint64_t token, xpc_object_t descriptor) {
          (void)action;
          (void)token;
          (void)descriptor;
          CHECK(false);
        });
    xpc_event_publisher_set_error_handler(publisher, ^(int error) {
      (void)error;
      CHECK(false);
    });
    xpc_event_publisher_set_handler(NULL, NULL);
    xpc_event_publisher_set_error_handler(NULL, NULL);
    xpc_event_publisher_set_throttling(NULL, 1);
    xpc_event_publisher_activate(NULL);
    CHECK_INT(blocks_live(), blocks);
    tokens[7] = subscribe("s", "g", 7);
    EVENTUALLY(count_of(&r) == 9);
    CHECK(was(&r, 8, XPC_EVENT_PUBLISHER_ACTION_ADD, tokens[7]));

    dispatch_release(queue);
    xpc_release(payload);
    finish();
    CHECK_INT(errors_of(&r), 0);
    CHECK_INT(count_of(&r), 9);
}

/* No subscription: the first answer is empty and has the barrier. */
static void test_publisher_empty(void)
{
    static struct record r;
    xpc_event_publisher_t publisher;
    xpc_event_publisher_t quiet;
    uint64_t token;

    begin();
    /* On a queue of the library's. */
    publisher = publisher_of("s", NULL, &r);
    xpc_event_publisher_activate(publisher);
    EVENTUALLY(barriers_of(&r) == 1);
    CHECK_INT(count_of(&r), 1);
    EVENTUALLY(side_waiting() == 1);

    /* One without handlers still knows who subscribes. */
    quiet = xpc_event_publisher_create("t", NULL);
    xpc_event_publisher_activate(quiet);
    token = subscribe("t", "a", 9);
    EVENTUALLY(xpc_event_publisher_get_subscriber_asid(quiet, token) == ASID_OF(9));
    CHECK_INT(xpc_event_publisher_get_subscriber_uid(quiet, token), UID_OF(9));
    /* And each its own. */
    CHECK_INT(xpc_event_publisher_get_subscriber_asid(publisher, token), -1);
    /* One whose user launchd did not name is nobody, and not root. */
    side_nameless("t");
    (void)subscribe("t", "b", 9);
    token = subscribe("t", "c", 8);
    side_unsubscribe("t", token);
    EVENTUALLY(side_pending("t") == 0 && side_waiting() == 2);
    CHECK(xpc_event_publisher_get_subscriber_uid(quiet, token - 1) == (uid_t)-1);
    CHECK_INT(xpc_event_publisher_get_subscriber_asid(quiet, token - 1), -1);
    finish();
    CHECK_INT(count_of(&r), 1);
}

/* The next process of the publisher's job starts from the whole list and the barrier. */
static void test_restart(void)
{
    static struct record first;
    static struct record second;
    xpc_event_publisher_t publisher;
    uint64_t tokens[3];

    begin();
    tokens[0] = subscribe("s", "a", 1);
    tokens[1] = subscribe("s", "b", 2);
    publisher = publisher_of("s", NULL, &first);
    xpc_event_publisher_activate(publisher);
    EVENTUALLY(barriers_of(&first) == 1);
    CHECK_INT(count_of(&first), 3);
    EVENTUALLY(side_waiting() == 1);
    tokens[2] = subscribe("s", "c", 3);
    EVENTUALLY(count_of(&first) == 4);
    EVENTUALLY(side_waiting() == 1);

    /* The old request is cancelled: that is no error, and it asks no more. */
    side_publisher_new("s");
    EVENTUALLY(side_waiting() == 0);
    EVENTUALLY(xpc_event_publisher_get_subscriber_asid(publisher, tokens[0]) == -1);
    EVENTUALLY(blocks_live() == 0);
    CHECK_INT(side_count("s", SIDE_NEXT), 3);
    publisher = publisher_of("s", NULL, &second);
    xpc_event_publisher_activate(publisher);
    EVENTUALLY(barriers_of(&second) == 1);
    CHECK_INT(count_of(&second), 4);
    CHECK(was(&second, 0, XPC_EVENT_PUBLISHER_ACTION_ADD, tokens[0]));
    CHECK(was(&second, 1, XPC_EVENT_PUBLISHER_ACTION_ADD, tokens[1]));
    CHECK(was(&second, 2, XPC_EVENT_PUBLISHER_ACTION_ADD, tokens[2]));
    CHECK(was(&second, 3, XPC_EVENT_PUBLISHER_ACTION_INITIAL_BARRIER, 0));
    CHECK_INT(xpc_event_publisher_get_subscriber_uid(publisher, tokens[2]), UID_OF(3));
    finish();
    CHECK_INT(errors_of(&first), 0);
    CHECK_INT(errors_of(&second), 0);
    CHECK_INT(count_of(&first), 4);
}

/* launchd says no: the error handler hears it once, and nothing more is asked. */
static void test_refused(void)
{
    static struct record r;
    static struct record later;
    static struct record short_one;
    static struct record idle;
    xpc_object_t payload = payload_of(0);
    xpc_event_publisher_t publisher;
    unsigned before;
    uint64_t token;

    begin();
    side_refuse("s", SIDE_NEXT, EPERM);
    publisher = publisher_of("s", NULL, &r);
    xpc_event_publisher_activate(publisher);
    EVENTUALLY(errors_of(&r) == 1);
    CHECK_INT(r.error, EPERM);
    EVENTUALLY(blocks_live() == 0 && dispatch_live() == 0);
    usleep(20000);
    CHECK_INT(side_count("s", SIDE_NEXT), 1);
    CHECK_INT(count_of(&r), 0);
    CHECK_INT(errors_of(&r), 1);
    /* What launchd says to an event of it is its answer. */
    side_refuse("s", SIDE_FIRE, EPERM);
    CHECK_INT(xpc_event_publisher_fire(publisher, 1, payload), EPERM);

    /* After some changes. */
    token = subscribe("u", "a", 1);
    publisher = publisher_of("u", NULL, &later);
    xpc_event_publisher_activate(publisher);
    EVENTUALLY(barriers_of(&later) == 1);
    EVENTUALLY(side_waiting() == 1);
    side_refuse("u", SIDE_NEXT, ENOENT);
    EVENTUALLY(errors_of(&later) == 1);
    CHECK_INT(later.error, ENOENT);
    EVENTUALLY(xpc_event_publisher_get_subscriber_asid(publisher, token) == -1);
    usleep(20000);
    CHECK_INT(side_count("u", SIDE_NEXT), 2);
    CHECK_INT(errors_of(&later), 1);
    CHECK_INT(count_of(&later), 2);

    /* Short of memory is not a no: it asks again, each time after a longer wait. */
    side_refuse("v", SIDE_NEXT, ENOMEM);
    before = GET(pauses);
    publisher = publisher_of("v", NULL, &short_one);
    xpc_event_publisher_activate(publisher);
    EVENTUALLY(GET(pauses) >= before + 4);
    side_refuse("v", SIDE_NEXT, 0);
    EVENTUALLY(barriers_of(&short_one) == 1);
    CHECK(side_count("v", SIDE_NEXT) <= (int)(GET(pauses) - before) + 2);
    CHECK_INT(errors_of(&short_one), 0);

    /* An answer that says nothing is not asked for again at once. */
    side_answer_nothing("w", SIDE_NEXT, 5);
    before = GET(pauses);
    publisher = publisher_of("w", NULL, &idle);
    xpc_event_publisher_activate(publisher);
    EVENTUALLY(barriers_of(&idle) == 1);
    CHECK(GET(pauses) >= before + 5);
    CHECK_INT(count_of(&idle), 1);
    EVENTUALLY(side_waiting() == 2);
    CHECK_INT(busy(), 0);
    xpc_release(payload);
    finish();
    CHECK_INT(errors_of(&idle), 0);
}

static void test_throttling(void)
{
    static struct record r;
    xpc_event_publisher_t publisher;

    begin();
    publisher = publisher_of("s", NULL, &r);
    xpc_event_publisher_set_throttling(publisher, 9);
    xpc_event_publisher_set_throttling(publisher, 5);
    usleep(20000);
    CHECK_INT(side_requests(), 0);
    /* With its activation, before it asks for anything. */
    xpc_event_publisher_activate(publisher);
    EVENTUALLY(barriers_of(&r) == 1);
    CHECK_INT(side_first("s"), SIDE_LIMIT);
    CHECK_INT(side_count("s", SIDE_LIMIT), 1);
    CHECK_INT(side_limit("s"), 5);
    /* Afterwards at once: launchd has it when the call returns. */
    xpc_event_publisher_set_throttling(publisher, 3);
    CHECK_INT(side_limit("s"), 3);
    CHECK_INT(side_count("s", SIDE_LIMIT), 2);
    xpc_event_publisher_set_throttling(publisher, UINT32_MAX);
    CHECK_INT(side_limit("s"), 64);
    CHECK_INT(side_count("s", SIDE_LIMIT), 3);
    finish();
}

/* A dictionary with so many containers in it, itself counted, one in the other. */
static xpc_object_t nested(int depth)
{
    xpc_object_t value = NULL;

    for (int i = depth - 1; i >= 0; i--) {
        xpc_object_t outer =
            i % 2 == 0 ? xpc_dictionary_create(NULL, NULL, 0) : xpc_array_create_empty();

        if (value != NULL && i % 2 == 0) {
            xpc_dictionary_set_value(outer, "in", value);
        }
        else if (value != NULL) {
            xpc_array_append_value(outer, value);
        }
        xpc_release(value);
        value = outer;
    }
    return value;
}

static size_t size_of(xpc_object_t value)
{
    struct xpc_serialized bytes;
    size_t size = 0;

    if (xpc_serialize(value, 0, 0, &bytes)) {
        size = bytes.length - sizeof(struct xpc_wire_header);
        xpc_serialized_dispose(&bytes);
    }
    return size;
}

/* A dictionary that is so many bytes on the wire. */
static xpc_object_t sized(size_t size)
{
    static unsigned char filling[8192];
    xpc_object_t value = xpc_dictionary_create(NULL, NULL, 0);
    size_t empty;

    xpc_dictionary_set_data(value, "d", filling, 0);
    empty = size_of(value);
    xpc_dictionary_set_data(value, "d", filling, size - empty);
    CHECK_INT(size_of(value), size);
    return value;
}

enum { ILLEGAL = 16 };

/* Dictionaries that are no descriptor and no payload. Returns how many. */
static int make_illegal(xpc_object_t out[ILLEGAL], xpc_object_t others[4])
{
    xpc_connection_t connection = xpc_connection_create(NULL, NULL);
    struct _xpc_object_s *descriptor = xpc_object_alloc(XPC_TYPE_FD);
    struct _xpc_object_s *memory = xpc_object_alloc(XPC_TYPE_SHMEM);
    struct _xpc_object_s *endpoint = xpc_object_alloc(XPC_TYPE_ENDPOINT);
    xpc_object_t values[5] = {descriptor, memory, endpoint, connection,
                              XPC_ERROR_CONNECTION_INVALID};
    int count = 0;

    CHECK(connection != NULL && descriptor != NULL && memory != NULL && endpoint != NULL);
    for (int i = 0; i < 5; i++) {
        xpc_object_t array = xpc_array_create(&values[i], 1);
        xpc_object_t inner = xpc_dictionary_create(NULL, NULL, 0);

        /* In the dictionary itself, and further in. */
        out[count] = descriptor_of(1);
        xpc_dictionary_set_value(out[count++], "it", values[i]);
        xpc_dictionary_set_value(inner, "it", array);
        out[count] = descriptor_of(1);
        xpc_dictionary_set_value(out[count++], "in", inner);
        xpc_release(array);
        xpc_release(inner);
    }
    /* Too deep, too long, and much too long. */
    out[count++] = nested(9);
    out[count++] = sized(4097);
    out[count] = xpc_dictionary_create(NULL, NULL, 0);
    xpc_dictionary_set_data(out[count], "d", out, 0);
    ((struct _xpc_object_s *)xpc_dictionary_get_value(out[count++], "d"))->u.data.len =
        SIZE_MAX - 2;
    /* Not a dictionary at all. */
    others[0] = xpc_string_create("x");
    others[1] = xpc_array_create_empty();
    others[2] = xpc_int64_create(1);
    others[3] = xpc_retain(XPC_ERROR_CONNECTION_INVALID);
    xpc_release(descriptor);
    xpc_release(memory);
    xpc_release(endpoint);
    xpc_connection_cancel(connection);
    xpc_release(connection);
    return count;
}

static void free_illegal(xpc_object_t illegal[ILLEGAL], int count, xpc_object_t others[4])
{
    for (int i = 0; i < count; i++) {
        xpc_object_t data = xpc_dictionary_get_value(illegal[i], "d");

        if (data != NULL && xpc_data_get_length(data) == SIZE_MAX - 2) {
            ((struct _xpc_object_s *)data)->u.data.len = 0;
        }
        xpc_release(illegal[i]);
    }
    for (int i = 0; i < 4; i++) {
        xpc_release(others[i]);
    }
}

/* What an event's answer is, and what is not sent at all. */
static void test_fire(void)
{
    static struct record r;
    static int fired_inside;
    static int result_inside = -1;
    xpc_object_t payload = payload_of(1);
    xpc_object_t illegal[ILLEGAL];
    xpc_object_t others[4];
    xpc_object_t deep = nested(8);
    xpc_object_t full = sized(4096);
    xpc_event_publisher_t publisher;
    uint64_t tokens[3];
    int count;
    int before;

    begin();
    tokens[0] = subscribe("s", "first", 1);
    tokens[1] = subscribe("s", "second", 2);
    publisher = xpc_event_publisher_create("s", NULL);
    record_init(&r);
    /* notifyd sends from the handler, on the publisher's own queue. */
    xpc_event_publisher_set_handler(
        publisher, ^(xpc_event_publisher_action_t action, uint64_t token, xpc_object_t descriptor) {
          if (action == XPC_EVENT_PUBLISHER_ACTION_ADD &&
              xpc_dictionary_get_int64(descriptor, "n") == 7) {
              SET(result_inside, xpc_event_publisher_fire(publisher, token, descriptor));
              __atomic_add_fetch(&fired_inside, 1, __ATOMIC_RELEASE);
          }
          note(&r, action, token);
        });
    xpc_event_publisher_activate(publisher);
    EVENTUALLY(barriers_of(&r) == 1);

    CHECK_INT(xpc_event_publisher_fire(publisher, tokens[0], payload), 0);
    CHECK_INT(side_queued("s"), 1);
    CHECK_INT(xpc_event_publisher_fire_noboost(publisher, tokens[1], payload), 0);
    CHECK_INT(side_queued("s"), 2);
    CHECK_INT(xpc_event_publisher_fire(publisher, 9999, payload), ESRCH);
    CHECK_INT(xpc_event_publisher_fire_noboost(publisher, 0, payload), ESRCH);
    /* The deepest and the longest that launchd takes. */
    CHECK_INT(xpc_event_publisher_fire(publisher, tokens[0], deep), 0);
    CHECK_INT(xpc_event_publisher_fire(publisher, tokens[0], full), 0);
    CHECK_INT(side_queued("s"), 4);
    /* That subscriber's queue is full, and the event is not kept. */
    xpc_event_publisher_set_throttling(publisher, 4);
    CHECK_INT(xpc_event_publisher_fire(publisher, tokens[0], payload), ENOBUFS);
    CHECK_INT(xpc_event_publisher_fire_noboost(publisher, tokens[1], payload), ENOBUFS);
    CHECK_INT(side_queued("s"), 4);
    /* Any other answer of launchd. */
    side_refuse("s", SIDE_FIRE, ESHUTDOWN);
    CHECK_INT(xpc_event_publisher_fire(publisher, tokens[0], payload), ESHUTDOWN);
    side_refuse("s", SIDE_FIRE, 0);
    CHECK_INT(side_count("s", SIDE_FIRE), 9);

    /* Not a dictionary of plain values: launchd does not hear of it. */
    count = make_illegal(illegal, others);
    before = side_requests();
    for (int i = 0; i < count; i++) {
        CHECK_INT(xpc_event_publisher_fire(publisher, tokens[0], illegal[i]), EINVAL);
        CHECK_INT(xpc_event_publisher_fire_noboost(publisher, tokens[0], illegal[i]), EINVAL);
    }
    for (int i = 0; i < 4; i++) {
        CHECK_INT(xpc_event_publisher_fire(publisher, tokens[0], others[i]), EINVAL);
    }
    CHECK_INT(xpc_event_publisher_fire(publisher, tokens[0], NULL), EINVAL);
    CHECK_INT(xpc_event_publisher_fire(NULL, tokens[0], payload), EINVAL);
    CHECK_INT(side_requests(), before);
    free_illegal(illegal, count, others);

    /* From the handler. */
    xpc_event_publisher_set_throttling(publisher, 64);
    tokens[2] = subscribe("s", "third", 7);
    EVENTUALLY(GET(fired_inside) == 1);
    CHECK_INT(GET(result_inside), 0);
    CHECK_INT(side_queued("s"), 5);
    xpc_release(payload);
    xpc_release(deep);
    xpc_release(full);
    finish();
}

/* ---- the subscriber ---- */

/* Each event in its order, with the name of its entry, and the next one when it is handled. */
static void test_subscriber(void)
{
    static const char *const names[] = {"a", "b", "c", "d"};
    static struct taken t;
    static int counts[4];
    static int types_wrong;
    dispatch_queue_t queue = dispatch_queue_create("subscriber", NULL);
    xpc_object_t payload;

    begin();
    memset(&t, 0, sizeof(t));
    t.names = names;
    xpc_set_event_stream_handler("s", queue, ^(xpc_object_t event) {
      int call = GET(t.calls);

      if (call < 4) {
          counts[call] = (int)xpc_dictionary_get_count(event);
      }
      if (xpc_get_type(xpc_dictionary_get_value(event, XPC_EVENT_KEY_NAME)) != XPC_TYPE_STRING) {
          __atomic_add_fetch(&types_wrong, 1, __ATOMIC_RELAXED);
      }
      take(&t, event);
    });
    EVENTUALLY(side_waiting() == 1);
    CHECK_INT(side_count("s", SIDE_TAKE), 1);
    CHECK_INT(busy(), 0);

    SET(t.hold, true);
    payload = payload_of(0);
    xpc_dictionary_set_string(payload, "more", "x");
    side_push("s", "a", payload);
    xpc_release(payload);
    /* The publisher cannot say whose entry it is. */
    payload = payload_of(1);
    xpc_dictionary_set_string(payload, XPC_EVENT_KEY_NAME, "spoof");
    side_push("s", "b", payload);
    xpc_release(payload);
    payload = payload_of(2);
    xpc_dictionary_set_int64(payload, XPC_EVENT_KEY_NAME, 5);
    side_push("s", "c", payload);
    xpc_release(payload);
    /* launchd sent no payload. */
    side_push("s", "d", NULL);

    /* While the handler has the first one, launchd is not asked for the second. */
    EVENTUALLY(GET(t.inside) == 1);
    usleep(30000);
    CHECK_INT(side_count("s", SIDE_TAKE), 1);
    CHECK_INT(side_queued("s"), 4);
    CHECK_INT(GET(t.calls), 0);
    CHECK(busy() > 0);
    SET(t.hold, false);
    EVENTUALLY(GET(t.calls) == 4);
    EVENTUALLY(side_count("s", SIDE_TAKE) == 5 && side_waiting() == 1);
    CHECK_INT(side_queued("s"), 0);
    CHECK_INT(GET(t.misnamed), 0);
    CHECK_INT(GET(t.out_of_order), 0);
    CHECK_INT(GET(types_wrong), 0);
    CHECK_INT(counts[0], 3);
    CHECK_INT(counts[1], 2);
    CHECK_INT(counts[2], 2);
    CHECK_INT(counts[3], 1);
    EVENTUALLY(busy() == 0);
    dispatch_release(queue);
    finish();
    CHECK_INT(GET(t.calls), 4);
}

/* A second handler for a stream takes the place of the first, with the request that waits. */
static void test_replace(void)
{
    static struct taken a;
    static struct taken b;
    static struct taken other;
    dispatch_queue_t first = dispatch_queue_create("first", NULL);
    dispatch_queue_t second = dispatch_queue_create("second", NULL);
    /* Blocks that hold something: the model counts the copies of those. */
    struct taken *to_a = &a;
    struct taken *to_b = &b;
    xpc_handler_t of_a = ^(xpc_object_t event) {
      take(to_a, event);
    };
    xpc_handler_t of_b = ^(xpc_object_t event) {
      take(to_b, event);
    };
    int blocks;
    int queues;

    begin();
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    memset(&other, 0, sizeof(other));
    xpc_set_event_stream_handler("s", first, of_a);
    EVENTUALLY(side_waiting() == 1);
    blocks = blocks_live();
    queues = dispatch_live();
    xpc_set_event_stream_handler("s", second, of_b);
    usleep(20000);
    CHECK_INT(side_count("s", SIDE_TAKE), 1);
    CHECK_INT(side_waiting(), 1);
    CHECK_INT(side_requests(), 1);
    /* The first one's block is let go of. */
    CHECK_INT(blocks_live(), blocks);
    CHECK_INT(dispatch_live(), queues);
    side_push("s", "n", NULL);
    EVENTUALLY(GET(b.calls) == 1);
    CHECK_INT(GET(a.calls), 0);

    /* While an event is in the old handler: that one ends there, the next goes to the new. */
    xpc_set_event_stream_handler("s", first, of_a);
    SET(a.hold, true);
    side_push("s", "n", NULL);
    EVENTUALLY(GET(a.inside) == 1);
    xpc_set_event_stream_handler("s", second, of_b);
    side_push("s", "n", NULL);
    usleep(20000);
    CHECK_INT(GET(b.calls), 1);
    SET(a.hold, false);
    EVENTUALLY(GET(b.calls) == 2);
    CHECK_INT(GET(a.calls), 1);
    EVENTUALLY(side_count("s", SIDE_TAKE) == 4);

    /* Nothing to set. */
    xpc_set_event_stream_handler("s", first, NULL);
    xpc_set_event_stream_handler(NULL, first, of_a);
    side_push("s", "n", NULL);
    EVENTUALLY(GET(b.calls) == 3);

    /* Another stream has its own request, and without a queue one of the library's. */
    xpc_set_event_stream_handler("t", NULL, ^(xpc_object_t event) {
      take(&other, event);
    });
    EVENTUALLY(side_waiting() == 2);
    CHECK_INT(side_count("t", SIDE_TAKE), 1);
    side_push("t", "n", NULL);
    side_push("t", "n", NULL);
    EVENTUALLY(GET(other.calls) == 2);
    CHECK_INT(GET(b.calls), 3);
    CHECK_INT(GET(a.calls), 1);
    dispatch_release(first);
    dispatch_release(second);
    finish();
}

/* What ends the asking, and what only makes it wait. */
static void test_take_errors(void)
{
    static struct taken t;
    static struct taken u;
    unsigned before = GET(pauses);
    struct taken *to = &t;
    int *counted = &checks;
    xpc_handler_t handler = ^(xpc_object_t event) {
      take(to, event);
    };

    begin();
    memset(&t, 0, sizeof(t));
    memset(&u, 0, sizeof(u));
    /* Another request took its place: the cancelled one does not ask again. */
    xpc_set_event_stream_handler("s", NULL, handler);
    EVENTUALLY(side_waiting() == 1);
    side_cancel("s", SIDE_TAKE);
    EVENTUALLY(side_waiting() == 0);
    EVENTUALLY(blocks_live() == 0 && dispatch_live() == 0);
    usleep(20000);
    CHECK_INT(side_count("s", SIDE_TAKE), 1);
    CHECK_INT(GET(pauses), before);
    /* A handler that is set then asks anew. */
    xpc_set_event_stream_handler("s", NULL, handler);
    EVENTUALLY(side_count("s", SIDE_TAKE) == 2 && side_waiting() == 1);
    side_push("s", "n", NULL);
    EVENTUALLY(GET(t.calls) == 1);

    /* launchd says no. */
    side_refuse("t", SIDE_TAKE, EPERM);
    xpc_set_event_stream_handler("t", NULL, ^(xpc_object_t event) {
      (void)event;
      __atomic_add_fetch(counted, 1, __ATOMIC_RELAXED);
      CHECK(false);
    });
    EVENTUALLY(side_count("t", SIDE_TAKE) == 1);
    EVENTUALLY(blocks_live() == 1);
    usleep(20000);
    CHECK_INT(side_count("t", SIDE_TAKE), 1);
    CHECK_INT(GET(pauses), before);

    /* Short of memory: it asks again, each time after a longer wait. */
    side_refuse("u", SIDE_TAKE, ENOMEM);
    xpc_set_event_stream_handler("u", NULL, ^(xpc_object_t event) {
      take(&u, event);
    });
    EVENTUALLY(GET(pauses) >= before + 4);
    side_push("u", "n", NULL);
    side_refuse("u", SIDE_TAKE, 0);
    EVENTUALLY(GET(u.calls) == 1);
    CHECK(side_count("u", SIDE_TAKE) <= (int)(GET(pauses) - before) + 2);

    /* An answer without an event is not asked for again at once. */
    EVENTUALLY(side_waiting() == 2);
    before = GET(pauses);
    side_answer_nothing("u", SIDE_TAKE, 4);
    EVENTUALLY(GET(pauses) >= before + 4);
    side_push("u", "n", NULL);
    EVENTUALLY(GET(u.calls) == 2);
    CHECK_INT(GET(pauses), before + 4);
    finish();
}

/* ---- xpc_set_event ---- */

static bool entry_is(const char *name, xpc_object_t descriptor, uint64_t *token)
{
    xpc_object_t entry = side_entry("s", name, token);
    bool same = entry != NULL && xpc_equal(entry, descriptor);

    xpc_release(entry);
    return same;
}

static void test_set_event(void)
{
    static const uint8_t uuid[16] = {1, 2, 3};
    xpc_object_t one = descriptor_of(1);
    xpc_object_t two = descriptor_of(2);
    xpc_object_t all = xpc_dictionary_create(NULL, NULL, 0);
    xpc_object_t array = xpc_array_create_empty();
    xpc_object_t inner = xpc_dictionary_create(NULL, NULL, 0);
    xpc_object_t null = xpc_null_create();
    xpc_object_t deep = nested(8);
    xpc_object_t full = sized(4096);
    xpc_object_t illegal[ILLEGAL];
    xpc_object_t others[4];
    uint64_t first = 0;
    uint64_t second = 0;
    uint64_t other = 0;
    int count;
    int before;

    begin();
    xpc_set_event("s", "one", one);
    CHECK(entry_is("one", one, &first));
    CHECK_INT(side_count("s", SIDE_SET), 1);
    CHECK_INT(side_subscriptions("s"), 1);
    /* Once more: it is replaced, with a new token. */
    xpc_set_event("s", "one", two);
    CHECK(entry_is("one", two, &second));
    CHECK(second != first);
    CHECK_INT(side_subscriptions("s"), 1);
    /* Every kind of plain value. */
    xpc_dictionary_set_bool(inner, "bool", true);
    xpc_dictionary_set_int64(inner, "int64", -5);
    xpc_dictionary_set_uint64(inner, "uint64", UINT64_MAX);
    xpc_dictionary_set_double(inner, "double", 2.5);
    xpc_dictionary_set_date(inner, "date", 1234567);
    xpc_dictionary_set_data(inner, "data", uuid, sizeof(uuid));
    xpc_dictionary_set_string(inner, "string", "text");
    xpc_dictionary_set_uuid(inner, "uuid", uuid);
    xpc_dictionary_set_value(inner, "null", null);
    xpc_array_append_value(array, inner);
    xpc_array_append_value(array, null);
    xpc_dictionary_set_value(all, "array", array);
    xpc_dictionary_set_value(all, "dictionary", inner);
    xpc_set_event("s", "all", all);
    CHECK(entry_is("all", all, &other));
    xpc_set_event("s", "deep", deep);
    CHECK(entry_is("deep", deep, &other));
    xpc_set_event("s", "full", full);
    CHECK(entry_is("full", full, &other));
    CHECK_INT(side_subscriptions("s"), 4);
    CHECK(entry_is("one", two, &other) && other == second);
    /* Without a descriptor it is removed; the others stay. */
    xpc_set_event("s", "one", NULL);
    CHECK(side_entry("s", "one", &other) == NULL);
    CHECK_INT(side_subscriptions("s"), 3);
    xpc_set_event("s", "none", NULL);
    CHECK_INT(side_count("s", SIDE_SET), 7);

    /* What is not a dictionary of plain values is not sent. */
    count = make_illegal(illegal, others);
    before = side_requests();
    for (int i = 0; i < count; i++) {
        xpc_set_event("s", "bad", illegal[i]);
        xpc_set_event("s", "all", illegal[i]);
    }
    for (int i = 0; i < 4; i++) {
        xpc_set_event("s", "bad", others[i]);
    }
    xpc_set_event(NULL, "bad", one);
    xpc_set_event("s", NULL, one);
    xpc_set_event(NULL, "all", NULL);
    xpc_set_event("s", NULL, NULL);
    CHECK_INT(side_requests(), before);
    CHECK_INT(count, 13);
    CHECK(side_entry("s", "bad", &other) == NULL);
    CHECK(entry_is("all", all, &other));
    free_illegal(illegal, count, others);

    /* launchd says no: nothing else happens. */
    side_refuse("s", SIDE_SET, ENOSPC);
    xpc_set_event("s", "more", one);
    CHECK_INT(side_count("s", SIDE_SET), 8);
    CHECK_INT(side_subscriptions("s"), 3);
    xpc_release(one);
    xpc_release(two);
    xpc_release(all);
    xpc_release(array);
    xpc_release(inner);
    xpc_release(null);
    xpc_release(deep);
    xpc_release(full);
    finish();
}

/* ---- launchd is not there ---- */

/* From the beginning: each call returns, each thread gives up after waits that grow. */
static void test_nobody(void)
{
    static struct record r;
    static struct taken t;
    xpc_object_t payload = payload_of(0);
    xpc_event_publisher_t publisher;
    unsigned asked = GET(exchanges);
    unsigned paused = GET(pauses);

    begin();
    memset(&t, 0, sizeof(t));
    SET(longest_ms, 0);
    SET(cut, true);
    publisher = publisher_of("s", NULL, &r);
    xpc_event_publisher_set_throttling(publisher, 3);
    xpc_event_publisher_activate(publisher);
    xpc_set_event_stream_handler("s", NULL, ^(xpc_object_t event) {
      take(&t, event);
    });
    xpc_set_event("s", "n", payload);
    xpc_event_publisher_set_throttling(publisher, 2);
    CHECK_INT(xpc_event_publisher_fire(publisher, 1, payload), EPIPE);
    CHECK_INT(xpc_event_publisher_fire_noboost(publisher, 1, payload), EPIPE);
    /* The publisher hears that nothing more comes. */
    EVENTUALLY(errors_of(&r) == 1);
    CHECK_INT(r.error, EPIPE);
    EVENTUALLY(blocks_live() == 0 && dispatch_live() == 0);
    usleep(20000);
    /* Nobody asks without a wait: five calls and two threads began without one. */
    CHECK(GET(exchanges) - asked <= GET(pauses) - paused + 7);
    CHECK_INT(GET(exchanges) - asked, 6 * 5 + 21 * 2);
    CHECK_INT(GET(longest_ms), 10000);
    CHECK_INT(errors_of(&r), 1);
    CHECK_INT(side_requests(), 0);

    /* launchd is there again: a handler that is set asks anew. */
    SET(cut, false);
    xpc_set_event_stream_handler("s", NULL, ^(xpc_object_t event) {
      take(&t, event);
    });
    side_push("s", "n", NULL);
    EVENTUALLY(GET(t.calls) == 1);
    xpc_release(payload);
    finish();
    CHECK_INT(count_of(&r), 0);
}

/* It goes while requests wait for their answers. */
static void test_gone_waiting(void)
{
    static struct record r;
    static struct taken t;
    xpc_event_publisher_t publisher;
    uint64_t token;

    begin();
    memset(&t, 0, sizeof(t));
    token = subscribe("s", "a", 1);
    publisher = publisher_of("s", NULL, &r);
    xpc_event_publisher_activate(publisher);
    xpc_set_event_stream_handler("s", NULL, ^(xpc_object_t event) {
      take(&t, event);
    });
    EVENTUALLY(barriers_of(&r) == 1 && side_waiting() == 2);
    SET(cut, true);
    side_close();
    EVENTUALLY(errors_of(&r) == 1);
    CHECK_INT(r.error, EPIPE);
    EVENTUALLY(blocks_live() == 0 && dispatch_live() == 0);
    CHECK_INT(xpc_event_publisher_get_subscriber_asid(publisher, token), -1);
    finish();
    CHECK_INT(count_of(&r), 2);
    CHECK_INT(GET(t.calls), 0);
}

/* It goes while the handlers are at work, and is there again before anybody gave up. */
static void test_gone_at_work(void)
{
    static struct record r;
    static struct taken t;
    static bool hold;
    xpc_event_publisher_t publisher;
    unsigned before;

    begin();
    memset(&t, 0, sizeof(t));
    SET(hold, true);
    publisher = xpc_event_publisher_create("s", NULL);
    record_init(&r);
    xpc_event_publisher_set_handler(
        publisher, ^(xpc_event_publisher_action_t action, uint64_t token, xpc_object_t descriptor) {
          (void)descriptor;
          __atomic_add_fetch(&r.inside, 1, __ATOMIC_RELEASE);
          while (GET(hold)) {
              usleep(200);
          }
          note(&r, action, token);
        });
    xpc_event_publisher_set_error_handler(publisher, ^(int error) {
      (void)error;
      CHECK(false);
    });
    xpc_event_publisher_activate(publisher);
    SET(t.hold, true);
    xpc_set_event_stream_handler("s", NULL, ^(xpc_object_t event) {
      take(&t, event);
    });
    side_push("s", "n", NULL);
    EVENTUALLY(GET(r.inside) == 1 && GET(t.inside) == 1);
    before = GET(pauses);
    SET(cut, true);
    SET(hold, false);
    SET(t.hold, false);
    EVENTUALLY(GET(pauses) >= before + 6);
    CHECK_INT(GET(t.calls), 1);
    SET(cut, false);
    (void)subscribe("s", "a", 1);
    side_push("s", "n", NULL);
    EVENTUALLY(GET(t.calls) == 2);
    EVENTUALLY(count_of(&r) == 2);
    CHECK(was(&r, 0, XPC_EVENT_PUBLISHER_ACTION_INITIAL_BARRIER, 0));
    EVENTUALLY(side_waiting() == 2);
    finish();
}

/* ---- many ---- */

enum { MANY = 1000, EVENTS = 10000 };

static uint64_t many_tokens[MANY];
static int many_wrong;

/* Fires until the subscriber's queue has room. */
static void fire_one(xpc_event_publisher_t publisher, uint64_t token, int64_t seq)
{
    xpc_object_t payload = payload_of(seq);
    int error;

    do {
        error = xpc_event_publisher_fire(publisher, token, payload);
        if (error == ENOBUFS) {
            usleep(100);
        }
    } while (error == ENOBUFS);
    if (error != 0) {
        CHECK_INT(error, 0);
    }
    xpc_release(payload);
}

/* A thousand subscriptions and ten thousand events: nothing is lost, and nothing stays. */
static void test_many(void)
{
    static struct record r;
    static struct taken t;
    xpc_event_publisher_t publisher;
    long after_first = 0;
    long after_all;
    long emptied;
    char name[32];

    begin();
    memset(&t, 0, sizeof(t));
    SET(many_wrong, 0);
    for (int i = 0; i < MANY; i++) {
        snprintf(name, sizeof(name), "e%d", i);
        many_tokens[i] = subscribe("s", name, i);
    }
    publisher = publisher_of("s", NULL, &r);
    xpc_event_publisher_activate(publisher);
    EVENTUALLY(barriers_of(&r) == 1);
    CHECK_INT(count_of(&r), MANY + 1);
    CHECK(was(&r, 0, XPC_EVENT_PUBLISHER_ACTION_ADD, many_tokens[0]));
    CHECK(was(&r, MANY - 1, XPC_EVENT_PUBLISHER_ACTION_ADD, many_tokens[MANY - 1]));
    CHECK(was(&r, MANY, XPC_EVENT_PUBLISHER_ACTION_INITIAL_BARRIER, 0));
    /* 64 in an answer. */
    EVENTUALLY(side_waiting() == 1);
    CHECK_INT(side_count("s", SIDE_NEXT), 17);
    for (int i = 0; i < MANY; i++) {
        if (xpc_event_publisher_get_subscriber_uid(publisher, many_tokens[i]) != UID_OF(i) ||
            xpc_event_publisher_get_subscriber_asid(publisher, many_tokens[i]) != ASID_OF(i)) {
            many_wrong++;
        }
    }
    CHECK_INT(many_wrong, 0);

    xpc_set_event_stream_handler("s", NULL, ^(xpc_object_t event) {
      const char *got = xpc_dictionary_get_string(event, XPC_EVENT_KEY_NAME);
      char want[32];

      snprintf(want, sizeof(want), "e%d", GET(t.calls) % MANY);
      if (got == NULL || strcmp(got, want) != 0) {
          __atomic_add_fetch(&many_wrong, 1, __ATOMIC_RELAXED);
      }
      take(&t, event);
    });
    for (int i = 0; i < EVENTS; i++) {
        if (i == EVENTS / 10) {
            EVENTUALLY(GET(t.calls) == i && side_waiting() == 2);
            after_first = counted_live();
        }
        fire_one(publisher, many_tokens[i % MANY], i);
    }
    EVENTUALLY(GET(t.calls) == EVENTS && side_waiting() == 2);
    after_all = counted_live();
    /* Nine thousand events later the library has as much as before. */
    CHECK_INT(after_all, after_first);
    CHECK_INT(GET(t.out_of_order), 0);
    CHECK_INT(GET(many_wrong), 0);
    CHECK_INT(side_count("s", SIDE_TAKE), EVENTS + 1);
    CHECK_INT(busy(), 0);

    /* All of them go, and come and go again: the second time leaves nothing more. */
    for (int i = 0; i < MANY; i++) {
        side_unsubscribe("s", many_tokens[i]);
    }
    EVENTUALLY(removes_of(&r) == MANY && side_waiting() == 2);
    for (int i = 0; i < MANY; i++) {
        many_wrong += xpc_event_publisher_get_subscriber_asid(publisher, many_tokens[i]) != -1;
    }
    CHECK_INT(many_wrong, 0);
    emptied = counted_live();
    CHECK(emptied < after_all - MANY);
    for (int round = 0; round < 3; round++) {
        for (int i = 0; i < MANY; i++) {
            snprintf(name, sizeof(name), "e%d", i);
            many_tokens[i] = subscribe("s", name, i);
        }
        EVENTUALLY(adds_of(&r) == MANY * (round + 2) && side_waiting() == 2);
        CHECK_INT(xpc_event_publisher_get_subscriber_asid(publisher, many_tokens[MANY - 1]),
                  ASID_OF(MANY - 1));
        CHECK(counted_live() >= emptied + MANY);
        for (int i = 0; i < MANY; i++) {
            side_unsubscribe("s", many_tokens[i]);
        }
        EVENTUALLY(removes_of(&r) == MANY * (round + 2) && side_waiting() == 2);
        CHECK_INT(counted_live(), emptied);
    }
    CHECK_INT(barriers_of(&r), 1);
    finish();
    CHECK_INT(errors_of(&r), 0);
}

/* ---- answers get lost ---- */

/* Nobody is stuck: after it, an event still goes from the publisher to the handler. */
static void test_lost(void)
{
    static struct record r;
    static int marked;
    static int calls;
    xpc_object_t payload = payload_of(-1);
    xpc_event_publisher_t publisher;
    uint64_t token;

    begin();
    SET(marked, 0);
    SET(calls, 0);
    SET(lost, 0);
    token = subscribe("s", "a", 1);
    SET(lose_every, 4);
    publisher = publisher_of("s", NULL, &r);
    xpc_event_publisher_activate(publisher);
    xpc_set_event_stream_handler("s", NULL, ^(xpc_object_t event) {
      __atomic_add_fetch(&calls, 1, __ATOMIC_RELAXED);
      if (xpc_dictionary_get_bool(event, "marked")) {
          __atomic_add_fetch(&marked, 1, __ATOMIC_RELEASE);
      }
    });
    for (int i = 0; i < 300; i++) {
        fire_one(publisher, token, i);
    }
    CHECK(GET(lost) > 20);
    SET(lose_every, 0);
    EVENTUALLY(side_queued("s") == 0 && side_waiting() == 2);
    CHECK(GET(calls) > 100);
    xpc_dictionary_set_bool(payload, "marked", true);
    CHECK_INT(xpc_event_publisher_fire(publisher, token, payload), 0);
    EVENTUALLY(GET(marked) == 1);
    (void)subscribe("s", "b", 2);
    EVENTUALLY(xpc_event_publisher_get_subscriber_asid(publisher, token + 1) == ASID_OF(2));
    xpc_release(payload);
    finish();
    CHECK_INT(errors_of(&r), 0);
}

/* ---- answers are named ---- */

/* An answer that is lost on its way comes again, and no other one is taken for handled. */
static void test_named(void)
{
    static struct record r;
    static struct taken t;
    xpc_event_publisher_t publisher;

    begin();
    memset(&t, 0, sizeof(t));
    for (int i = 0; i < 3; i++) {
        xpc_object_t payload = payload_of(i);

        side_push("s", "n", payload);
        xpc_release(payload);
    }
    SET(lose_events, 2);
    xpc_set_event_stream_handler("s", NULL, ^(xpc_object_t event) {
      take(&t, event);
    });
    EVENTUALLY(GET(t.calls) == 3 && side_queued("s") == 0 && side_waiting() == 1);
    usleep(20000);
    /* Each one once, in its order; the first was given three times. */
    CHECK_INT(GET(t.calls), 3);
    CHECK_INT(GET(t.out_of_order), 0);
    CHECK_INT(side_again("s", SIDE_TAKE), 2);
    CHECK_INT(side_count("s", SIDE_TAKE), 6);

    (void)subscribe("p", "a", 1);
    (void)subscribe("p", "b", 2);
    SET(lose_changes, 2);
    publisher = publisher_of("p", NULL, &r);
    xpc_event_publisher_activate(publisher);
    EVENTUALLY(barriers_of(&r) == 1);
    (void)subscribe("p", "c", 3);
    EVENTUALLY(adds_of(&r) == 3 && side_waiting() == 2);
    usleep(20000);
    CHECK_INT(adds_of(&r), 3);
    CHECK_INT(barriers_of(&r), 1);
    CHECK_INT(count_of(&r), 4);
    CHECK_INT(side_again("p", SIDE_NEXT), 2);
    CHECK_INT(side_count("p", SIDE_NEXT), 5);
    finish();
    CHECK_INT(errors_of(&r), 0);
}

/* launchd has no place for the request now: that is no end, however long it lasts. */
static void test_no_place(void)
{
    static struct record r;
    static struct taken t;
    xpc_event_publisher_t publisher;
    unsigned before;

    begin();
    memset(&t, 0, sizeof(t));
    SET(longest_ms, 0);
    side_refuse("s", SIDE_TAKE, EAGAIN);
    side_refuse("p", SIDE_NEXT, EAGAIN);
    before = GET(pauses);
    xpc_set_event_stream_handler("s", NULL, ^(xpc_object_t event) {
      take(&t, event);
    });
    publisher = publisher_of("p", NULL, &r);
    xpc_event_publisher_activate(publisher);
    /* More often than it asks when nobody is there, and never without a pause. */
    EVENTUALLY(side_count("s", SIDE_TAKE) >= 40 && side_count("p", SIDE_NEXT) >= 40);
    CHECK(side_count("s", SIDE_TAKE) + side_count("p", SIDE_NEXT) <=
          (int)(GET(pauses) - before) + 2);
    CHECK_INT(GET(longest_ms), 10000);
    CHECK_INT(errors_of(&r), 0);
    side_push("s", "n", NULL);
    (void)subscribe("p", "a", 1);
    side_refuse("s", SIDE_TAKE, 0);
    side_refuse("p", SIDE_NEXT, 0);
    EVENTUALLY(GET(t.calls) == 1);
    EVENTUALLY(adds_of(&r) == 1 && barriers_of(&r) == 1);
    finish();
    CHECK_INT(errors_of(&r), 0);
}

static struct taken late;

static void set_late(void)
{
    side_refuse("s", SIDE_TAKE, 0);
    xpc_set_event_stream_handler("s", NULL, ^(xpc_object_t event) {
      take(&late, event);
    });
}

/* A handler that is set while the thread of its stream is about to end is not lost. */
static void test_replaced_at_the_end(void)
{
    int *counted = &checks;

    begin();
    memset(&late, 0, sizeof(late));
    side_refuse("s", SIDE_TAKE, EPERM);
    /* In the thread of the stream, when launchd has said no and the thread has not gone. */
    SET(at_refusal, set_late);
    xpc_set_event_stream_handler("s", NULL, ^(xpc_object_t event) {
      (void)event;
      __atomic_add_fetch(counted, 1, __ATOMIC_RELAXED);
      CHECK(false);
    });
    EVENTUALLY(GET(at_refusal) == NULL);
    side_push("s", "n", NULL);
    EVENTUALLY(GET(late.calls) == 1);
    EVENTUALLY(side_count("s", SIDE_TAKE) == 3 && side_waiting() == 1);
    finish();
}

/* ---- no memory ---- */

/* A message is decoded whole or not at all, and nothing of it is left. */
static void test_decode_no_memory(void)
{
    static const unsigned char bytes[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    xpc_object_t message = xpc_dictionary_create(NULL, NULL, 0);
    xpc_object_t list = xpc_array_create_empty();
    xpc_object_t inner = descriptor_of(1);
    xpc_object_t uuid = xpc_uuid_create(bytes);
    struct xpc_serialized wire;
    bool failed = true;
    int refused = 0;
    long live;

    xpc_array_set_string(list, 0, "one");
    xpc_array_append_value(list, inner);
    xpc_array_set_int64(list, 2, 2);
    xpc_array_set_string(list, 3, "four");
    xpc_dictionary_set_string(message, "text", "a string");
    xpc_dictionary_set_value(message, "list", list);
    xpc_dictionary_set_value(message, "in", inner);
    xpc_dictionary_set_data(message, "data", bytes, sizeof(bytes));
    xpc_dictionary_set_value(message, "uuid", uuid);
    xpc_dictionary_set_string(message, "last", "the end");
    CHECK(xpc_serialize(message, 7, 0, &wire));
    live = counted_live();
    for (long at = 1; failed; at++) {
        xpc_object_t got;

        fail_allocation(at);
        got = xpc_deserialize(wire.data + sizeof(struct xpc_wire_header),
                              wire.length - sizeof(struct xpc_wire_header), NULL, 0);
        failed = allocation_failed();
        refused += failed;
        if (failed && got != NULL) {
            CHECK(got == NULL);
            failed = false;
        }
        CHECK(failed || (got != NULL && xpc_equal(got, message)));
        xpc_release(got);
        if (counted_live() != live) {
            CHECK_INT(counted_live(), live);
            failed = false;
        }
    }
    CHECK(refused > 20);
    xpc_serialized_dispose(&wire);
    xpc_release(uuid);
    xpc_release(inner);
    xpc_release(list);
    xpc_release(message);
}

/* Each allocation of the calling thread in turn: no half request, nothing left behind. */
static void test_no_memory(void)
{
    static struct record r;
    static struct taken t;
    xpc_object_t descriptor = descriptor_of(1);
    xpc_event_publisher_t publisher;
    struct taken *to = &t;
    xpc_handler_t handler = ^(xpc_object_t event) {
      take(to, event);
    };
    uint64_t token;
    uint64_t other = 0;
    bool failed = true;
    unsigned before;

    begin();
    memset(&t, 0, sizeof(t));
    side_own(UID_OF(1), ASID_OF(1));
    for (long at = 1; failed; at++) {
        fail_allocation(at);
        xpc_set_event_stream_handler("s", NULL, handler);
        failed = allocation_failed();
        if (failed) {
            EVENTUALLY(blocks_live() == 0 && dispatch_live() == 0);
            CHECK_INT(side_requests(), 0);
        }
    }
    EVENTUALLY(side_waiting() == 1);
    failed = true;
    for (long at = 1; failed; at++) {
        fail_allocation(at);
        xpc_set_event_stream_handler("s", NULL, handler);
        failed = allocation_failed();
    }
    CHECK_INT(side_count("s", SIDE_TAKE), 1);

    failed = true;
    for (long at = 1; failed; at++) {
        fail_allocation(at);
        xpc_set_event("s", "n", descriptor);
        failed = allocation_failed();
        fail_allocation(at);
        xpc_set_event("s", "gone", NULL);
        failed = allocation_failed() || failed;
    }
    CHECK(entry_is("n", descriptor, &other));

    token = subscribe("s", "a", 1);
    publisher = publisher_of("s", NULL, &r);
    xpc_event_publisher_activate(publisher);
    EVENTUALLY(barriers_of(&r) == 1);
    failed = true;
    for (long at = 1; failed; at++) {
        int error;

        fail_allocation(at);
        error = xpc_event_publisher_fire(publisher, token, descriptor);
        failed = allocation_failed();
        CHECK(error == 0 || error == ENOBUFS || (failed && error == ENOMEM));
        fail_allocation(at);
        xpc_event_publisher_set_throttling(publisher, 60);
        failed = allocation_failed() || failed;
    }
    CHECK_INT(side_limit("s"), 60);

    /* The library's thread has none for an event: it waits, and the handler gets the event. */
    EVENTUALLY(GET(t.calls) > 0 && side_queued("s") == 0 && side_waiting() == 2);
    before = GET(pauses);
    SET(went_without, 0);
    SET(short_of_memory, true);
    side_push("s", "late", descriptor);
    EVENTUALLY(GET(went_without) == 1);
    SET(short_of_memory, false);
    EVENTUALLY(side_queued("s") == 0 && side_waiting() == 2);
    CHECK(GET(pauses) > before);
    CHECK_INT(GET(t.misnamed), 0);
    xpc_release(descriptor);
    finish();
}

/* ---- fork ---- */

/* A child has the parent's objects, but none of its threads and none of its requests. */
static void test_fork(void)
{
    static struct record r;
    static struct record own;
    static struct taken t;
    static struct taken mine;
    xpc_object_t payload = payload_of(0);
    xpc_event_publisher_t publisher;
    uint64_t token;
    pid_t child;
    int status = -1;

    begin();
    memset(&t, 0, sizeof(t));
    memset(&mine, 0, sizeof(mine));
    token = subscribe("s", "a", 1);
    publisher = publisher_of("s", NULL, &r);
    xpc_event_publisher_activate(publisher);
    xpc_set_event_stream_handler("s", NULL, ^(xpc_object_t event) {
      take(&t, event);
    });
    EVENTUALLY(barriers_of(&r) == 1 && side_waiting() == 2);
    model_quiesce(true);
    child = fork();
    if (child == 0) {
        xpc_event_publisher_t second;
        int requests;

        model_quiesce(false);
        side_forked();
        xpc_atfork_child();
        alarm(20);
        requests = side_requests();
        /* The parent's publisher is not the child's: nothing is asked in its name. */
        if (xpc_event_publisher_fire(publisher, token, payload) != EPERM ||
            xpc_event_publisher_fire_noboost(publisher, token, payload) != EPERM) {
            _exit(1);
        }
        if (xpc_event_publisher_get_subscriber_asid(publisher, token) != -1 ||
            xpc_event_publisher_get_subscriber_uid(publisher, token) != (uid_t)-1) {
            _exit(2);
        }
        xpc_event_publisher_set_throttling(publisher, 1);
        xpc_event_publisher_activate(publisher);
        xpc_event_publisher_set_handler(publisher, NULL);
        xpc_event_publisher_set_error_handler(publisher, NULL);
        usleep(20000);
        if (side_requests() != requests) {
            _exit(3);
        }
        /* With a handler and a publisher of its own it asks for itself. */
        xpc_set_event_stream_handler("s", NULL, ^(xpc_object_t event) {
          take(&mine, event);
        });
        side_push("s", "n", NULL);
        for (int i = 0; i < 20000 && GET(mine.calls) == 0; i++) {
            usleep(500);
        }
        if (GET(mine.calls) != 1 || GET(t.calls) != 0) {
            _exit(4);
        }
        side_publisher_new("s");
        second = publisher_of("s", NULL, &own);
        xpc_event_publisher_activate(second);
        for (int i = 0; i < 20000 && barriers_of(&own) == 0; i++) {
            usleep(500);
        }
        if (count_of(&own) != 2 || xpc_event_publisher_fire(second, token, payload) != 0 ||
            xpc_event_publisher_get_subscriber_asid(second, token) != ASID_OF(1)) {
            _exit(5);
        }
        _exit(GET(failures) != 0 ? 6 : 0);
    }
    model_quiesce(false);
    CHECK(child > 0);
    CHECK_INT(waitpid(child, &status, 0), child);
    CHECK_INT(status, 0);
    /* The parent goes on as before. */
    CHECK_INT(xpc_event_publisher_fire(publisher, token, payload), 0);
    EVENTUALLY(GET(t.calls) == 1);
    CHECK_INT(xpc_event_publisher_get_subscriber_asid(publisher, token), ASID_OF(1));
    xpc_release(payload);
    finish();
}

/* ---- threads ---- */

static xpc_event_publisher_t crowd_publisher;
static uint64_t crowd_tokens[8];
static int crowd_calls;
static int crowd_done;

static void *stress(void *argument)
{
    uint32_t seed = (uint32_t)(uintptr_t)argument;
    xpc_object_t descriptor = descriptor_of(3);
    char name[16];

    snprintf(name, sizeof(name), "own%u", seed);
    for (int i = 0; i < 300; i++) {
        uint64_t token;

        seed = seed * 1103515245u + 12345u;
        token = crowd_tokens[(seed >> 16) % 8];
        switch ((seed >> 20) % 8) {
        case 0:
        case 1:
        case 2: {
            int error = xpc_event_publisher_fire(crowd_publisher, token, descriptor);

            CHECK(error == 0 || error == ENOBUFS || error == ESRCH);
            break;
        }
        case 3:
            (void)xpc_event_publisher_get_subscriber_asid(crowd_publisher, token);
            (void)xpc_event_publisher_get_subscriber_uid(crowd_publisher, token + 8);
            break;
        case 4:
            xpc_set_event("s", name, (seed >> 24) % 2 != 0 ? descriptor : NULL);
            break;
        case 5:
            xpc_set_event_stream_handler("s", NULL, ^(xpc_object_t event) {
              CHECK(xpc_dictionary_get_string(event, XPC_EVENT_KEY_NAME) != NULL);
              __atomic_add_fetch(&crowd_calls, 1, __ATOMIC_RELAXED);
            });
            break;
        case 6:
            side_unsubscribe("s", side_subscribe("s", "passing", descriptor, 1, 1));
            break;
        default:
            xpc_event_publisher_set_throttling(crowd_publisher, 32 + (seed >> 24) % 32);
            break;
        }
    }
    xpc_release(descriptor);
    __atomic_add_fetch(&crowd_done, 1, __ATOMIC_RELEASE);
    return NULL;
}

/* Several threads fire, ask and set while the handlers run on their queues. */
static void test_threads(void)
{
    static struct record r;
    pthread_t threads[4];
    char name[16];

    begin();
    SET(crowd_calls, 0);
    SET(crowd_done, 0);
    for (int i = 0; i < 8; i++) {
        snprintf(name, sizeof(name), "n%d", i);
        crowd_tokens[i] = subscribe("s", name, i);
    }
    crowd_publisher = xpc_event_publisher_create("s", NULL);
    record_init(&r);
    xpc_event_publisher_set_handler(crowd_publisher, ^(xpc_event_publisher_action_t action,
                                                       uint64_t token, xpc_object_t descriptor) {
      (void)descriptor;
      (void)xpc_event_publisher_get_subscriber_uid(crowd_publisher, token);
      note(&r, action, token);
    });
    xpc_event_publisher_activate(crowd_publisher);
    xpc_set_event_stream_handler("s", NULL, ^(xpc_object_t event) {
      (void)event;
      __atomic_add_fetch(&crowd_calls, 1, __ATOMIC_RELAXED);
    });
    for (uintptr_t i = 0; i < 4; i++) {
        CHECK_INT(pthread_create(&threads[i], NULL, stress, (void *)(i + 1)), 0);
    }
    for (int i = 0; i < 4; i++) {
        pthread_join(threads[i], NULL);
    }
    CHECK_INT(GET(crowd_done), 4);
    EVENTUALLY(side_queued("s") == 0 && side_waiting() == 2);
    CHECK(GET(crowd_calls) > 50);
    CHECK_INT(barriers_of(&r), 1);
    /* Every change was told: as many came as went, but for the first eight. */
    EVENTUALLY(adds_of(&r) - removes_of(&r) == side_subscriptions("s"));
    CHECK_INT(side_count("s", SIDE_TAKE), GET(crowd_calls) + 1);
    finish();
}

int main(void)
{
    int failed;

    setvbuf(stdout, NULL, _IOLBF, 0);
    /* A connection, for a descriptor that may not hold one, needs a task with ports. */
    task_enter(task_create(100, 501, 20));
    test_publisher();
    test_publisher_empty();
    test_restart();
    test_refused();
    test_throttling();
    test_fire();
    test_subscriber();
    test_replace();
    test_take_errors();
    test_set_event();
    test_nobody();
    test_gone_waiting();
    test_gone_at_work();
    test_many();
    test_lost();
    test_named();
    test_no_place();
    test_replaced_at_the_end();
    test_decode_no_memory();
    test_no_memory();
    test_fork();
    test_threads();
    failed = __atomic_load_n(&failures, __ATOMIC_RELAXED);
    printf("libxpc_events: %d checks, %d failed\n", __atomic_load_n(&checks, __ATOMIC_RELAXED),
           failed);
    return failed != 0;
}
