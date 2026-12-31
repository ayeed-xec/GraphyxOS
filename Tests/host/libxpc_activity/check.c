/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Libraries/libxpc/src/activity.c: the interface of <xpc/activity.h> with launchd's own
 * control.c and activity.c on the other side of the wire (side.c). run.sh compiles the
 * library with the names of the functions below, which also lose answers and count pauses.
 */

#include "busy.h"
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
#include <xpc/activity.h>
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

/* ---- the line to launchd ---- */

static unsigned lose_every; /* 0: none; else about one of so many exchanges fails */
static bool cut;            /* nobody is there */
static unsigned exchanges;
static unsigned lost;
static unsigned pauses;
static void (*when_empty)(void); /* called once with the answer that there is no activity */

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
    (void)time;
    (void)left;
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
    unsigned char *bytes;
    size_t length;

    (void)pipe;
    *reply = NULL;
    in_a_row = loses ? in_a_row + 1 : 0;
    if (__atomic_load_n(&cut, __ATOMIC_RELAXED)) {
        return EPIPE;
    }
    if (loses && (n >> 20) % 2 == 0) {
        return EIO; /* it never arrived */
    }
    if (!xpc_serialize(message, 7, XPC_MSG_FLAG_REPLY_EXPECTED, &request)) {
        return EINVAL;
    }
    if (!side_exchange(request.data, request.length, &bytes, &length)) {
        xpc_serialized_dispose(&request);
        return EPIPE;
    }
    xpc_serialized_dispose(&request);
    if (loses) {
        /* launchd did it, and nobody hears. */
        __atomic_add_fetch(&lost, 1, __ATOMIC_RELAXED);
        free(bytes);
        return EIO;
    }
    *reply = xpc_deserialize(bytes + sizeof(struct xpc_wire_header),
                             length - sizeof(struct xpc_wire_header), NULL, 0);
    free(bytes);
    if (*reply != NULL && strcmp(xpc_dictionary_get_string(message, "op"), "activity-next") == 0 &&
        xpc_dictionary_get_int64(*reply, "error") == ENOENT) {
        void (*call)(void) = __atomic_exchange_n(&when_empty, NULL, __ATOMIC_ACQ_REL);

        if (call != NULL) {
            call();
        }
    }
    return *reply != NULL ? 0 : EIO;
}

/* ---- */

struct seen {
    int calls;
    int states[8]; /* of the calls, by state */
    int inside;
};

static void note(struct seen *seen, xpc_activity_t activity)
{
    CHECK_INT(__atomic_add_fetch(&seen->inside, 1, __ATOMIC_ACQ_REL), 1);
    __atomic_add_fetch(&seen->states[xpc_activity_get_state(activity)], 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&seen->calls, 1, __ATOMIC_RELEASE);
}

static void left(struct seen *seen)
{
    __atomic_sub_fetch(&seen->inside, 1, __ATOMIC_ACQ_REL);
}

static int calls(const struct seen *seen)
{
    return __atomic_load_n(&seen->calls, __ATOMIC_ACQUIRE);
}

static int state_of(const char *name)
{
    return side_look(name).state;
}

/* The library has nothing any more: no block, no queue, no request. */
static void finish(void)
{
    __atomic_store_n(&lose_every, 0, __ATOMIC_RELAXED);
    EVENTUALLY(side_waiting() == 0);
    EVENTUALLY(blocks_live() == 0);
    EVENTUALLY(dispatch_live() == 0);
    EVENTUALLY(busy() == 0);
    __atomic_add_fetch(&failures, side_end(), __ATOMIC_RELAXED);
}

static xpc_object_t criteria_of(int64_t interval, int64_t delay)
{
    xpc_object_t criteria = xpc_dictionary_create(NULL, NULL, 0);

    if (interval != 0) {
        xpc_dictionary_set_int64(criteria, XPC_ACTIVITY_INTERVAL, interval);
    }
    if (delay >= 0) {
        xpc_dictionary_set_int64(criteria, XPC_ACTIVITY_DELAY, delay);
        xpc_dictionary_set_int64(criteria, XPC_ACTIVITY_GRACE_PERIOD, 0);
    }
    return criteria;
}

static void test_repeating(void)
{
    __block struct seen seen = {0};
    struct seen *s = &seen;
    xpc_object_t criteria = criteria_of(XPC_ACTIVITY_INTERVAL_1_HOUR, -1);
    struct side_activity at;

    side_begin();
    xpc_activity_register("hourly", criteria, ^(xpc_activity_t activity) {
      xpc_object_t copy = xpc_activity_copy_criteria(activity);

      note(s, activity);
      CHECK_INT(xpc_dictionary_get_int64(copy, XPC_ACTIVITY_INTERVAL), 3600);
      CHECK(!xpc_activity_should_defer(activity));
      CHECK_INT(state_of("hourly"), XPC_ACTIVITY_STATE_RUN);
      CHECK(busy() > 0);
      xpc_release(copy);
      left(s);
    });
    xpc_release(criteria);
    EVENTUALLY(side_waiting() == 1);
    /* What an interval implies. */
    at = side_look("hourly");
    CHECK(at.interval_ms == 3600000 && at.delay_ms == 1800000 && at.grace_ms == 1800000 &&
          at.repeating);
    /* Waiting is no work. The registration is work until launchd's answer is dealt with, which can
     * be a moment after launchd has the waiter. */
    EVENTUALLY(busy() == 0);
    side_pass(3599);
    CHECK_INT(calls(s), 0);
    for (int i = 1; i <= 3; i++) {
        side_pass(i == 1 ? 1 : 3600);
        EVENTUALLY(calls(s) == i && state_of("hourly") == XPC_ACTIVITY_STATE_WAIT);
        EVENTUALLY(side_waiting() == 1);
    }
    CHECK_INT(seen.states[XPC_ACTIVITY_STATE_RUN], 3);
    xpc_activity_unregister("hourly");
    CHECK_INT(state_of("hourly"), -ENOENT);
    side_pass(7200);
    finish();
    CHECK_INT(calls(s), 3);
}

/* One that runs once is over after its handler, or when CONTINUE ends. */
static void test_continue(void)
{
    __block struct seen seen = {0};
    __block xpc_activity_t kept = NULL;
    struct seen *s = &seen;
    xpc_activity_t *k = &kept;
    xpc_object_t criteria = criteria_of(0, 5);
    xpc_object_t copy;

    side_begin();
    xpc_activity_register("once", criteria, ^(xpc_activity_t activity) {
      note(s, activity);
      left(s);
    });
    EVENTUALLY(side_waiting() == 1);
    side_pass(5);
    EVENTUALLY(calls(s) == 1 && state_of("once") == -ENOENT && blocks_live() == 0);

    xpc_activity_register("long", criteria, ^(xpc_activity_t activity) {
      note(s, activity);
      CHECK(xpc_activity_set_state(activity, XPC_ACTIVITY_STATE_CONTINUE));
      CHECK(!xpc_activity_set_state(activity, XPC_ACTIVITY_STATE_CONTINUE));
      CHECK(!xpc_activity_set_state(activity, XPC_ACTIVITY_STATE_RUN));
      left(s);
      __atomic_store_n(k, xpc_retain(activity), __ATOMIC_RELEASE);
    });
    xpc_release(criteria);
    EVENTUALLY(side_waiting() == 1);
    side_pass(5);
    EVENTUALLY(__atomic_load_n(k, __ATOMIC_ACQUIRE) != NULL);
    side_pass(1000);
    CHECK_INT(state_of("long"), XPC_ACTIVITY_STATE_CONTINUE);
    /* It goes on after its handler: the process may not be ended as an idle one. */
    EVENTUALLY(busy() == 1);
    CHECK_INT(xpc_activity_get_state(kept), XPC_ACTIVITY_STATE_CONTINUE);
    copy = xpc_activity_copy_criteria(kept);
    CHECK_INT(xpc_dictionary_get_int64(copy, XPC_ACTIVITY_DELAY), 5);
    xpc_release(copy);
    CHECK(xpc_activity_set_state(kept, XPC_ACTIVITY_STATE_DONE));
    CHECK_INT(busy(), 0);
    CHECK(!xpc_activity_set_state(kept, XPC_ACTIVITY_STATE_DEFER));
    CHECK_INT(xpc_activity_get_state(kept), XPC_ACTIVITY_STATE_DONE);
    CHECK_INT(state_of("long"), -ENOENT);
    CHECK(xpc_activity_copy_criteria(kept) == NULL);
    xpc_release(kept);
    finish();
    CHECK_INT(calls(s), 2);
}

static void test_defer(void)
{
    __block struct seen seen = {0};
    struct seen *s = &seen;
    xpc_object_t criteria = criteria_of(0, 0);

    side_begin();
    xpc_activity_register("shy", criteria, ^(xpc_activity_t activity) {
      note(s, activity);
      if (calls(s) == 1) {
          CHECK(xpc_activity_set_state(activity, XPC_ACTIVITY_STATE_DEFER));
          CHECK(!xpc_activity_set_state(activity, XPC_ACTIVITY_STATE_DONE));
      }
      left(s);
    });
    xpc_release(criteria);
    EVENTUALLY(calls(s) == 1 && state_of("shy") == XPC_ACTIVITY_STATE_WAIT);
    EVENTUALLY(side_waiting() == 1);
    side_pass(59);
    CHECK_INT(calls(s), 1);
    side_pass(1);
    EVENTUALLY(calls(s) == 2 && state_of("shy") == -ENOENT);
    finish();
}

/* A job that is started for what its earlier process registered. */
static void test_check_in(void)
{
    __block struct seen seen = {0};
    __block struct seen other = {0};
    struct seen *s = &seen;
    struct seen *o = &other;
    xpc_object_t criteria = criteria_of(0, 0);

    side_begin();
    side_register("known", 100, 600);
    side_job_ends();
    side_pass(100);
    CHECK_INT(side_job_runs(), 2);
    /* The other one makes the library ask, before "known" has a handler. */
    xpc_activity_register("other", criteria, ^(xpc_activity_t activity) {
      note(o, activity);
      left(o);
    });
    EVENTUALLY(calls(o) == 1);
    CHECK_INT(state_of("known"), XPC_ACTIVITY_STATE_WAIT);
    xpc_activity_register("known", XPC_ACTIVITY_CHECK_IN, ^(xpc_activity_t activity) {
      note(s, activity);
      if (xpc_activity_get_state(activity) == XPC_ACTIVITY_STATE_CHECK_IN) {
          xpc_object_t copy = xpc_activity_copy_criteria(activity);

          CHECK_INT(calls(s), 1);
          CHECK_INT(xpc_dictionary_get_int64(copy, XPC_ACTIVITY_DELAY), 100);
          CHECK_INT(xpc_dictionary_get_int64(copy, XPC_ACTIVITY_INTERVAL), 600);
          CHECK(xpc_dictionary_get_bool(copy, XPC_ACTIVITY_REPEATING));
          xpc_release(copy);
          CHECK(!xpc_activity_set_state(activity, XPC_ACTIVITY_STATE_DONE));
      }
      left(s);
    });
    EVENTUALLY(calls(s) == 2 && state_of("known") == XPC_ACTIVITY_STATE_WAIT);
    CHECK_INT(seen.states[XPC_ACTIVITY_STATE_CHECK_IN], 1);
    CHECK_INT(seen.states[XPC_ACTIVITY_STATE_RUN], 1);

    /* Nothing there: no criteria, and the handler can give some. */
    xpc_activity_register("new", XPC_ACTIVITY_CHECK_IN, ^(xpc_activity_t activity) {
      note(o, activity);
      if (xpc_activity_get_state(activity) == XPC_ACTIVITY_STATE_CHECK_IN) {
          CHECK(xpc_activity_copy_criteria(activity) == NULL);
          CHECK_INT(state_of("new"), -ENOENT);
          xpc_activity_set_criteria(activity, criteria);
      }
      left(o);
    });
    EVENTUALLY(calls(o) == 3 && state_of("new") == -ENOENT);
    CHECK_INT(other.states[XPC_ACTIVITY_STATE_CHECK_IN], 1);
    xpc_activity_unregister("known");
    EVENTUALLY(blocks_live() == 0);
    xpc_release(criteria);
    finish();
}

/* What a handler does to its own activity. */
static void test_again(void)
{
    __block struct seen seen = {0};
    __block struct seen second = {0};
    struct seen *s = &seen;
    struct seen *t = &second;
    xpc_object_t criteria = criteria_of(0, 5);

    side_begin();
    /* Itself once more, with the same criteria and another handler. */
    xpc_activity_register("again", criteria, ^(xpc_activity_t activity) {
      note(s, activity);
      xpc_activity_register("again", criteria, ^(xpc_activity_t next) {
        note(t, next);
        left(t);
      });
      EVENTUALLY(side_look("again").delay_ms == 5000);
      left(s);
    });
    EVENTUALLY(side_waiting() == 1);
    side_pass(5);
    EVENTUALLY(calls(s) == 1);
    EVENTUALLY(side_waiting() == 1);
    for (int i = 0; i < 2000 && calls(t) == 0; i++) {
        side_pass(5);
        usleep(500);
    }
    EVENTUALLY(calls(t) == 1 && state_of("again") == -ENOENT);
    CHECK_INT(calls(s), 1);

    /* Other criteria, and the end of itself. */
    xpc_activity_register("change", criteria, ^(xpc_activity_t activity) {
      note(s, activity);
      if (calls(s) == 2) {
          xpc_object_t later = criteria_of(0, 50);
          xpc_object_t copy;

          xpc_activity_set_criteria(activity, later);
          copy = xpc_activity_copy_criteria(activity);
          CHECK_INT(xpc_dictionary_get_int64(copy, XPC_ACTIVITY_DELAY), 50);
          xpc_release(copy);
          xpc_release(later);
      }
      else {
          xpc_activity_unregister("change");
          CHECK(xpc_activity_set_state(activity, XPC_ACTIVITY_STATE_CONTINUE));
      }
      left(s);
    });
    EVENTUALLY(side_waiting() == 1);
    side_pass(5);
    EVENTUALLY(calls(s) == 2 && state_of("change") == XPC_ACTIVITY_STATE_WAIT);
    CHECK_INT(side_look("change").delay_ms, 50000);
    EVENTUALLY(side_waiting() == 1);
    side_pass(49);
    CHECK_INT(calls(s), 2);
    side_pass(1);
    EVENTUALLY(calls(s) == 3 && state_of("change") == -ENOENT);
    xpc_release(criteria);
    finish();
}

/* The handler of a new registration waits for the old one, also when that has said DONE. */
static void test_replaced(void)
{
    __block struct seen seen = {0};
    struct seen *s = &seen;
    xpc_object_t criteria = criteria_of(0, 0);

    side_begin();
    xpc_activity_register("two", criteria, ^(xpc_activity_t activity) {
      long before;

      note(s, activity);
      CHECK(xpc_activity_set_state(activity, XPC_ACTIVITY_STATE_DONE));
      before = busy();
      xpc_activity_register("two", criteria, ^(xpc_activity_t next) {
        note(s, next);
        left(s);
      });
      /* launchd does not know of it yet. */
      CHECK_INT(busy(), before + 1);
      usleep(100000);
      CHECK_INT(calls(s), 1);
      left(s);
    });
    EVENTUALLY(calls(s) == 2 && state_of("two") == -ENOENT);
    EVENTUALLY(blocks_live() == 0);
    /* And one that is unregistered while its handler works. */
    xpc_activity_register("two", criteria, ^(xpc_activity_t activity) {
      note(s, activity);
      xpc_activity_unregister("two");
      xpc_activity_register("two", criteria, ^(xpc_activity_t next) {
        note(s, next);
        left(s);
      });
      usleep(100000);
      CHECK_INT(calls(s), 3);
      left(s);
    });
    EVENTUALLY(calls(s) == 4 && state_of("two") == -ENOENT);
    xpc_release(criteria);
    finish();
}

static void test_shutdown(void)
{
    __block struct seen seen = {0};
    __block xpc_activity_t kept = NULL;
    struct seen *s = &seen;
    xpc_activity_t *k = &kept;
    xpc_object_t criteria = criteria_of(0, 0);

    side_begin();
    xpc_dictionary_set_bool(criteria, XPC_ACTIVITY_REQUIRE_SCREEN_SLEEP, true);
    xpc_dictionary_set_string(criteria, XPC_ACTIVITY_PRIORITY, XPC_ACTIVITY_PRIORITY_UTILITY);
    xpc_dictionary_set_string(criteria, XPC_ACTIVITY_PRIORITY, XPC_ACTIVITY_PRIORITY_UTILITY);
    xpc_activity_register("long", criteria, ^(xpc_activity_t activity) {
      note(s, activity);
      CHECK(xpc_activity_set_state(activity, XPC_ACTIVITY_STATE_CONTINUE));
      left(s);
      __atomic_store_n(k, xpc_retain(activity), __ATOMIC_RELEASE);
    });
    xpc_release(criteria);
    EVENTUALLY(__atomic_load_n(k, __ATOMIC_ACQUIRE) != NULL);
    CHECK(side_logged("RequireScreenSleep: not supported"));
    CHECK(side_logged("Priority: not supported"));
    CHECK(!side_logged("RequireBatteryLevel"));
    CHECK(!xpc_activity_should_defer(kept));
    side_shut_down();
    CHECK(xpc_activity_should_defer(kept));
    CHECK(xpc_activity_set_state(kept, XPC_ACTIVITY_STATE_DEFER));
    CHECK_INT(state_of("long"), XPC_ACTIVITY_STATE_WAIT);
    xpc_activity_unregister("long");
    xpc_release(kept);
    finish();
}

/* Answers and requests get lost. Each interval is still served once, and none is stuck. */
static void test_lost(void)
{
    enum { NAMES = 4, ROUNDS = 60 };
    static const char *const names[NAMES] = {"a", "b", "c", "d"};
    static struct seen seen[NAMES];
    xpc_object_t criteria = criteria_of(60, 60);

    side_begin();
    memset(seen, 0, sizeof(seen));
    __atomic_store_n(&lost, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&lose_every, 4, __ATOMIC_RELAXED);
    for (int i = 0; i < NAMES; i++) {
        struct seen *s = &seen[i];

        xpc_activity_register(names[i], criteria, ^(xpc_activity_t activity) {
          note(s, activity);
          left(s);
        });
        EVENTUALLY(state_of(names[i]) == XPC_ACTIVITY_STATE_WAIT);
    }
    for (int round = 1; round <= ROUNDS; round++) {
        side_pass(60);
        for (int i = 0; i < NAMES; i++) {
            EVENTUALLY(calls(&seen[i]) == round && state_of(names[i]) == XPC_ACTIVITY_STATE_WAIT);
        }
    }
    CHECK(__atomic_load_n(&lost, __ATOMIC_RELAXED) > 50);
    for (int i = 0; i < NAMES; i++) {
        xpc_activity_unregister(names[i]);
        CHECK_INT(state_of(names[i]), -ENOENT);
    }
    xpc_release(criteria);
    finish();
}

static void test_wrong(void)
{
    __block struct seen seen = {0};
    struct seen *s = &seen;
    xpc_object_t criteria = criteria_of(0, 0);
    xpc_object_t string = xpc_string_create("x");
    xpc_object_t wrong = criteria_of(0, 0);
    char name[200];
    xpc_activity_handler_t handler = ^(xpc_activity_t activity) {
      note(s, activity);
      left(s);
    };

    side_begin();
    xpc_activity_register(NULL, criteria, handler);
    xpc_activity_register("x", NULL, handler);
    xpc_activity_register("x", string, handler);
    xpc_activity_register("x", criteria, NULL);
    xpc_activity_unregister(NULL);
    xpc_activity_unregister("x");
    CHECK_INT(xpc_activity_get_state(string), XPC_ACTIVITY_STATE_DONE);
    CHECK_INT(xpc_activity_get_state(NULL), XPC_ACTIVITY_STATE_DONE);
    CHECK(!xpc_activity_set_state(string, XPC_ACTIVITY_STATE_DONE));
    CHECK(!xpc_activity_set_state(NULL, XPC_ACTIVITY_STATE_DONE));
    CHECK(!xpc_activity_should_defer(string));
    CHECK(xpc_activity_copy_criteria(string) == NULL);
    xpc_activity_set_criteria(string, criteria);
    /* launchd says no: there is no handler left behind. */
    memset(name, 'n', sizeof(name));
    name[sizeof(name) - 1] = '\0';
    xpc_activity_register(name, criteria, handler);
    xpc_dictionary_set_bool(wrong, XPC_ACTIVITY_REPEATING, true);
    xpc_activity_register("x", wrong, handler);
    finish();
    CHECK_INT(calls(s), 0);
    xpc_release(criteria);
    xpc_release(string);
    xpc_release(wrong);
}

/* launchd is not there: the thread gives up, and the next registration starts another. */
static void test_nobody(void)
{
    __block struct seen seen = {0};
    __block struct seen other = {0};
    struct seen *s = &seen;
    struct seen *o = &other;
    xpc_object_t criteria = criteria_of(0, 1000);
    xpc_object_t now = criteria_of(0, 0);
    unsigned before;

    side_begin();
    xpc_activity_register("a", criteria, ^(xpc_activity_t activity) {
      note(s, activity);
      left(s);
    });
    EVENTUALLY(side_waiting() == 1);
    __atomic_store_n(&cut, true, __ATOMIC_RELAXED);
    /* Its answer goes to a thread that finds nobody afterwards. */
    side_register("a", 0, 0);
    before = __atomic_load_n(&pauses, __ATOMIC_RELAXED);
    EVENTUALLY(__atomic_load_n(&pauses, __ATOMIC_RELAXED) >= before + 20);
    usleep(20000);
    __atomic_store_n(&cut, false, __ATOMIC_RELAXED);
    /* Both are due, and may run at the same time. */
    xpc_activity_register("b", now, ^(xpc_activity_t activity) {
      note(o, activity);
      left(o);
    });
    EVENTUALLY(state_of("b") == -ENOENT && calls(o) == 1);
    EVENTUALLY(state_of("a") == -ENOENT && calls(s) == 1);
    xpc_activity_unregister("a");
    xpc_release(criteria);
    xpc_release(now);
    finish();
}

/* One that has no handler here is put off, and is not in the way of the others. */
static void test_unknown(void)
{
    __block struct seen seen = {0};
    struct seen *s = &seen;
    xpc_object_t criteria = criteria_of(0, 0);

    side_begin();
    side_register("strange", 0, 0);
    xpc_activity_register("a", criteria, ^(xpc_activity_t activity) {
      note(s, activity);
      left(s);
    });
    EVENTUALLY(calls(s) == 1 && state_of("a") == -ENOENT);
    EVENTUALLY(side_waiting() == 1 && state_of("strange") == XPC_ACTIVITY_STATE_WAIT);
    xpc_activity_unregister("strange");
    finish();
    xpc_release(criteria);
}

/* The thread hears that nothing is left, and before it ends there is something again. */
static struct seen late;

static void register_late(void)
{
    side_register("late", 0, 0);
    xpc_activity_register("late", XPC_ACTIVITY_CHECK_IN, ^(xpc_activity_t activity) {
      note(&late, activity);
      left(&late);
    });
    EVENTUALLY(calls(&late) == 1);
}

static void test_late(void)
{
    xpc_object_t criteria = criteria_of(0, 0);

    side_begin();
    __atomic_store_n(&when_empty, register_late, __ATOMIC_RELEASE);
    xpc_activity_register("early", criteria, ^(xpc_activity_t activity) {
      (void)activity;
    });
    EVENTUALLY(calls(&late) == 2 && state_of("late") == -ENOENT);
    CHECK_INT(late.states[XPC_ACTIVITY_STATE_RUN], 1);
    finish();
    xpc_release(criteria);
}

/* Each allocation of the calling thread in turn. */
static void test_no_memory(void)
{
    __block xpc_activity_t kept = NULL;
    xpc_activity_t *k = &kept;
    xpc_object_t criteria = criteria_of(0, 0);
    xpc_object_t more = criteria_of(0, 7);
    bool failed = true;

    side_begin();
    for (long at = 1; failed; at++) {
        fail_allocation(at);
        xpc_activity_register("a", criteria, ^(xpc_activity_t activity) {
          (void)xpc_activity_set_state(activity, XPC_ACTIVITY_STATE_CONTINUE);
          __atomic_store_n(k, xpc_retain(activity), __ATOMIC_RELEASE);
        });
        failed = allocation_failed();
        if (!failed) {
            EVENTUALLY(__atomic_load_n(k, __ATOMIC_ACQUIRE) != NULL);
            break;
        }
        EVENTUALLY(blocks_live() == 0 || __atomic_load_n(k, __ATOMIC_ACQUIRE) != NULL);
        if (__atomic_load_n(k, __ATOMIC_ACQUIRE) != NULL) {
            /* It failed in what is tried again. */
            (void)xpc_activity_set_state(kept, XPC_ACTIVITY_STATE_DONE);
            xpc_release(kept);
            kept = NULL;
            EVENTUALLY(state_of("a") == -ENOENT);
        }
    }
    for (long at = 1, some = 1; some != 0; at++) {
        xpc_object_t copy;

        fail_allocation(at);
        copy = xpc_activity_copy_criteria(kept);
        some = allocation_failed();
        xpc_release(copy);
        fail_allocation(at);
        xpc_activity_set_criteria(kept, more);
        some += allocation_failed();
        fail_allocation(at);
        (void)xpc_activity_should_defer(kept);
        some += allocation_failed();
        CHECK_INT(state_of("a"), XPC_ACTIVITY_STATE_CONTINUE);
    }
    CHECK_INT(side_look("a").delay_ms, 7000);
    /* The end has to arrive in spite of it. */
    fail_allocation(1);
    CHECK(xpc_activity_set_state(kept, XPC_ACTIVITY_STATE_DONE));
    CHECK(allocation_failed());
    CHECK_INT(state_of("a"), XPC_ACTIVITY_STATE_WAIT);
    fail_allocation(1);
    xpc_activity_unregister("a");
    CHECK(allocation_failed());
    CHECK_INT(state_of("a"), -ENOENT);
    xpc_release(kept);
    xpc_release(criteria);
    xpc_release(more);
    finish();
}

/* The end of an activity arrives whichever allocation fails. */
static void test_no_memory_for_reports(void)
{
    static const xpc_activity_state_t ends[] = {XPC_ACTIVITY_STATE_DONE, XPC_ACTIVITY_STATE_DEFER};
    xpc_object_t criteria = criteria_of(0, 0);

    side_begin();
    for (int e = 0; e < 2; e++) {
        bool failed = true;

        for (long at = 1; failed; at++) {
            __block xpc_activity_t kept = NULL;
            xpc_activity_t *k = &kept;

            xpc_activity_register("a", criteria, ^(xpc_activity_t activity) {
              (void)xpc_activity_set_state(activity, XPC_ACTIVITY_STATE_CONTINUE);
              __atomic_store_n(k, xpc_retain(activity), __ATOMIC_RELEASE);
            });
            EVENTUALLY(__atomic_load_n(k, __ATOMIC_ACQUIRE) != NULL);
            fail_allocation(at);
            CHECK(xpc_activity_set_state(kept, ends[e]));
            failed = allocation_failed();
            CHECK_INT(state_of("a"), e == 0 ? -ENOENT : XPC_ACTIVITY_STATE_WAIT);
            fail_allocation(at);
            xpc_activity_unregister("a");
            (void)allocation_failed();
            CHECK_INT(state_of("a"), -ENOENT);
            xpc_release(kept);
            EVENTUALLY(blocks_live() == 0);
        }
    }
    xpc_release(criteria);
    finish();
}

/* A child of fork has the parent's objects, but none of its threads. */
static void test_fork(void)
{
    __block xpc_activity_t kept = NULL;
    xpc_activity_t *k = &kept;
    xpc_object_t criteria = criteria_of(0, 0);
    pid_t child;
    int status = -1;

    side_begin();
    xpc_activity_register("a", criteria, ^(xpc_activity_t activity) {
      (void)xpc_activity_set_state(activity, XPC_ACTIVITY_STATE_CONTINUE);
      __atomic_store_n(k, xpc_retain(activity), __ATOMIC_RELEASE);
    });
    EVENTUALLY(__atomic_load_n(k, __ATOMIC_ACQUIRE) != NULL);
    EVENTUALLY(side_waiting() == 1);
    model_quiesce(true);
    child = fork();
    if (child == 0) {
        __block struct seen own = {0};
        struct seen *o = &own;

        side_forked(4242);
        xpc_atfork_child();
        alarm(20);
        /* With activities of its own, too, the parent's are none of its business. */
        xpc_activity_register("b", criteria, ^(xpc_activity_t activity) {
          note(o, activity);
          left(o);
        });
        for (int i = 0; i < 20000 && calls(o) == 0; i++) {
            usleep(500);
        }
        if (calls(o) != 1) {
            _exit(2);
        }
        if (xpc_activity_set_state(kept, XPC_ACTIVITY_STATE_DONE) ||
            xpc_activity_should_defer(kept) || xpc_activity_copy_criteria(kept) != NULL) {
            _exit(1);
        }
        xpc_activity_set_criteria(kept, criteria);
        xpc_activity_unregister("a");
        _exit(0);
    }
    model_quiesce(false);
    CHECK(child > 0);
    CHECK_INT(waitpid(child, &status, 0), child);
    CHECK_INT(status, 0);
    CHECK(xpc_activity_set_state(kept, XPC_ACTIVITY_STATE_DONE));
    xpc_release(kept);
    xpc_release(criteria);
    finish();
}

/* The end of a registration that launchd has not heard of yet. */
static void test_at_once(void)
{
    __block struct seen seen = {0};
    struct seen *s = &seen;
    xpc_object_t criteria = criteria_of(0, 1000);

    side_begin();
    for (int i = 0; i < 200; i++) {
        xpc_activity_register("a", criteria, ^(xpc_activity_t activity) {
          note(s, activity);
          left(s);
        });
        xpc_activity_unregister("a");
    }
    EVENTUALLY(blocks_live() == 0);
    CHECK_INT(state_of("a"), -ENOENT);
    finish();
    CHECK_INT(calls(s), 0);
    xpc_release(criteria);
}

/* Several threads register, end and change the same few names, and time passes. */
static struct seen crowd[3];
/* Until the last handler has ended: a block does not keep what it uses. */
static xpc_object_t crowd_soon;
static xpc_object_t crowd_often;
static int left_over;

static void *stress(void *argument)
{
    static const char *const names[3] = {"p", "q", "r"};
    uint32_t seed = (uint32_t)(uintptr_t)argument;
    xpc_object_t soon = crowd_soon;
    xpc_object_t often = crowd_often;

    for (int i = 0; i < 400; i++) {
        int n;

        /* Without it each registration is replaced before launchd has heard of it. */
        usleep(200);
        seed = seed * 1103515245u + 12345u;
        n = (int)((seed >> 16) % 3);
        switch ((seed >> 20) % 5) {
        case 0:
        case 1: {
            uint32_t how = seed >> 24;

            xpc_activity_register(
                names[n], how % 2 != 0 ? soon : often, ^(xpc_activity_t activity) {
                  __atomic_add_fetch(&crowd[n].calls, 1, __ATOMIC_RELAXED);
                  if (how % 4 == 0) {
                      (void)xpc_activity_set_state(activity, XPC_ACTIVITY_STATE_DEFER);
                  }
                  else if (how % 4 == 1) {
                      xpc_activity_set_criteria(activity, often);
                  }
                });
            break;
        }
        case 2:
            xpc_activity_unregister(names[n]);
            break;
        default:
            side_pass(1 + (seed >> 26));
            break;
        }
    }
    __atomic_add_fetch(&left_over, 1, __ATOMIC_RELEASE);
    while (__atomic_load_n(&left_over, __ATOMIC_ACQUIRE) < 4) {
        usleep(500);
    }
    return NULL;
}

static void test_threads(void)
{
    pthread_t threads[4];

    side_begin();
    memset(crowd, 0, sizeof(crowd));
    left_over = 0;
    crowd_soon = criteria_of(0, 1);
    crowd_often = criteria_of(2, 1);
    __atomic_store_n(&lose_every, 50, __ATOMIC_RELAXED);
    for (uintptr_t i = 0; i < 4; i++) {
        CHECK_INT(pthread_create(&threads[i], NULL, stress, (void *)(i + 1)), 0);
    }
    for (int i = 0; i < 4; i++) {
        pthread_join(threads[i], NULL);
    }
    __atomic_store_n(&lose_every, 0, __ATOMIC_RELAXED);
    xpc_activity_unregister("p");
    xpc_activity_unregister("q");
    xpc_activity_unregister("r");
    EVENTUALLY(blocks_live() == 0);
    CHECK(state_of("p") == -ENOENT && state_of("q") == -ENOENT && state_of("r") == -ENOENT);
    finish();
    CHECK(crowd[0].calls + crowd[1].calls + crowd[2].calls > 20);
    xpc_release(crowd_soon);
    xpc_release(crowd_often);
}

int main(void)
{
    int failed;

    setvbuf(stdout, NULL, _IOLBF, 0);
    test_repeating();
    test_continue();
    test_defer();
    test_check_in();
    test_again();
    test_replaced();
    test_shutdown();
    test_lost();
    test_wrong();
    test_nobody();
    test_unknown();
    test_late();
    test_no_memory();
    test_no_memory_for_reports();
    test_fork();
    test_at_once();
    test_threads();
    /* The thread that asks launchd for activities may still be on its way out. */
    failed = __atomic_load_n(&failures, __ATOMIC_RELAXED);
    printf("libxpc_activity: %d checks, %d failed\n", __atomic_load_n(&checks, __ATOMIC_RELAXED),
           failed);
    return failed != 0;
}
