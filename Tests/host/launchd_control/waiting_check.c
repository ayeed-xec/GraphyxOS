/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Answers that wait. The fake frees the service or ends the domain in the call that
 * takes the waiter, so a record that kept a pointer to either is caught.
 */

#include "control_check.h"
#include "samples.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define ID 77u

static struct world w;
static struct message m;

static control_reply_t ask(uid_t euid, const char *op, const char *target)
{
    message_begin(&m, ID);
    message_add(&m, "version", "u", (uint64_t)1, "op", "s", op, "target", "s", target, NULL);
    if (strcmp(op, "remove") == 0) {
        message_add(&m, "label", "s", "a", NULL);
    }
    return world_send(&w, m.bytes, m.length, euid, 0);
}

static void check_last(int line, const char *want)
{
    char *text = w.bytes != NULL ? reply_text(w.bytes, w.length, ID) : NULL;

    checks++;
    if (text == NULL || strcmp(text, want) != 0) {
        failures++;
        printf("%s:%d: failed: got %s\n    want %s\n", __FILE__, line,
               text != NULL ? text : "nothing", want);
    }
    free(text);
}

static const struct {
    const char *op;
    const char *target;
    const char *done; /* the reply to success, with pid 88 */
    bool saves;
} cases[] = {
    {"bootstrap", "user/700", "{version:1u error:0}", false},
    {"bootout", "system/a", "{version:1u error:0}", false},
    {"bootout", "gui/501", "{version:1u error:0}", false},
    {"remove", "system", "{version:1u error:0}", false},
    {"kickstart", "system/a", "{version:1u error:0 pid:88}", false},
    {"enable", "system/a", "{version:1u error:0 saved:true}", true},
    {"disable", "system/a", "{version:1u error:0 saved:true}", true},
};

#define CASES (sizeof(cases) / sizeof(cases[0]))

static void test_answers(void)
{
    for (size_t n = 0; n < CASES * 4; n++) {
        bool later = (n & 1) != 0;
        bool fails = (n & 2) != 0;
        control_reply_t right;
        char late[128];

        sample_world(&w);
        w.when = later ? WAIT_LATER : WAIT_NOW;
        w.wait_error = fails ? EINPROGRESS : 0;
        w.wait_pid = fails ? 0 : 88;
        right = ask(0, cases[n / 4].op, cases[n / 4].target);
        CHECK_INT(w.changes, 1);
        CHECK_INT(w.answered[right], !later);
        if (later) {
            /* Other requests go on meanwhile. */
            CHECK(w.answered[ask(0, "print", "user/502")]);
            world_answer(&w, w.wait_error, w.wait_pid);
        }
        CHECK_INT(w.answered[right], 1);
        if (!fails) {
            check_last(__LINE__, cases[n / 4].done);
        }
        else {
            (void)snprintf(late, sizeof(late),
                           cases[n / 4].saves ? "{version:1u error:0 saved:false "
                                                "reason:\"the setting was not written: error %d\"}"
                                              : "{version:1u error:%d reason:\"not finished yet\"}",
                           EINPROGRESS);
            check_last(__LINE__, late);
        }
        world_end(&w);
    }
}

/* The end of a job is told once, with all that is known of it, and is no short wait. */
static void test_exit(void)
{
    control_reply_t right;

    for (int later = 0; later < 2; later++) {
        sample_world(&w);
        w.when = later ? WAIT_LATER : WAIT_NOW;
        w.wait_error = 0;
        right = ask(0, "wait-exit", "system/a");
        CHECK_INT(w.answered[right], !later);
        if (later) {
            world_answer(&w, 0, 88);
        }
        CHECK_INT(w.answered[right], 1);
        check_last(__LINE__, "{version:1u error:0 pid:88 status:-1 signal:9 reason_space:1u "
                             "reason_code:9u ran_ms:1234u by_launchd:true timed_out:false}");
        world_end(&w);
    }
    sample_world(&w);
    w.when = WAIT_NOW;
    w.wait_error = MANAGE_NO_SERVICE;
    (void)ask(0, "wait-exit", "system/a");
    check_last(__LINE__, "{version:1u error:113}");
    world_end(&w);

    /* Many of them leave room for the others of the same user. */
    sample_world(&w);
    w.when = WAIT_LATER;
    w.wait_error = 0;
    for (int i = 0; i < 20; i++) {
        right = ask(501, "wait-exit", "user/501/u");
        CHECK_INT(w.answered[right], 0);
    }
    right = ask(501, "kickstart", "user/501/u");
    CHECK_INT(w.answered[right], 0);
    world_answer(&w, 0, 88);
    CHECK_INT(w.answered[right], 1);
    world_end(&w);
}

/* control_destroy drops the replies; the records go when their waiters are called. */
static void test_destroy(void)
{
    static const char *const asked[][2] = {{"kickstart", "system/b"},   {"enable", "system/q"},
                                           {"bootout", "system/a"},     {"disable", "gui/501/q"},
                                           {"kickstart", "user/501/u"}, {"bootout", "gui/501"},
                                           {"bootstrap", "gui/700"}};
    const size_t count = sizeof(asked) / sizeof(asked[0]);

    sample_world(&w);
    w.when = WAIT_LATER;
    for (size_t i = 0; i < count; i++) {
        (void)ask(0, asked[i][0], asked[i][1]);
    }
    CHECK_INT(w.nanswered, 0);
    CHECK_INT(w.nservices + w.noverrides, count);
    control_destroy(w.control);
    w.control = NULL;
    CHECK_INT(w.nanswered, count);
    CHECK_INT(w.ndropped, count);
    world_answer(&w, 0, 1);
    CHECK_INT(w.nanswered, count);
    world_end(&w);
}

static control_reply_t load(uid_t euid, uint64_t scope)
{
    message_begin(&m, ID);
    message_add(&m, "version", "u", (uint64_t)1, "op", "s", "bootstrap", "plist", "d", "n",
                (size_t)1, NULL);
    return world_send(&w, m.bytes, m.length, euid, scope);
}

/* The job is loaded whatever becomes of the wait, and the answer says no more than that. */
static void test_ready(void)
{
    static const char loaded[] = "{version:1u error:0 label:\"n\" disabled:false}";
    static const int ends[] = {0, EINPROGRESS, MANAGE_NO_SERVICE};
    control_reply_t right;

    for (size_t i = 0; i < sizeof(ends) / sizeof(ends[0]); i++) {
        sample_world(&w);
        w.unready = true;
        w.when = WAIT_LATER;
        right = load(0, 0);
        CHECK_INT(w.changes, 1);
        CHECK_INT(w.answered[right], 0);
        CHECK(w.answered[ask(0, "print", "user/502")]);
        world_answer(&w, ends[i], 0);
        CHECK_INT(w.answered[right], 1);
        check_last(__LINE__, loaded);
        world_end(&w);
    }

    /* Without a place to wait it is said at once. */
    sample_world(&w);
    w.when = WAIT_LATER;
    for (unsigned i = 0; i < 16; i++) {
        (void)ask(501, "kickstart", "user/501/u");
    }
    w.unready = true;
    right = load(501, 2);
    CHECK_INT(w.answered[right], 1);
    check_last(__LINE__, loaded);
    CHECK_INT(w.nservices, 16);

    /* The record of a destroyed control answers nothing. */
    right = load(0, 0);
    CHECK_INT(w.answered[right], 0);
    control_destroy(w.control);
    w.control = NULL;
    CHECK_INT(w.answered[right], 1);
    world_answer(&w, 0, 0);
    CHECK_INT(w.answered[right], 1);
    world_end(&w);
}

static void check_again(int line, uid_t euid, const char *op, const char *target)
{
    unsigned changes = w.changes;

    (void)ask(euid, op, target);
    CHECK_INT(w.changes, changes);
    check_last(line, "{version:1u error:11 reason:\"too many requests wait for an answer\"}");
}

static void test_limits(void)
{
    static const char *const targets[] = {"user/501/u", "gui/501/g"};

    CHECK_INT(EAGAIN, 11); /* for check_again */
    sample_world(&w);
    w.when = WAIT_LATER;
    for (int round = 0; round < 3; round++) {
        struct service_waiter *one;
        size_t waits = 0;

        /* 16 for a user, whatever the domain and the kind. */
        for (int i = 0; i < 16; i++) {
            (void)ask(501, i % 3 == 0 ? "enable" : "kickstart", targets[i % 2]);
            CHECK_INT(w.nservices + w.noverrides, ++waits);
        }
        check_again(__LINE__, 501, "kickstart", "user/501/u");
        check_again(__LINE__, 501, "disable", "gui/501/g");
        check_again(__LINE__, 501, "bootout", "gui/501");
        /* What needs no waiter goes on, and so do others. */
        CHECK(w.answered[ask(501, "print", "user/501")]);
        (void)ask(502, "kickstart", "user/502/o");
        CHECK_INT(w.nservices + w.noverrides, ++waits);
        /* Root has no limit but the common one. */
        while (waits < 256) {
            (void)ask(0, "kickstart", "system/b");
            CHECK_INT(w.nservices + w.noverrides, ++waits);
        }
        check_again(__LINE__, 0, "kickstart", "system/b");
        check_again(__LINE__, 0, "bootstrap", "user/700");
        check_again(__LINE__, 502, "kickstart", "user/502/o");
        /* One answer makes room for one. */
        one = w.services[--w.nservices];
        one->done(one, 0, 1);
        (void)ask(0, "kickstart", "system/b");
        CHECK_INT(w.nservices + w.noverrides, 256);
        check_again(__LINE__, 0, "kickstart", "system/b");
        world_answer(&w, 0, 1);
        /* A request that is refused gives its place back. */
        w.error = EBUSY;
        for (int i = 0; i < 300; i++) {
            (void)ask(501, i % 2 == 0 ? "enable" : "kickstart", "user/501/u");
        }
        w.error = 0;
    }
    CHECK_INT(w.nanswered, w.next_right - 1);
    world_end(&w);
}

/* All users together leave places with which root can end what they do. */
static void test_places_of_root(void)
{
    char domain[32];

    sample_world(&w);
    w.when = WAIT_LATER;
    for (unsigned i = 0; i < 224; i++) {
        snprintf(domain, sizeof(domain), "user/%u", 600 + i / 16);
        (void)ask(600 + i / 16, "bootstrap", domain);
        CHECK_INT(w.nservices, i + 1);
    }
    check_again(__LINE__, 700, "bootstrap", "user/700");
    for (unsigned i = 0; i < 32; i++) {
        (void)ask(0, "kickstart", "system/b");
        CHECK_INT(w.nservices, 225 + i);
    }
    check_again(__LINE__, 0, "kickstart", "system/b");
    world_answer(&w, 0, 1);
    world_end(&w);
}

static control_reply_t ask_next(uid_t euid)
{
    message_begin(&m, ID);
    message_add(&m, "version", "u", (uint64_t)1, "op", "s", "activity-next", NULL);
    return world_send(&w, m.bytes, m.length, euid, 0);
}

static void test_next(void)
{
    static const char due[] = "{version:1u error:0 identifier:\"due\" state:2u}";
    control_reply_t right;
    size_t waits = 0;
    long live;

    sample_world(&w);
    CHECK_INT(w.answered[ask_next(501)], 1);
    check_last(__LINE__, due);
    w.wait_error = ENOENT;
    CHECK_INT(w.answered[ask_next(501)], 1);
    check_last(__LINE__, "{version:1u error:2}");
    w.error = EBUSY;
    CHECK_INT(w.answered[ask_next(501)], 1);
    check_last(__LINE__, "{version:1u error:16}");
    w.error = 0;
    w.f.fail_at = w.f.alloc_calls + 1;
    CHECK_INT(w.answered[ask_next(501)], 1);
    check_last(__LINE__, "{version:1u error:12}");
    w.f.fail_at = 0;

    /* The record that counts them for a user needs memory, too. */
    w.when = WAIT_LATER;
    (void)ask_next(504);
    world_answer(&w, 0, 1);
    w.when = WAIT_NOW;
    live = w.f.live;
    w.f.fail_at = w.f.alloc_calls + 2;
    CHECK_INT(w.answered[ask_next(501)], 1);
    check_last(__LINE__, "{version:1u error:12}");
    w.f.fail_at = 0;
    CHECK_INT(w.f.live, live);

    /* One user has a share of them and no more, whoever else has how many. */
    w.when = WAIT_LATER;
    for (waits = 0; waits < 512; waits++) {
        (void)ask_next(503);
    }
    CHECK_INT(w.nnexts, 512);
    CHECK_INT(w.answered[ask_next(503)], 1);
    check_last(
        __LINE__,
        "{version:1u error:11 reason:\"too many requests of this user wait for an answer\"}");
    CHECK_INT(w.nnexts, 512);
    right = ask_next(504);
    CHECK_INT(w.answered[right], 0);
    /* One that is answered is none that waits. */
    world_answer(&w, 0, 1);
    CHECK_INT(w.answered[right], 1);
    CHECK_INT(w.nnexts, 0);
    CHECK_INT(w.f.live, live);
    right = ask_next(503);
    CHECK_INT(w.answered[right], 0);
    world_answer(&w, 0, 1);
    CHECK_INT(w.f.live, live);

    /* They take no place from the others, and leave some to root. */
    right = ask_next(501);
    CHECK_INT(w.answered[right], 0);
    for (waits = 1; waits < 3072; waits++) {
        (void)ask_next(600 + (uid_t)(waits / 512));
    }
    CHECK_INT(w.nnexts, waits);
    CHECK_INT(w.answered[ask_next(501)], 1);
    check_last(__LINE__, "{version:1u error:11 reason:\"too many requests wait for an answer\"}");
    (void)ask(501, "kickstart", "user/501/u");
    CHECK_INT(w.nservices, 1);
    for (; waits < 4096; waits++) {
        (void)ask_next(0);
    }
    CHECK_INT(w.nnexts, waits);
    CHECK_INT(w.answered[ask_next(0)], 1);
    CHECK_INT(w.nnexts, waits);
    world_answer(&w, 0, 1);
    CHECK_INT(w.answered[right], 1);
    check_last(__LINE__, due);
    CHECK_INT(w.answered[ask_next(501)], 0);

    /* control_destroy drops the reply, and the record waits for its waiter. */
    control_destroy(w.control);
    w.control = NULL;
    CHECK_INT(w.ndropped, 1);
    world_answer(&w, 0, 1);
    CHECK_INT(w.ndropped, 1);
    world_end(&w);
}

void run_waiting_tests(void)
{
    message_init(&m);
    test_answers();
    test_exit();
    test_destroy();
    test_ready();
    test_limits();
    test_places_of_root();
    test_next();
    message_free(&m);
}
