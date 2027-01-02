/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* launchd's side, watch.c: whatever the program does, or does not. */

#include "side.h"

#include "check.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>

#define USER 501

struct fake_platform side_platform;
struct runtime side_runtime;
bool side_hung;

static struct fake_platform *const f = &side_platform;
static struct runtime *const rt = &side_runtime;

/* That of usage.c, which needs all of launchd. */
struct usage *usage_find(const struct runtime *runtime, uid_t uid)
{
    return MAP_ENTRY(map_first(&runtime->usages, uid), struct usage, by_uid);
}

struct usage *side_usage(uid_t uid)
{
    struct usage *usage = rt->mem.alloc(rt->mem.ctx, sizeof(*usage));

    memset(usage, 0, sizeof(*usage));
    usage->uid = uid;
    map_insert(&rt->usages, &rt->mem, &usage->by_uid, uid);
    return usage;
}

void side_open(void)
{
    fake_platform_init(f);
    memset(rt, 0, sizeof(*rt));
    f->now_ms = 1000;
    rt->platform = &f->p;
    rt->mem = (struct alloc){f, f->p.alloc, f->p.realloc, f->p.free};
    log_init(&rt->log, &f->p);
    side_hung = false;
}

void side_close(void)
{
    struct map_node *node;

    f->fail_at = 0;
    watch_free(rt);
    CHECK(rt->watchers == NULL);
    CHECK(rt->timers.first == NULL);
    while ((node = map_any(&rt->usages)) != NULL) {
        map_remove(&rt->usages, node);
        rt->mem.free(rt->mem.ctx, MAP_ENTRY(node, struct usage, by_uid));
    }
    map_free(&rt->usages, &rt->mem);
    CHECK_INT(f->live, 0);
    for (size_t i = 0; i < f->nhelpers; i++) {
        CHECK(!f->helpers[i].open);
    }
    fake_platform_free(f);
}

static void told(struct runtime *runtime, struct watch *watch, const struct watch_state *state)
{
    struct owner *owner = watch->owner;

    CHECK(runtime == rt);
    if (state->first) {
        CHECK_INT(owner->firsts + owner->changes, 0);
        owner->firsts++;
    }
    else {
        CHECK(owner->firsts == 1);
        /* An answer may say what was said before; nothing else may. */
        if (memcmp(owner->stamp, watch->stamp, sizeof(owner->stamp)) != 0) {
            owner->changes++;
        }
        else {
            CHECK(state->fresh && state->bytes == NULL);
        }
    }
    owner->fresh += state->fresh;
    owner->holds = state->holds;
    owner->has_content = state->bytes != NULL;
    owner->length = state->length;
    owner->fill = state->length != 0 ? state->bytes[state->length - 1] : 0;
    memcpy(owner->stamp, watch->stamp, sizeof(owner->stamp));
    if (owner->then != NULL) {
        owner->then(owner);
    }
}

int side_add(struct owner *owner, uid_t uid, enum watch_kind kind, const char *path)
{
    memset(owner, 0, sizeof(*owner));
    snprintf(owner->path, sizeof(owner->path), "%s", path);
    return watch_add(rt, &owner->watch, uid, kind, owner->path, told, owner);
}

void side_remove(struct owner *owner)
{
    watch_remove(rt, &owner->watch);
    CHECK(owner->watch.watcher == NULL && owner->watch.id == 0);
}

void side_turn(void)
{
    for (int rounds = 0; rounds < 100000; rounds++) {
        struct timer *timer = rt->timers.first;
        int channel = -1;
        int status = 0;
        pid_t pid = 0;
        bool more = false;

        for (size_t i = 0; i < f->nhelpers && !side_hung; i++) {
            const struct fake_child *child = fake_child_of(f, f->helpers[i].pid);

            if (child != NULL && child->killed && !child->exited) {
                fake_exit_child(f, child->pid, SIGKILL);
            }
        }
        while (f->p.reap(f, &pid, &status) > 0) {
            CHECK(watch_reaped(rt, pid, f->now_ms));
            CHECK(!watch_reaped(rt, pid, f->now_ms));
            more = true;
        }
        if (timer != NULL && timer == rt->timers.first && timer->deadline_ms <= f->now_ms) {
            timer_disarm(&rt->timers, timer);
            CHECK_INT(timer->event, TIMER_WATCH);
            watch_timer(rt, timer, f->now_ms);
            more = true;
        }
        if (f->p.next_helper_ready(f, &channel) > 0) {
            CHECK(watch_ready(rt, channel, f->now_ms));
            more = true;
        }
        if (!more) {
            return;
        }
    }
    CHECK(!"side_turn ends");
}

void side_pass(uint64_t ms)
{
    f->now_ms += ms;
    side_turn();
}

struct fake_helper *side_program(void)
{
    struct fake_helper *h = fake_helper_of(f, "launchd_watch");

    return h != NULL && h->open ? h : NULL;
}

/* ---- what the program says ---- */

static void say(uint32_t type, uint32_t id, const void *body, size_t length)
{
    unsigned char *message = malloc(WATCH_WIRE_HEADER + length);

    watch_wire_header(message, (uint32_t)(WATCH_WIRE_HEADER + length), (enum watch_wire_type)type,
                      id);
    if (length != 0) {
        memcpy(message + WATCH_WIRE_HEADER, body, length);
    }
    fake_helper_says(f, side_program(), message, WATCH_WIRE_HEADER + length, 0);
    free(message);
}

static void say_state(const struct owner *owner, unsigned char first_byte)
{
    unsigned char stamp[WATCH_STAMP_BYTES] = {first_byte};

    say(WATCH_WIRE_STATE, owner->watch.id, stamp, sizeof(stamp));
    side_turn();
}

static void say_looked(const struct owner *owner, unsigned char first_byte)
{
    unsigned char stamp[WATCH_STAMP_BYTES] = {first_byte};

    say(WATCH_WIRE_LOOKED, owner->watch.id, stamp, sizeof(stamp));
    side_turn();
}

/* How many requests of a type launchd sent to the present program. */
static size_t requests(uint32_t type)
{
    const struct fake_helper *h = side_program();
    size_t count = 0;
    size_t at = 0;

    while (h != NULL && at + 4 <= h->nsent) {
        CHECK(at + WATCH_WIRE_HEADER <= h->nsent);
        count += watch_wire_get(h->sent + at + 4) == type;
        at += 4 + watch_wire_get(h->sent + at);
    }
    CHECK(h == NULL || at == h->nsent);
    return count;
}

static void test_simple(void)
{
    struct owner a;
    struct owner b;
    struct owner c;
    const struct fake_helper *h;
    char long_path[WATCH_PATH_MAX + 1];

    side_open();
    memset(&a, 0, sizeof(a));
    side_remove(&a); /* one that was not added */
    CHECK(!watch_ready(rt, 1, 0) && !watch_reaped(rt, 1, 0));
    watch_stop(rt);
    CHECK_INT(side_add(&a, USER, WATCH_CHANGE, "a"), EINVAL);
    memset(long_path, 'a', sizeof(long_path));
    long_path[0] = '/';
    long_path[WATCH_PATH_MAX] = '\0';
    CHECK_INT(watch_add(rt, &a.watch, USER, WATCH_CHANGE, long_path, told, &a), EINVAL);
    CHECK_INT(f->nhelpers, 0);

    CHECK_INT(side_add(&a, USER, WATCH_CHANGE, "/a"), 0);
    CHECK_INT(watch_add(rt, &a.watch, USER, WATCH_CHANGE, "/b", told, &a), EINVAL);
    CHECK_INT(side_add(&b, USER, WATCH_EXISTS, "/bb"), 0);
    CHECK_INT(f->nhelpers, 1);
    h = side_program();
    CHECK_INT(h->uid, USER);
    CHECK_INT(h->nsent, 2 * (WATCH_WIRE_HEADER + 4) + 2 + 3);
    CHECK_INT(watch_wire_get(h->sent), WATCH_WIRE_HEADER + 2);
    CHECK_INT(watch_wire_get(h->sent + 4), WATCH_WIRE_WATCH);
    CHECK_INT(watch_wire_get(h->sent + 8), a.watch.id);
    CHECK_INT(watch_wire_get(h->sent + 12), WATCH_CHANGE);
    CHECK(memcmp(h->sent + 16, "/a", 2) == 0);
    side_turn();
    CHECK_INT(a.firsts, 0);
    say_state(&a, 7);
    CHECK_INT(a.firsts, 1);
    say_state(&a, 7);
    CHECK_INT(a.changes, 0);
    say_state(&a, 8);
    CHECK_INT(a.changes, 1);
    CHECK(!a.holds && !a.has_content);
    say_state(&b, 0);
    CHECK(b.firsts == 1 && !b.holds);
    say_state(&b, 1);
    CHECK(b.changes == 1 && b.holds);

    CHECK_INT(side_add(&c, 0, WATCH_NOT_EMPTY, "/c"), 0);
    CHECK_INT(f->nhelpers, 2);
    CHECK_INT(f->helpers[1].uid, 0);
    CHECK_INT(f->helpers[1].nsent, WATCH_WIRE_HEADER + 4 + 2);
    side_remove(&c);
    CHECK(!f->helpers[1].open && f->helpers[0].open);

    side_remove(&a);
    CHECK_INT(watch_wire_get(h->sent + h->nsent - 8), WATCH_WIRE_FORGET);
    side_remove(&b);
    CHECK(!h->open);
    CHECK_INT(fake_kill_count(f, SIGKILL, false), 2);
    side_turn();
    CHECK(rt->watchers != NULL);
    side_close();
}

static struct owner many[100];

static void remove_all(struct owner *owner)
{
    (void)owner;
    for (size_t i = 0; i < 10; i++) {
        side_remove(&many[i]);
    }
}

static void remove_neighbour(struct owner *owner)
{
    side_remove(owner + 1);
}

static void remove_and_add(struct owner *owner)
{
    side_remove(owner);
    CHECK_INT(side_add(owner, USER, WATCH_CHANGE, "/new"), 0);
}

static void test_removed_by_owner(void)
{
    unsigned char stamp[WATCH_STAMP_BYTES] = {9};
    uint32_t id;

    side_open();
    for (size_t i = 0; i < 10; i++) {
        CHECK_INT(side_add(&many[i], USER, WATCH_CHANGE, "/a"), 0);
    }
    /* States for all of them are on the way. */
    many[0].then = remove_neighbour;
    many[4].then = side_remove;
    many[6].then = remove_and_add;
    id = many[6].watch.id;
    for (size_t i = 0; i < 10; i++) {
        say(WATCH_WIRE_STATE, many[i].watch.id, stamp, sizeof(stamp));
    }
    side_turn();
    CHECK(side_program() != NULL && f->nhelpers == 1);
    CHECK_INT(requests(WATCH_WIRE_FORGET), 3);
    for (size_t i = 0; i < 10; i++) {
        CHECK_INT(many[i].firsts, i != 1 && i != 6);
    }
    CHECK(many[6].watch.id != 0 && many[6].watch.id != id);
    /* An old state for it, before the program heard of its end. */
    say(WATCH_WIRE_STATE, id, stamp, sizeof(stamp));
    side_turn();
    CHECK_INT(many[6].firsts, 0);
    for (int i = 0; i < 3; i++) {
        say(WATCH_WIRE_FORGOTTEN, id, NULL, 0);
    }
    side_turn();
    CHECK_INT(f->nhelpers, 1);
    CHECK(side_program() != NULL);
    /* Now none can come any more. */
    say(WATCH_WIRE_STATE, id, stamp, sizeof(stamp));
    side_turn();
    CHECK(side_program() == NULL);
    side_close();

    /* All go while one is told, with more to read behind it. */
    side_open();
    for (size_t i = 0; i < 10; i++) {
        CHECK_INT(side_add(&many[i], USER, WATCH_CHANGE, "/a"), 0);
        say(WATCH_WIRE_STATE, many[i].watch.id, stamp, sizeof(stamp));
    }
    many[3].then = remove_all;
    side_turn();
    CHECK(side_program() == NULL);
    CHECK_INT(many[3].firsts, 1);
    CHECK_INT(many[5].firsts, 0);
    CHECK_INT(f->nhelpers, 1);
    side_close();
}

static void test_limits(void)
{
    static struct owner owners[USER_WATCHES_MAX + 10];
    struct owner system[3];
    struct usage *usage;

    side_open();
    usage = side_usage(USER);
    (void)side_usage(0);
    for (size_t i = 0; i < USER_WATCHES_MAX; i++) {
        CHECK_INT(side_add(&owners[i], USER, WATCH_CHANGE, "/a"), 0);
    }
    CHECK_INT(usage->watches, USER_WATCHES_MAX);
    CHECK_INT(side_add(&owners[USER_WATCHES_MAX], USER, WATCH_CHANGE, "/a"), ENOSPC);
    side_remove(&owners[USER_WATCHES_MAX]);
    side_remove(&owners[5]);
    CHECK_INT(usage->watches, USER_WATCHES_MAX - 1);
    CHECK_INT(side_add(&owners[5], USER, WATCH_CHANGE, "/a"), 0);
    CHECK_INT(side_add(&system[0], USER, WATCH_CHANGE, "/a"), ENOSPC);
    for (size_t i = 0; i < USER_WATCHES_MAX; i++) {
        side_remove(&owners[i]);
    }
    CHECK_INT(usage->watches, 0);
    /* Nobody counts for root, or for a uid without jobs. */
    for (size_t i = 0; i < USER_WATCHES_MAX + 10; i++) {
        CHECK_INT(side_add(&owners[i], 0, WATCH_CHANGE, "/a"), 0);
    }
    CHECK_INT(side_add(&system[1], 7, WATCH_CHANGE, "/a"), 0);
    side_turn();
    side_close();
    /* watch_free let them go. */
    CHECK(owners[0].watch.watcher == NULL && system[1].watch.watcher == NULL);
}

/* A program that reads slowly, or not at all. */
static void test_slow(void)
{
    static struct owner owners[2000];
    struct fake_helper *h;
    long live;

    side_open();
    CHECK_INT(side_add(&owners[0], 0, WATCH_CHANGE, "/0"), 0);
    h = side_program();
    h->takes = 0;
    live = f->live;
    for (size_t i = 1; i < 2000; i++) {
        CHECK_INT(side_add(&owners[i], 0, WATCH_CHANGE, "/a/longer/path"), 0);
    }
    CHECK(f->live <= live + 1); /* the table of the ids */
    /* It never hears of most of these; the next one to be sent is among them. */
    for (size_t i = 2; i < 1000; i++) {
        side_remove(&owners[i]);
    }
    side_remove(&owners[0]);
    for (size_t n = 1; h->open && requests(WATCH_WIRE_WATCH) - requests(WATCH_WIRE_FORGET) != 1001;
         n = n % 97 + 13) {
        size_t sent = h->nsent;

        h->takes = n;
        CHECK(watch_ready(rt, (int)f->nhelpers, f->now_ms));
        CHECK_INT(h->nsent, sent + n - h->takes);
        /* Whole messages again, so that requests() can read them. */
        h->takes = SIZE_MAX;
        side_turn();
        CHECK(watch_ready(rt, (int)f->nhelpers, f->now_ms));
        side_turn();
    }
    CHECK(h->open);
    CHECK_INT(requests(WATCH_WIRE_FORGET), 1);
    CHECK_INT(requests(WATCH_WIRE_WATCH), 1002);
    side_close();

    /* A lot at once is sent in more than one turn. */
    side_open();
    f->helper_error = EAGAIN;
    for (size_t i = 0; i < 2000; i++) {
        CHECK_INT(side_add(&owners[i], 0, WATCH_CHANGE, "/a/path/of/thirty/bytes/......"), 0);
    }
    CHECK_INT(f->nhelpers, 0);
    f->now_ms += 1000;
    CHECK(rt->timers.first != NULL && rt->timers.first->deadline_ms == f->now_ms);
    {
        struct timer *timer = rt->timers.first;

        timer_disarm(&rt->timers, timer);
        watch_timer(rt, timer, f->now_ms);
        h = side_program();
        CHECK(h->nsent >= 65536 && h->nsent < 65536 + 8192);
        CHECK(timer->armed && timer->deadline_ms == f->now_ms);
    }
    side_turn();
    CHECK_INT(requests(WATCH_WIRE_WATCH), 2000);
    side_close();
}

static void test_queue(void)
{
    const size_t count = 90000;
    struct owner *owners = calloc(count, sizeof(*owners));
    size_t i;

    side_open();
    /* It starts when all are there: the fake platform is slow with many small messages. */
    f->helper_error = EAGAIN;
    for (i = 0; i < count; i++) {
        CHECK_INT(side_add(&owners[i], 0, WATCH_CHANGE, "/a"), 0);
    }
    side_pass(1000);
    CHECK_INT(requests(WATCH_WIRE_WATCH), count);
    side_program()->takes = 0;
    side_program()->nsent = 0;
    for (i = 0; side_program() != NULL && i < count; i++) {
        side_remove(&owners[i]);
    }
    /* 1 MB of messages with 12 bytes, and what is in the buffer. */
    CHECK(i > 1024 * 1024 / 12 && i < 1024 * 1024 / 12 + 1000);
    CHECK_INT(fake_log_count_with(f, "the program reads no requests"), 1);
    side_pass(2000);
    CHECK_INT(requests(WATCH_WIRE_WATCH), count - i);
    side_close();
    free(owners);
}

/* An owner that wants to know what a path is now, not what it was. */
static void test_look(void)
{
    struct owner a;
    struct owner b;
    struct owner c;
    struct owner d;
    const struct fake_helper *h;

    side_open();
    memset(&a, 0, sizeof(a));
    watch_look(rt, &a.watch); /* one that was not added */
    CHECK_INT(side_add(&a, USER, WATCH_NOT_EMPTY, "/a"), 0);
    CHECK_INT(side_add(&b, USER, WATCH_EXISTS, "/b"), 0);
    CHECK_INT(side_add(&c, USER, WATCH_CHANGE, "/c"), 0);
    CHECK_INT(side_add(&d, USER, WATCH_EXISTS, "/d"), 0);
    say_state(&a, 1);
    say_state(&b, 0);
    say_state(&c, 9);
    say_state(&d, 0);
    CHECK(a.holds && !b.holds);

    /* Any number of requests before the answer are one, and the answer is one call. */
    watch_look(rt, &a.watch);
    h = side_program();
    CHECK_INT(requests(WATCH_WIRE_LOOK), 1);
    CHECK_INT(watch_wire_get(h->sent + h->nsent - 4), a.watch.id);
    CHECK_INT(watch_wire_get(h->sent + h->nsent - 12), WATCH_WIRE_HEADER - 4);
    /* What it said before it read the request is no answer. */
    say_state(&a, 0);
    CHECK(a.changes == 1 && a.fresh == 0 && !a.holds);
    say_looked(&a, 0);
    CHECK(a.changes == 1 && a.fresh == 1 && !a.holds);
    /* Nothing was asked now. */
    say_state(&a, 0);
    CHECK(a.changes == 1 && a.fresh == 1);
    CHECK(side_program() != NULL);

    /* A request after one was sent needs an answer of its own. */
    watch_look(rt, &a.watch);
    watch_look(rt, &b.watch);
    CHECK_INT(requests(WATCH_WIRE_LOOK), 3);
    watch_look(rt, &a.watch);
    watch_look(rt, &a.watch);
    CHECK_INT(requests(WATCH_WIRE_LOOK), 3);
    say_looked(&a, 1);
    CHECK(a.changes == 2 && a.fresh == 1 && a.holds); /* a change, and not the answer */
    CHECK_INT(requests(WATCH_WIRE_LOOK), 4);
    say_looked(&b, 1);
    CHECK(b.changes == 1 && b.fresh == 1 && b.holds);
    say_looked(&a, 1);
    CHECK(a.changes == 2 && a.fresh == 2 && a.holds);

    /* Other kinds have nothing that could be out of date in a way that matters. */
    watch_look(rt, &c.watch);
    CHECK_INT(requests(WATCH_WIRE_LOOK), 4);

    /* A watch that goes takes its request with it, unless that is on its way. */
    side_program()->takes = 0;
    watch_look(rt, &b.watch);
    watch_look(rt, &d.watch);
    watch_look(rt, &a.watch);
    side_remove(&d);
    side_remove(&b);
    side_program()->takes = SIZE_MAX;
    CHECK(watch_ready(rt, (int)f->nhelpers, f->now_ms));
    side_turn();
    CHECK_INT(requests(WATCH_WIRE_LOOK), 6);
    CHECK_INT(requests(WATCH_WIRE_FORGET), 2);
    say(WATCH_WIRE_FORGOTTEN, 4, NULL, 0);
    watch_look(rt, &c.watch);
    side_remove(&a);
    say(WATCH_WIRE_LOOKED, 1, (unsigned char[WATCH_STAMP_BYTES]){1}, WATCH_STAMP_BYTES);
    say(WATCH_WIRE_FORGOTTEN, 2, NULL, 0);
    say(WATCH_WIRE_FORGOTTEN, 1, NULL, 0);
    side_turn();
    CHECK(side_program() != NULL);
    CHECK(a.fresh == 2 && b.fresh == 1);

    /* The program that ends has no answer: the first word of the next one is it. */
    CHECK_INT(side_add(&a, USER, WATCH_NOT_EMPTY, "/a"), 0);
    say_state(&a, 1);
    watch_look(rt, &a.watch);
    fake_helper_ends(f, side_program(), 1);
    side_turn();
    CHECK(side_program() == NULL);
    /* Without a program, and for a path that the program has not heard of. */
    CHECK_INT(side_add(&b, USER, WATCH_EXISTS, "/b"), 0);
    watch_look(rt, &b.watch);
    side_pass(1000);
    CHECK(side_program() != NULL);
    CHECK_INT(requests(WATCH_WIRE_LOOK), 0);
    CHECK_INT(side_add(&d, USER, WATCH_EXISTS, "/d"), 0);
    say_state(&a, 1);
    CHECK(a.firsts == 1 && a.changes == 0 && a.fresh == 1 && a.holds);
    say_state(&b, 0);
    CHECK(b.firsts == 1 && b.changes == 0 && b.fresh == 1);
    say_state(&d, 0);
    CHECK(d.firsts == 1 && d.fresh == 0);
    say_state(&a, 1);
    CHECK(a.changes == 0 && a.fresh == 1);

    /* An answer to nothing is a fault of the program. */
    say_looked(&a, 1);
    CHECK(side_program() == NULL);
    CHECK_INT(fake_log_count_with(f, "an answer without a request"), 1);
    side_pass(60000);
    /* So is one of the wrong size or with a stamp that no such path has. */
    watch_look(rt, &a.watch);
    say(WATCH_WIRE_LOOKED, a.watch.id, NULL, 0);
    side_turn();
    CHECK(side_program() == NULL);
    side_pass(60000);
    say_state(&a, 1);
    watch_look(rt, &a.watch);
    say_looked(&a, 2);
    CHECK(side_program() == NULL);
    side_pass(60000);
    side_remove(&a);
    side_remove(&c);
    side_remove(&d);
    side_close();
}

static void test_restart(void)
{
    static const uint64_t waits[] = {1, 2, 4, 8, 16, 32, 60, 60};
    struct owner a;
    struct owner b;
    struct owner c;

    side_open();
    CHECK_INT(side_add(&a, USER, WATCH_CHANGE, "/a"), 0);
    CHECK_INT(side_add(&b, USER, WATCH_CHANGE, "/b"), 0);
    CHECK_INT(side_add(&c, USER, WATCH_CHANGE, "/c"), 0);
    say_state(&a, 1);
    say_state(&b, 1);
    for (size_t i = 0; i < sizeof(waits) / sizeof(waits[0]); i++) {
        if (i % 2 == 0) {
            fake_helper_ends(f, side_program(), 1);
        }
        else {
            f->helper_error = 0;
            say(77, 1, NULL, 0);
        }
        side_turn();
        CHECK(side_program() == NULL);
        side_pass(waits[i] * 1000 - 1);
        CHECK(side_program() == NULL);
        side_pass(1);
        CHECK(side_program() != NULL);
        CHECK_INT(requests(WATCH_WIRE_WATCH), 3);
    }
    /* The same is no change, another one is a single change, and what is new is the first. */
    say_state(&a, 1);
    say_state(&b, 2);
    say_state(&c, 3);
    CHECK_INT(a.changes, 0);
    CHECK_INT(b.changes, 1);
    CHECK(c.firsts == 1 && c.changes == 0);
    /* It ran for a minute. */
    side_pass(60000);
    fake_helper_ends(f, side_program(), 0);
    side_turn();
    side_pass(999);
    CHECK(side_program() == NULL);
    side_pass(1);
    CHECK(side_program() != NULL);
    /* It cannot be started: the same waits. */
    fake_helper_ends(f, side_program(), 0);
    side_turn();
    f->helper_error = EAGAIN;
    side_pass(2000);
    CHECK(side_program() == NULL);
    side_pass(3999);
    CHECK(side_program() == NULL);
    side_pass(1);
    CHECK(side_program() != NULL);
    /* One more path does not shorten the wait. */
    fake_helper_ends(f, side_program(), 0);
    side_turn();
    side_remove(&c);
    CHECK_INT(side_add(&c, USER, WATCH_CHANGE, "/c"), 0);
    CHECK(side_program() == NULL);
    side_pass(8000);
    CHECK_INT(requests(WATCH_WIRE_WATCH), 3);
    side_close();
}

/* The one before hangs in a system call and is not gone. */
static void test_hung(void)
{
    struct owner a;

    side_open();
    side_hung = true;
    CHECK_INT(side_add(&a, USER, WATCH_CHANGE, "/a"), 0);
    for (int i = 0; i < 20; i++) {
        side_remove(&a);
        CHECK_INT(side_add(&a, USER, WATCH_CHANGE, "/a"), 0);
        side_pass(100000);
        CHECK_INT(f->nhelpers, 1);
    }
    side_remove(&a);
    side_turn();
    side_hung = false;
    side_turn();
    CHECK_INT(f->nhelpers, 1);
    side_hung = true;
    CHECK_INT(side_add(&a, USER, WATCH_CHANGE, "/a"), 0);
    say(77, 1, NULL, 0);
    side_pass(100000);
    side_pass(100000);
    CHECK_INT(f->nhelpers, 2);
    side_hung = false;
    side_turn();
    CHECK_INT(f->nhelpers, 3);
    CHECK(side_program() != NULL);
    CHECK_INT(requests(WATCH_WIRE_WATCH), 1);
    side_close();
}

static void test_wrong(void)
{
    static const unsigned char zeros[WATCH_WIRE_CONTENT_MAX + 64];
    static const unsigned char two[WATCH_STAMP_BYTES] = {2};
    struct owner a;
    struct owner b;

    for (int i = 0; i < 16; i++) {
        unsigned char raw[WATCH_WIRE_HEADER];

        side_open();
        CHECK_INT(side_add(&a, USER, WATCH_CHANGE, "/a"), 0);
        CHECK_INT(side_add(&b, USER, WATCH_EXISTS, "/b"), 0);
        watch_wire_header(raw, WATCH_WIRE_HEADER, WATCH_WIRE_STATE, a.watch.id);
        switch (i) {
        case 0:
            say(WATCH_WIRE_STATE, a.watch.id, zeros, 15);
            break;
        case 1:
            say(WATCH_WIRE_STATE, a.watch.id, zeros, 17);
            break;
        case 2:
            say(WATCH_WIRE_STATE, 999, zeros, 16);
            break;
        case 3:
            say(WATCH_WIRE_STATE, b.watch.id, two, 16);
            break;
        case 4:
            say(WATCH_WIRE_CONTENT, a.watch.id, zeros, 16);
            break;
        case 5:
            say(WATCH_WIRE_CONTENT, a.watch.id, zeros, 20);
            break;
        case 6:
            say(WATCH_WIRE_CONTENT, a.watch.id, zeros, 16 + WATCH_WIRE_CONTENT_MAX + 1);
            break;
        case 7:
            say(WATCH_WIRE_FORGOTTEN, a.watch.id, NULL, 0);
            break;
        case 8:
            say(WATCH_WIRE_WATCH, a.watch.id, zeros, 8);
            break;
        case 9:
            say(WATCH_WIRE_NOTE, a.watch.id, zeros, 3);
            break;
        case 10:
            say(0, 0, NULL, 0);
            break;
        case 11:
        case 12:
            watch_wire_put(raw, i == 11 ? 0 : UINT32_MAX);
            fake_helper_says(f, side_program(), raw, sizeof(raw), 0);
            break;
        case 13:
            say(WATCH_WIRE_CONTENT, 999, zeros, 1000);
            break;
        case 14:
            watch_wire_put(raw + 4, WATCH_WIRE_CONTENT);
            watch_wire_put(raw, 20);
            fake_helper_says(f, side_program(), raw, sizeof(raw), 0);
            break;
        default:
            say(WATCH_WIRE_STATE, a.watch.id, zeros, 15 + 65536);
            break;
        }
        side_turn();
        CHECK(side_program() == NULL);
        CHECK_INT(fake_kill_count(f, SIGKILL, false), 1);
        CHECK_INT(a.firsts + b.firsts, 0);
        side_pass(1000);
        CHECK(side_program() != NULL);
        CHECK_INT(requests(WATCH_WIRE_WATCH), 2);
        say_state(&a, 1);
        CHECK_INT(a.firsts, 1);
        side_close();
    }

    /* Notes are only for the log, also unknown ones. */
    side_open();
    CHECK_INT(side_add(&a, USER, WATCH_CHANGE, "/a"), 0);
    for (uint32_t code = 0; code < 4; code++) {
        unsigned char body[4];

        watch_wire_put(body, code);
        say(WATCH_WIRE_NOTE, code < 2 ? a.watch.id : 999, body, 4);
    }
    side_turn();
    CHECK(side_program() != NULL);
    CHECK_INT(fake_log_count_with(f, "too few descriptors; looks every few seconds at /a"), 1);
    side_close();
}

static void test_endless(void)
{
    struct owner a;
    int n;

    side_open();
    CHECK_INT(side_add(&a, USER, WATCH_CHANGE, "/a"), 0);
    /* Ten in a second are what an honest one says. */
    for (n = 0; n < 1000; n++) {
        say_state(&a, (unsigned char)n);
        side_pass(100);
    }
    CHECK_INT(a.changes, 999);
    CHECK_INT(f->nhelpers, 1);
    for (n = 0; side_program() != NULL && n < 5000; n++) {
        say_state(&a, (unsigned char)n);
    }
    CHECK(n > 1000 && n < 1100);
    CHECK_INT(fake_log_count_with(f, "messages without an end"), 1);
    side_close();

    /* One call takes a bounded number, whatever there is to read. */
    side_open();
    CHECK_INT(side_add(&a, USER, WATCH_CHANGE, "/a"), 0);
    for (n = 0; n < 500; n++) {
        unsigned char stamp[WATCH_STAMP_BYTES] = {(unsigned char)n};

        say(WATCH_WIRE_STATE, a.watch.id, stamp, sizeof(stamp));
    }
    CHECK(watch_ready(rt, 1, f->now_ms));
    CHECK_INT(a.firsts + a.changes, 64);
    side_close();
}

static void test_contents(void)
{
    static unsigned char body[WATCH_STAMP_BYTES + WATCH_WIRE_CONTENT_MAX];
    struct owner a;
    struct owner b;
    uint32_t id;
    long live;

    side_open();
    CHECK_INT(side_add(&a, 0, WATCH_CONTENT, "/a"), 0);
    CHECK_INT(side_add(&b, 0, WATCH_CONTENT, "/b"), 0);
    live = f->live;
    memset(body, 'x', sizeof(body));
    say(WATCH_WIRE_CONTENT, a.watch.id, body, sizeof(body));
    side_turn();
    CHECK(a.has_content && a.length == WATCH_WIRE_CONTENT_MAX && a.fill == 'x');
    /* An empty file is one; none is none. */
    body[0] = 'y';
    say(WATCH_WIRE_CONTENT, a.watch.id, body, WATCH_STAMP_BYTES);
    side_turn();
    CHECK(a.has_content && a.length == 0 && a.changes == 1);
    say_state(&a, 0);
    CHECK(!a.has_content && a.changes == 2);
    /* Another owner goes with it, while its content comes in. */
    say(WATCH_WIRE_CONTENT, a.watch.id, body, sizeof(body));
    CHECK(watch_ready(rt, 1, f->now_ms));
    id = a.watch.id;
    side_remove(&a);
    side_turn();
    say(WATCH_WIRE_CONTENT, id, body, 5000);
    side_turn();
    CHECK_INT(a.changes, 2);
    b.then = side_remove;
    say(WATCH_WIRE_CONTENT, b.watch.id, body, 5000);
    side_turn();
    CHECK(b.has_content && b.fill == 'x');
    CHECK(side_program() == NULL);
    CHECK(f->live < live);

    /* No memory for it: a new program says it again. */
    CHECK_INT(side_add(&a, 0, WATCH_CONTENT, "/a"), 0);
    side_turn();
    f->fail_at = f->alloc_calls + 1;
    say(WATCH_WIRE_CONTENT, a.watch.id, body, 5000);
    side_turn();
    CHECK(side_program() == NULL && a.firsts == 0);
    side_pass(1000);
    say(WATCH_WIRE_CONTENT, a.watch.id, body, 5000);
    side_turn();
    CHECK_INT(a.firsts, 1);
    side_close();
}

static struct owner *victim;

/* launchd has no memory to tell the program, and takes a new one. */
static void remove_without_memory(struct owner *owner)
{
    owner->then = NULL;
    f->fail_at = f->alloc_calls + 1;
    side_remove(victim);
}

/* The run ends in the middle of what was read: nothing of it goes to the next one. */
static void test_ends_within(void)
{
    unsigned char bytes[2 * WATCH_WIRE_STATE_BYTES] = {0};
    struct owner a;
    struct owner b;
    struct owner c;

    side_open();
    CHECK_INT(side_add(&a, USER, WATCH_CHANGE, "/a"), 0);
    CHECK_INT(side_add(&b, USER, WATCH_CHANGE, "/b"), 0);
    CHECK_INT(side_add(&c, USER, WATCH_CHANGE, "/c"), 0);
    a.then = remove_without_memory;
    victim = &b;
    watch_wire_header(bytes, WATCH_WIRE_STATE_BYTES, WATCH_WIRE_STATE, a.watch.id);
    watch_wire_header(bytes + WATCH_WIRE_STATE_BYTES, WATCH_WIRE_STATE_BYTES, WATCH_WIRE_STATE,
                      c.watch.id);
    fake_helper_says(f, side_program(), bytes, sizeof(bytes) - 7, 0);
    side_turn();
    CHECK_INT(a.firsts, 1);
    CHECK(side_program() == NULL);
    side_pass(1000);
    CHECK_INT(requests(WATCH_WIRE_WATCH), 2);
    say_state(&c, 5);
    CHECK_INT(c.firsts, 1);
    CHECK_INT(c.stamp[0], 5);
    side_close();
}

static void test_stop(void)
{
    struct owner a;
    struct owner b;
    struct owner c;

    side_open();
    CHECK_INT(side_add(&a, USER, WATCH_CHANGE, "/a"), 0);
    CHECK_INT(side_add(&b, 0, WATCH_CHANGE, "/b"), 0);
    fake_helper_ends(f, side_program(), 0);
    side_turn();
    watch_stop(rt);
    CHECK(rt->timers.first == NULL);
    side_pass(100000);
    CHECK_INT(f->nhelpers, 2);
    CHECK(!f->helpers[0].open && !f->helpers[1].open);
    CHECK_INT(side_add(&c, 0, WATCH_CHANGE, "/c"), 0);
    side_remove(&a);
    side_pass(100000);
    CHECK_INT(f->nhelpers, 2);
    side_close();
}

/* The ids are used up. WATCH_ID_MAX is smaller here. */
static void test_ids(void)
{
    struct owner a;
    struct owner b;

    side_open();
    CHECK_INT(side_add(&a, 0, WATCH_CHANGE, "/a"), 0);
    say_state(&a, 1);
    for (uint32_t i = 2; i <= WATCH_ID_MAX; i++) {
        CHECK_INT(side_add(&b, 0, WATCH_CHANGE, "/b"), 0);
        CHECK_INT(b.watch.id, i);
        side_remove(&b);
        side_program()->nsent = 0;
        /* The answers. */
        say(WATCH_WIRE_FORGOTTEN, i, NULL, 0);
        if (i % 50 == 0) {
            side_turn();
        }
    }
    side_turn();
    CHECK_INT(f->nhelpers, 1);
    CHECK_INT(side_add(&b, 0, WATCH_CHANGE, "/b"), 0);
    CHECK(side_program() == NULL);
    side_pass(1000);
    CHECK_INT(requests(WATCH_WIRE_WATCH), 2);
    CHECK(a.watch.id == 1 && b.watch.id == 2);
    say_state(&a, 2);
    say_state(&b, 1);
    CHECK(a.changes == 1 && b.firsts == 1);
    side_close();
}

static void one_life(void)
{
    static struct owner owners[40];
    unsigned char body[2000] = {5};
    int error;

    for (size_t i = 0; i < 40; i++) {
        error = side_add(&owners[i], i % 2 == 0 ? USER : 0,
                         i % 3 == 0 ? WATCH_CONTENT : WATCH_CHANGE, "/a");
        CHECK(error == 0 || error == ENOMEM);
        CHECK((error == 0) == (owners[i].watch.watcher != NULL));
    }
    side_turn();
    if (side_program() != NULL && owners[21].watch.id != 0) {
        say(WATCH_WIRE_CONTENT, owners[21].watch.id, body, sizeof(body));
        side_turn();
    }
    for (size_t i = 0; i < 38; i++) {
        side_remove(&owners[i]);
    }
    side_turn();
    side_pass(1000);
    side_pass(2000);
    CHECK(owners[38].watch.id == 0 || f->helpers[f->nhelpers - 1].open);
    side_remove(&owners[38]);
    side_remove(&owners[39]);
    side_turn();
}

static void test_memory(void)
{
    long calls;
    long live;

    side_open();
    one_life();
    calls = f->alloc_calls;
    live = f->live;
    for (int i = 0; i < 25; i++) {
        one_life();
        CHECK_INT(f->live, live);
    }
    side_close();
    CHECK(calls > 6);
    for (long at = 1; at <= calls; at++) {
        side_open();
        f->fail_at = at;
        one_life();
        side_close();
    }
    side_open();
    f->fail_at = 1;
    f->fail_sticky = true;
    one_life();
    f->fail_sticky = false;
    side_close();
}

/* Good messages, damaged ones and noise, in pieces. */
static void test_noise(void)
{
    static const uint32_t types[] = {3, 3, 3, 4, 4, 5, 6, 7, 8, 8, 8, 9};
    struct owner owners[8];
    uint32_t seed = 4711;

    for (int round = 0; round < 3000; round++) {
        unsigned char bytes[600];

        side_open();
        for (size_t i = 0; i < 8; i++) {
            CHECK_INT(side_add(&owners[i], USER, (enum watch_kind)(1 + i % 4), "/a"), 0);
            if (i == next_random(&seed) % 16) {
                owners[i].then = i % 2 != 0 ? side_remove : remove_and_add;
            }
        }
        side_remove(&owners[next_random(&seed) % 8]);
        for (int n = 0; n < 12 && side_program() != NULL; n++) {
            uint32_t dice = next_random(&seed);
            uint32_t type = types[dice % 12];
            size_t size = type == 3 || type == 8 ? 28
                          : type == 4            ? 28 + dice / 8 % 300
                          : type == 6            ? 16
                                                 : 12;

            /* Some answers have their question. */
            watch_look(rt, &owners[next_random(&seed) % 8].watch);
            size_t piece = 1 + dice / 64 % size;

            memset(bytes, 0, sizeof(bytes));
            bytes[12] = dice / 1024 % 2;
            watch_wire_header(bytes, (uint32_t)size, (enum watch_wire_type)type,
                              1 + dice / 4096 % 9);
            if (dice >> 28 == 0) {
                bytes[next_random(&seed) % size] = (unsigned char)next_random(&seed);
            }
            fake_helper_says(f, side_program(), bytes, piece, 0);
            side_turn();
            if (side_program() != NULL) {
                fake_helper_says(f, side_program(), bytes + piece, size - piece, 0);
            }
        }
        side_turn();
        if (f->nhelpers < 40) {
            side_pass(60000);
            CHECK(side_program() != NULL);
        }
        side_close();
    }
}

void run_side_tests(void)
{
    test_simple();
    test_removed_by_owner();
    test_limits();
    test_slow();
    test_queue();
    test_look();
    test_restart();
    test_hung();
    test_wrong();
    test_endless();
    test_contents();
    test_ends_within();
    test_stop();
    test_ids();
    test_memory();
    test_noise();
}
