/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Event streams, src/events.c, with the runtime around them. The jobs are loaded, started and
 * ended by the runtime; what the runtime does not yet tell events.c, this file tells it, with
 * the calls of events.h, and each of them may be made twice.
 */

#include "check.h"
#include "control_wire.h"
#include "events.h"
#include "fake_platform.h"
#include "manage.h"
#include "message.h"
#include "platform.h"

#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define SECOND 1000u
#define THROTTLE (10 * SECOND)
#define USER 501
#define OTHER_USER 502
#define DROPPED "is dropped"

#ifndef EVENT_CYCLES
#define EVENT_CYCLES 10000
#endif
#ifndef EVENT_FUZZ_ROUNDS
#define EVENT_FUZZ_ROUNDS 24000
#endif

static struct fake_platform f;
static struct runtime rt;
/* The jobs that are loaded, for what the runtime does not free yet. */
static struct service *loaded[64];
static size_t nloaded;

/* ---- the world ---- */

static void settle(void)
{
    for (int i = 0; i < 3; i++) {
        runtime_turn(&rt, 0);
    }
}

/*
 * What each process has taken in of each stream: the serial of its last answer with changes
 * and the id of its last event. The requests of the tests name them as the library does,
 * unless a test says what it names.
 */
struct seen {
    pid_t pid;
    char stream[EVENT_STREAM_NAME_MAX + 2];
    uint64_t serial;
    uint64_t id;
};

static struct seen all_seen[4096];
static size_t nseen;

static struct seen *seen_of(pid_t pid, const char *stream)
{
    struct seen *seen;

    for (size_t i = nseen; i-- > 0;) {
        if (all_seen[i].pid == pid && strcmp(all_seen[i].stream, stream) == 0) {
            return &all_seen[i];
        }
    }
    if (nseen == sizeof(all_seen) / sizeof(all_seen[0])) {
        /* Those of processes that ended long ago. */
        nseen = 0;
    }
    seen = &all_seen[nseen++];
    memset(seen, 0, sizeof(*seen));
    seen->pid = pid;
    snprintf(seen->stream, sizeof(seen->stream), "%s", stream);
    return seen;
}

/* The next answers that cannot be sent. */
static unsigned unsent;

static void open_world(void)
{
    nseen = 0;
    unsent = 0;
    fake_platform_init(&f);
    f.now_ms = 1000;
    CHECK_INT(runtime_init(&rt, &f.p, NULL, 0), 0);
    CHECK_INT(runtime_load(&rt), 0);
}

static void close_world(void)
{
    events_free(&rt);
    CHECK(rt.events == NULL);
    while (nloaded > 0) {
        events_definition_free(&rt.mem, &loaded[--nloaded]->def);
    }
    runtime_free(&rt);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

struct removal {
    struct service_waiter waiter; /* first */
};

static void removed(struct service_waiter *waiter, int error, pid_t pid)
{
    (void)error;
    (void)pid;
    free(waiter);
}

static void domain_made(struct service_waiter *waiter, int error, pid_t pid)
{
    (void)pid;
    CHECK_INT(error, 0);
    free(waiter);
}

static struct service_waiter *waiter_with(void (*done)(struct service_waiter *, int, pid_t))
{
    struct removal *r = calloc(1, sizeof(*r));

    if (r == NULL) {
        abort();
    }
    r->waiter.done = done;
    return &r->waiter;
}

/* The domain of a user, ready for services. */
static struct domain *user_domain(uid_t uid)
{
    struct target target;
    char text[32];

    snprintf(text, sizeof(text), "user/%u", (unsigned)uid);
    CHECK_INT(target_parse(text, &target), 0);
    CHECK_INT(manage_create_domain(&rt, &target, waiter_with(domain_made)), 0);
    runtime_turn(&rt, 0);
    if (f.state_running) {
        fake_state_end(&f, ENOENT, NULL);
        runtime_turn(&rt, 0);
    }
    return manage_find_domain(&rt, &target);
}

static void tell_changed(struct service *svc)
{
    events_service_changed(&rt, svc);
}

/*
 * A job whose process has ended stays without one until the test starts it: events that wait
 * for it would start it again at once, and most tests look at what is kept meanwhile.
 */
static void hold(const struct service *svc, bool on)
{
    const char *label = svc->def.label;

    for (size_t i = 0; i < f.nspawn_refused; i++) {
        if (strcmp(f.spawn_refused[i], label) == 0) {
            memcpy(f.spawn_refused[i], f.spawn_refused[--f.nspawn_refused],
                   sizeof(f.spawn_refused[i]));
            break;
        }
    }
    if (on) {
        if (f.nspawn_refused == sizeof(f.spawn_refused) / sizeof(f.spawn_refused[0]) ||
            strlen(label) >= sizeof(f.spawn_refused[0])) {
            abort();
        }
        memcpy(f.spawn_refused[f.nspawn_refused++], label, strlen(label) + 1);
    }
}

static void start(struct service *svc)
{
    hold(svc, false);
    /* After starts that were refused launchd waits longer than one throttle. */
    for (int i = 0; i < 64 && svc->pid <= 0; i++) {
        f.now_ms += THROTTLE;
        settle();
        if (svc->pid <= 0) {
            (void)runtime_event(&rt, svc, EV_START, NULL);
            settle();
        }
    }
    CHECK(svc->pid > 0);
    tell_changed(svc);
}

static void end(struct service *svc)
{
    hold(svc, true);
    if (svc->pid > 0) {
        fake_exit_child(&f, svc->pid, 0);
        settle();
    }
    CHECK(svc->pid <= 0);
    tell_changed(svc);
}

/* Removed first, so that events that wait do not start it again when its process ends. */
static void unload(struct service *svc)
{
    pid_t pid = svc->pid;

    hold(svc, false);
    for (size_t i = 0; i < nloaded; i++) {
        if (loaded[i] == svc) {
            loaded[i] = loaded[--nloaded];
            break;
        }
    }
    CHECK_INT(manage_remove(&rt, svc, waiter_with(removed)), 0);
    settle();
    if (pid > 0) {
        fake_exit_child(&f, pid, 0);
        settle();
    }
}

static char plist_text[512 * 1024];

static const char *job_text(const char *label, const char *keys)
{
    snprintf(plist_text, sizeof(plist_text),
             "<plist><dict><key>Label</key><string>%s</string><key>ProgramArguments</key>"
             "<array><string>/bin/job</string><string>%s</string></array>"
             "<key>ThrottleInterval</key><integer>10</integer>"
             "<key>LimitLoadToSessionType</key><string>Background</string>%s</dict></plist>",
             label, label, keys);
    return plist_text;
}

/* What the runtime does with the two keys when it loads a job, if it does not do it yet. */
static int load_events(struct domain *domain, struct service *svc, const char *text)
{
    struct plist *plist;
    int error;

    if (svc->def.events != NULL || svc->events != NULL) {
        return 0;
    }
    plist = plist_parse(&rt.mem, (const unsigned char *)text, strlen(text), NULL);
    if (plist == NULL) {
        abort();
    }
    error = events_parse(&f.p, &rt.log, domain->kind, plist, &svc->def);
    plist_free(&rt.mem, plist);
    if (error == 0) {
        error = events_service_loaded(&rt, svc);
        CHECK(error == 0 || svc->events == NULL);
    }
    return error;
}

static int try_load(struct domain *domain, const char *label, const char *keys,
                    struct service **out)
{
    const char *text = job_text(label, keys);
    struct service *svc = NULL;
    const char *why = NULL;
    int error =
        manage_load(&rt, domain, (const unsigned char *)text, strlen(text), false, &svc, &why);
    bool failed = f.failed_allocs != 0;

    /* What follows is the test's own work. */
    f.fail_at = 0;
    f.failed_allocs = 0;
    *out = NULL;
    if (error != 0) {
        CHECK(!failed || error == ENOMEM);
        if (!failed) {
            printf("events: %s: %s\n", label, why != NULL ? why : "?");
        }
        return error;
    }
    error = load_events(domain, svc, text);
    if (error != 0) {
        unload(svc);
        return error;
    }
    *out = svc;
    if (nloaded == sizeof(loaded) / sizeof(loaded[0])) {
        abort();
    }
    loaded[nloaded++] = svc;
    return 0;
}

static struct service *load(struct domain *domain, const char *label, const char *keys)
{
    struct service *svc = NULL;

    CHECK_INT(try_load(domain, label, keys, &svc), 0);
    if (svc == NULL) {
        printf("events: %s is not loaded\n", label);
        abort();
    }
    return svc;
}

#define PUBLISHES(name) "<key>PublishesEvents</key><string>" name "</string>"
#define LAUNCH(streams) "<key>LaunchEvents</key><dict>" streams "</dict>"
#define STREAM(name, entries) "<key>" name "</key><dict>" entries "</dict>"
#define EVENT(name, n) "<key>" name "</key><dict><key>n</key><integer>" n "</integer></dict>"

/* ---- plain values ---- */

enum plain_kind {
    PLAIN_NONE,   /* no bytes at all */
    PLAIN_UINT,   /* {"n": n}, as a request has it */
    PLAIN_INT,    /* the same as a property list has it */
    PLAIN_FULL,   /* as long as one may be */
    PLAIN_LONG,   /* one byte more */
    PLAIN_DEEP,   /* 8 levels */
    PLAIN_DEEPER, /* 9 */
    PLAIN_BROKEN, /* no dictionary */
    PLAIN_ERROR,  /* with a value that is not plain */
    PLAIN_KINDS
};

static void put_le(unsigned char *p, uint64_t value, size_t size)
{
    for (size_t i = 0; i < size; i++) {
        p[i] = (unsigned char)(value >> (8 * i));
    }
}

/* The bytes of a value; out has EVENT_VALUE_MAX + 1 of room. */
static size_t plain(enum plain_kind kind, uint64_t n, unsigned char *out)
{
    size_t length = 0;
    size_t size;

    memset(out, 0, EVENT_VALUE_MAX + 1);
    switch (kind) {
    case PLAIN_NONE:
    case PLAIN_KINDS:
        return 0;
    case PLAIN_UINT:
    case PLAIN_INT:
    case PLAIN_BROKEN:
    case PLAIN_ERROR:
        memcpy(out, "\12\1\0\0\0\1\0\0\0n", 10);
        out[10] = kind == PLAIN_INT ? 2 : 3;
        put_le(out + 11, n, 8);
        if (kind == PLAIN_BROKEN) {
            out[0] = 9;
        }
        if (kind == PLAIN_ERROR) {
            /* {"n": an error "e"} and a null to fill the place */
            memcpy(out + 10, "\14\1\0\0\0e", 6);
            return 16;
        }
        return 19;
    case PLAIN_FULL:
    case PLAIN_LONG:
        size = kind == PLAIN_FULL ? EVENT_VALUE_MAX : EVENT_VALUE_MAX + 1;
        memcpy(out, "\12\1\0\0\0\1\0\0\0d\7", 11);
        put_le(out + 11, size - 15, 4);
        put_le(out + 15, n, 8);
        return size;
    case PLAIN_DEEP:
    case PLAIN_DEEPER:
        for (unsigned i = 0; i < (kind == PLAIN_DEEP ? 8u : 9u); i++) {
            memcpy(out + length, "\12\1\0\0\0\1\0\0\0k", 10);
            length += 10;
        }
        out[length++] = 3;
        put_le(out + length, n, 8);
        return length + 8;
    }
    return 0;
}

static int plain_error(enum plain_kind kind)
{
    return kind == PLAIN_LONG                                                    ? E2BIG
           : kind == PLAIN_DEEPER || kind == PLAIN_BROKEN || kind == PLAIN_ERROR ? EINVAL
                                                                                 : 0;
}

/* ---- answers ---- */

struct told_change {
    bool add;
    uint64_t token;
    uid_t uid;
    bool has_asid;
    uint32_t asid;
    size_t length;
    unsigned char bytes[32]; /* the start of the descriptor */
    uint64_t sum;            /* of all of it */
};

struct told {
    struct events_publisher_waiter waiter; /* first */
    unsigned calls;
    int error;
    size_t count;
    bool barrier;
    uint64_t serial;
    struct seen *seen; /* of the process that asked */
    struct told_change changes[EVENT_CHANGES_MAX];
};

struct taken {
    struct events_subscriber_waiter waiter; /* first */
    unsigned calls;
    int error;
    uint64_t id;
    struct seen *seen; /* of the process that asked */
    char name[EVENT_NAME_MAX + 1];
    bool payload;
    size_t length;
    unsigned char bytes[EVENT_VALUE_MAX];
};

static uint64_t sum_of(const unsigned char *bytes, size_t length)
{
    uint64_t sum = 0xcbf29ce484222325ull;

    for (size_t i = 0; i < length; i++) {
        sum = (sum ^ bytes[i]) * 0x100000001b3ull;
    }
    return sum;
}

static bool was_told(struct events_publisher_waiter *waiter, int error,
                     const struct events_change *changes, size_t count, bool barrier,
                     uint64_t serial)
{
    struct told *t = (void *)waiter;

    t->calls++;
    if (error == 0 && unsent > 0) {
        unsent--;
        t->error = ENOMEM;
        return false;
    }
    t->error = error;
    t->count = count;
    t->barrier = barrier;
    t->serial = serial;
    /* An answer has a serial, and it has something to tell. */
    CHECK((error == 0) == (serial != 0));
    CHECK(error != 0 || count != 0 || barrier);
    if (error == 0 && t->seen != NULL) {
        t->seen->serial = serial;
    }
    CHECK(count <= EVENT_CHANGES_MAX);
    CHECK(error == 0 || (changes == NULL && count == 0 && !barrier));
    for (size_t i = 0; i < count && i < EVENT_CHANGES_MAX; i++) {
        struct told_change *c = &t->changes[i];

        memset(c, 0, sizeof(*c));
        c->add = changes[i].add;
        c->token = changes[i].token;
        CHECK(changes[i].token != 0);
        if (!c->add) {
            CHECK(changes[i].descriptor == NULL && changes[i].descriptor_length == 0);
            continue;
        }
        c->uid = changes[i].uid;
        c->has_asid = changes[i].has_asid;
        c->asid = changes[i].asid;
        c->length = changes[i].descriptor_length;
        CHECK(c->length != 0 && c->length <= EVENT_VALUE_MAX);
        CHECK_INT(control_check_plain(changes[i].descriptor, c->length, EVENT_VALUE_DEPTH,
                                      EVENT_VALUE_MAX),
                  0);
        memcpy(c->bytes, changes[i].descriptor,
               c->length < sizeof(c->bytes) ? c->length : sizeof(c->bytes));
        c->sum = sum_of(changes[i].descriptor, c->length);
    }
    return true;
}

static bool was_taken(struct events_subscriber_waiter *waiter, int error, const char *name,
                      const unsigned char *payload, size_t length, uint64_t id)
{
    struct taken *t = (void *)waiter;

    t->calls++;
    if (error == 0 && unsent > 0) {
        unsent--;
        t->error = ENOMEM;
        return false;
    }
    t->error = error;
    t->id = id;
    CHECK((error == 0) == (id != 0));
    if (error == 0 && t->seen != NULL) {
        t->seen->id = id;
    }
    CHECK((error == 0) == (name != NULL));
    CHECK(length <= EVENT_VALUE_MAX);
    CHECK((payload != NULL) == (length != 0));
    snprintf(t->name, sizeof(t->name), "%s", name != NULL ? name : "");
    t->payload = payload != NULL;
    t->length = length;
    if (payload != NULL && length <= sizeof(t->bytes)) {
        memcpy(t->bytes, payload, length);
    }
    return true;
}

static struct events_caller of(const struct service *svc)
{
    struct events_caller caller = {svc->pid, 1, 0};

    return caller;
}

/* A request that names what it names. */
static int next_after(struct events_caller caller, const char *stream, uint64_t after,
                      struct told *t)
{
    memset(t, 0, sizeof(*t));
    t->waiter.done = was_told;
    t->seen = seen_of(caller.pid, stream);
    return events_next(&rt, &caller, stream, after, &t->waiter);
}

static int next_as(struct events_caller caller, const char *stream, struct told *t)
{
    return next_after(caller, stream, seen_of(caller.pid, stream)->serial, t);
}

static int next(const struct service *svc, const char *stream, struct told *t)
{
    return next_as(of(svc), stream, t);
}

static int take_handled(struct events_caller caller, const char *stream, uint64_t handled,
                        struct taken *t)
{
    memset(t, 0, offsetof(struct taken, bytes));
    t->waiter.done = was_taken;
    t->seen = seen_of(caller.pid, stream);
    return events_take(&rt, &caller, stream, handled, &t->waiter);
}

/* As the library asks: the event that this process was handed before is handled. */
static int take_as(struct events_caller caller, const char *stream, struct taken *t)
{
    return take_handled(caller, stream, seen_of(caller.pid, stream)->id, t);
}

static int take(const struct service *svc, const char *stream, struct taken *t)
{
    return take_as(of(svc), stream, t);
}

static unsigned char value[EVENT_VALUE_MAX + 1];

static int set_kind(const struct service *svc, const char *stream, const char *name,
                    enum plain_kind kind, uint64_t n)
{
    struct events_caller caller = of(svc);
    size_t length = plain(kind, n, value);

    return events_set(&rt, &caller, stream, name, kind == PLAIN_NONE ? NULL : value, length);
}

static int set(const struct service *svc, const char *stream, const char *name, uint64_t n)
{
    return set_kind(svc, stream, name, PLAIN_UINT, n);
}

static int unset(const struct service *svc, const char *stream, const char *name)
{
    return set_kind(svc, stream, name, PLAIN_NONE, 0);
}

static int fire_kind(const struct service *svc, const char *stream, uint64_t token,
                     enum plain_kind kind, uint64_t n)
{
    struct events_caller caller = of(svc);
    size_t length = plain(kind, n, value);

    return events_fire(&rt, &caller, stream, token, kind == PLAIN_NONE ? NULL : value, length);
}

static int fire(const struct service *svc, const char *stream, uint64_t token, uint64_t n)
{
    return fire_kind(svc, stream, token, PLAIN_UINT, n);
}

static int limit(const struct service *svc, const char *stream, uint64_t queued)
{
    struct events_caller caller = of(svc);

    return events_limit(&rt, &caller, stream, queued);
}

/* The change is the addition of {"n": n}, from a request or from a property list. */
static bool is_add(const struct told_change *c, enum plain_kind kind, uint64_t n, uid_t uid)
{
    unsigned char want[EVENT_VALUE_MAX + 1];
    size_t length = plain(kind, n, want);

    return c->add && c->uid == uid && !c->has_asid && c->length == length &&
           c->sum == sum_of(want, length);
}

/* The answer is the event with the payload {"n": n}. */
static bool is_event(const struct taken *t, const char *name, uint64_t n)
{
    unsigned char want[EVENT_VALUE_MAX + 1];
    size_t length = plain(PLAIN_UINT, n, want);

    return t->calls == 1 && t->error == 0 && strcmp(t->name, name) == 0 && t->length == length &&
           memcmp(t->bytes, want, length) == 0;
}

static bool is_cancelled_told(const struct told *t)
{
    return t->calls == 1 && t->error == ECANCELED;
}

static bool is_cancelled_taken(const struct taken *t)
{
    return t->calls == 1 && t->error == ECANCELED;
}

/* The next changes of the stream, which are there at once. */
static struct told *ask(const struct service *svc, const char *stream)
{
    static struct told t;

    CHECK_INT(next(svc, stream, &t), 0);
    CHECK_INT(t.calls, 1);
    CHECK_INT(t.error, 0);
    return &t;
}

/* ---- the property list ---- */

static bool parsed;

static int parse(enum domain_kind kind, const char *keys)
{
    const char *text = job_text("parsed", keys);
    struct plist *plist = plist_parse(&rt.mem, (const unsigned char *)text, strlen(text), NULL);
    size_t refusals = fake_log_count_with(&f, "not loaded");
    struct definition def;
    long live;
    int error;

    if (plist == NULL) {
        abort();
    }
    live = f.live;
    memset(&def, 0, sizeof(def));
    snprintf(def.label, sizeof(def.label), "parsed");
    error = events_parse(&f.p, &rt.log, kind, plist, &def);
    parsed = def.events != NULL;
    CHECK(error == 0 || def.events == NULL);
    /* Each refusal has its line, and only a refusal has one. */
    CHECK_INT(fake_log_count_with(&f, "not loaded") - refusals,
              error != 0 && error != ENOMEM ? 1 : 0);
    events_definition_free(&rt.mem, &def);
    events_definition_free(&rt.mem, &def);
    CHECK(def.events == NULL);
    CHECK_INT(f.live, live);
    plist_free(&rt.mem, plist);
    f.nlogs = 0;
    f.now_ms += SECOND;
    return error;
}

static char keys_text[400 * 1024];

static void add_text(size_t *n, const char *format, ...) __attribute__((format(printf, 2, 3)));

static void add_text(size_t *n, const char *format, ...)
{
    va_list args;
    int more;

    va_start(args, format);
    more = vsnprintf(keys_text + *n, sizeof(keys_text) - *n, format, args);
    va_end(args);
    if (more < 0 || (size_t)more >= sizeof(keys_text) - *n) {
        abort();
    }
    *n += (size_t)more;
}

/* A name of this many bytes. */
static const char *long_name(size_t length, char fill)
{
    static char names[4][EVENT_NAME_MAX + 8];
    static unsigned turn;
    char *name = names[turn++ % 4];

    memset(name, fill, length);
    name[length] = '\0';
    return name;
}

/* PublishesEvents with count streams. */
static const char *published_keys(unsigned count)
{
    size_t n = 0;

    add_text(&n, "<key>PublishesEvents</key><array>");
    for (unsigned i = 0; i < count; i++) {
        add_text(&n, "<string>s.%u</string>", i);
    }
    add_text(&n, "</array>");
    return keys_text;
}

/* LaunchEvents with count events, in streams of per events each. */
static const char *launch_keys(unsigned count, unsigned per, const char *stream, const char *event)
{
    size_t n = 0;

    add_text(&n, "<key>LaunchEvents</key><dict>");
    for (unsigned i = 0; i < count; i++) {
        if (i % per == 0) {
            add_text(&n, "%s<key>%s%u</key><dict>", i != 0 ? "</dict>" : "", stream, i / per);
        }
        add_text(&n, "<key>%s%u</key><dict><key>n</key><integer>%u</integer></dict>", event, i, i);
    }
    add_text(&n, "%s</dict>", count != 0 ? "</dict>" : "");
    return keys_text;
}

/* One event whose descriptor is a dictionary of this many levels. */
static const char *deep_keys(unsigned levels)
{
    size_t n = 0;

    add_text(&n, "<key>LaunchEvents</key><dict><key>s</key><dict><key>e</key><dict>");
    for (unsigned i = 1; i < levels; i++) {
        add_text(&n, "<key>k</key><dict>");
    }
    for (unsigned i = 1; i < levels; i++) {
        add_text(&n, "</dict>");
    }
    add_text(&n, "</dict></dict></dict>");
    return keys_text;
}

/* One event whose descriptor takes this many bytes as it is sent. */
static const char *sized_keys(size_t size)
{
    size_t data = size - 15;
    size_t n = 0;

    add_text(&n, "<key>LaunchEvents</key><dict><key>s</key><dict><key>e</key><dict>"
                 "<key>d</key><data>");
    for (size_t i = 0; i < data / 3; i++) {
        add_text(&n, "AAAA");
    }
    add_text(&n, "%s</data></dict></dict></dict>",
             data % 3 == 1   ? "AA=="
             : data % 3 == 2 ? "AAA="
                             : "");
    return keys_text;
}

static void test_parse(void)
{
    char keys[2048];
    long failed = 0;

    open_world();
    CHECK_INT(parse(DOMAIN_SYSTEM, ""), 0);
    CHECK(!parsed);
    CHECK_INT(parse(DOMAIN_SYSTEM, PUBLISHES("s.one")), 0);
    CHECK(parsed);
    CHECK_INT(parse(DOMAIN_SYSTEM, "<key>PublishesEvents</key><array/>"), 0);
    CHECK(!parsed);
    /* Only a job of the system domain publishes: the key is ignored, with a line. */
    for (int kind = DOMAIN_USER; kind <= DOMAIN_PID; kind++) {
        f.nlogs = 0;
        CHECK_INT(parse((enum domain_kind)kind, PUBLISHES("s.one")), 0);
        CHECK(!parsed);
        CHECK_INT(parse((enum domain_kind)kind, published_keys(9)), 0);
        CHECK(!parsed);
        CHECK_INT(parse((enum domain_kind)kind,
                        PUBLISHES("s.one") LAUNCH(STREAM("s.one", EVENT("e", "1")))),
                  0);
        CHECK(parsed);
    }
    {
        const char *text = job_text("user", PUBLISHES("s.one"));
        struct plist *plist = plist_parse(&rt.mem, (const unsigned char *)text, strlen(text), NULL);
        struct definition def;

        memset(&def, 0, sizeof(def));
        snprintf(def.label, sizeof(def.label), "user");
        f.nlogs = 0;
        CHECK_INT(events_parse(&f.p, &rt.log, DOMAIN_USER, plist, &def), 0);
        CHECK_INT(fake_log_count_with(&f, "user: PublishesEvents: only a job of the system"), 1);
        CHECK_INT(f.nlogs, 1);
        plist_free(&rt.mem, plist);
    }
    CHECK_INT(parse(DOMAIN_SYSTEM, "<key>PublishesEvents</key><integer>1</integer>"), EINVAL);
    CHECK_INT(parse(DOMAIN_SYSTEM, "<key>PublishesEvents</key><array><string>a</string>"
                                   "<true/></array>"),
              EINVAL);
    CHECK_INT(parse(DOMAIN_SYSTEM, PUBLISHES("")), EINVAL);
    CHECK_INT(parse(DOMAIN_SYSTEM, PUBLISHES("com.apple.xpc.activity")), EINVAL);
    /* The streams of one publisher, at the limit and one over it. */
    CHECK_INT(parse(DOMAIN_SYSTEM, published_keys(PUBLISHER_STREAMS_MAX)), 0);
    CHECK(parsed);
    CHECK_INT(parse(DOMAIN_SYSTEM, published_keys(PUBLISHER_STREAMS_MAX + 1)), ENOSPC);
    CHECK_INT(parse(DOMAIN_SYSTEM, "<key>PublishesEvents</key><array><string>a</string>"
                                   "<string>a</string></array>"),
              0);
    /* The name of a stream. */
    snprintf(keys, sizeof(keys), "<key>PublishesEvents</key><string>%s</string>",
             long_name(EVENT_STREAM_NAME_MAX, 's'));
    CHECK_INT(parse(DOMAIN_SYSTEM, keys), 0);
    snprintf(keys, sizeof(keys), "<key>PublishesEvents</key><string>%s</string>",
             long_name(EVENT_STREAM_NAME_MAX + 1, 's'));
    CHECK_INT(parse(DOMAIN_SYSTEM, keys), ENOSPC);
    CHECK_INT(parse(DOMAIN_USER, launch_keys(1, 1, long_name(EVENT_STREAM_NAME_MAX - 1, 's'), "e")),
              0);
    CHECK(parsed);
    CHECK_INT(parse(DOMAIN_USER, launch_keys(1, 1, long_name(EVENT_STREAM_NAME_MAX, 's'), "e")),
              ENOSPC);
    /* The name of an event. */
    CHECK_INT(parse(DOMAIN_USER, launch_keys(1, 1, "s", long_name(EVENT_NAME_MAX - 1, 'e'))), 0);
    CHECK_INT(parse(DOMAIN_USER, launch_keys(1, 1, "s", long_name(EVENT_NAME_MAX, 'e'))), ENOSPC);

    CHECK_INT(parse(DOMAIN_USER, "<key>LaunchEvents</key><array/>"), EINVAL);
    CHECK_INT(parse(DOMAIN_USER, LAUNCH("<key>s</key><string>x</string>")), EINVAL);
    CHECK_INT(parse(DOMAIN_USER, LAUNCH(STREAM("s", "<key>e</key><true/>"))), EINVAL);
    CHECK_INT(parse(DOMAIN_USER, LAUNCH(STREAM("s", "<key>e</key><array/>"))), EINVAL);
    CHECK_INT(parse(DOMAIN_USER, LAUNCH("")), 0);
    CHECK(!parsed);
    CHECK_INT(parse(DOMAIN_USER, LAUNCH(STREAM("s", ""))), 0);
    CHECK(!parsed);
    CHECK_INT(parse(DOMAIN_USER, LAUNCH(STREAM("s", "<key>e</key><dict/>"))), 0);
    CHECK(parsed);
    /* The stream of activities is not one of these, whatever it holds. */
    CHECK_INT(parse(DOMAIN_USER, LAUNCH(STREAM("com.apple.xpc.activity", EVENT("a", "1")))), 0);
    CHECK(!parsed);
    CHECK_INT(parse(DOMAIN_USER, LAUNCH("<key>com.apple.xpc.activity</key><true/>")), 0);
    CHECK(!parsed);
    /* The subscriptions of one job, at the limit and one over it. */
    CHECK_INT(
        parse(DOMAIN_USER, launch_keys(JOB_SUBSCRIPTIONS_MAX, JOB_SUBSCRIPTIONS_MAX, "s", "e")), 0);
    CHECK_INT(parse(DOMAIN_USER,
                    launch_keys(JOB_SUBSCRIPTIONS_MAX + 1, JOB_SUBSCRIPTIONS_MAX + 1, "s", "e")),
              ENOSPC);
    CHECK_INT(parse(DOMAIN_USER, launch_keys(JOB_SUBSCRIPTIONS_MAX, 1, "s", "e")), 0);
    CHECK_INT(parse(DOMAIN_USER, launch_keys(JOB_SUBSCRIPTIONS_MAX + 1, 1, "s", "e")), ENOSPC);
    CHECK_INT(parse(DOMAIN_USER, launch_keys(JOB_SUBSCRIPTIONS_MAX + 1, 7, "s", "e")), ENOSPC);
    /* A descriptor: its depth and its length as it is sent. */
    CHECK_INT(parse(DOMAIN_USER, deep_keys(EVENT_VALUE_DEPTH)), 0);
    CHECK_INT(parse(DOMAIN_USER, deep_keys(EVENT_VALUE_DEPTH + 1)), EINVAL);
    CHECK_INT(parse(DOMAIN_USER, sized_keys(EVENT_VALUE_MAX)), 0);
    CHECK_INT(parse(DOMAIN_USER, sized_keys(EVENT_VALUE_MAX + 1)), E2BIG);

    /* Every allocation fails in turn. */
    snprintf(
        keys, sizeof(keys), "%s",
        "<key>PublishesEvents</key><array><string>s.a</string><string>s.b</string></array>" LAUNCH(
            STREAM("s.a", EVENT("e1", "1") EVENT("e2", "2")) STREAM("s.c", EVENT("e3", "3"))));
    for (long at = 1;; at++) {
        int error;

        {
            /* The property list is parsed first, so the count starts behind it. */
            const char *text = job_text("parsed", keys);
            struct plist *plist =
                plist_parse(&rt.mem, (const unsigned char *)text, strlen(text), NULL);
            struct definition def;
            long live = f.live;

            memset(&def, 0, sizeof(def));
            f.fail_at = f.alloc_calls + at;
            error = events_parse(&f.p, &rt.log, DOMAIN_SYSTEM, plist, &def);
            f.fail_at = 0;
            CHECK(error == 0 || error == ENOMEM);
            CHECK((error == 0) == (def.events != NULL));
            events_definition_free(&rt.mem, &def);
            CHECK_INT(f.live, live);
            plist_free(&rt.mem, plist);
        }
        if (error == 0) {
            break;
        }
        failed++;
    }
    /* The definition, its list, three streams, two lists, three names and descriptors. */
    CHECK_INT(failed, 13);
    CHECK_INT(fake_log_count_with(&f, "not loaded"), 0);
    close_world();
}

/* ---- the publisher ---- */

static void test_publisher(void)
{
    static struct told t;
    static struct told t2;
    static struct taken k;
    struct events_caller caller;
    struct domain *user;
    struct service *p;
    struct service *a;
    struct service *b;
    struct service *other = NULL;
    struct told *now;
    uint64_t tokens[4];
    uint64_t last = 0;
    size_t total;

    open_world();
    user = user_domain(USER);
    p = load(&rt.system, "pub", PUBLISHES("s.one"));
    a = load(&rt.system, "a", LAUNCH(STREAM("s.one", EVENT("e1", "1") EVENT("e2", "2"))));
    b = load(user, "b", LAUNCH(STREAM("s.one", EVENT("e1", "3"))));

    /* Nobody runs. */
    caller = of(p);
    CHECK(caller.pid <= 0);
    CHECK_INT(next_as(caller, "s.one", &t), EPERM);
    caller.pid = 4242;
    CHECK_INT(next_as(caller, "s.one", &t), EPERM);
    CHECK_INT(t.calls, 0);

    start(p);
    now = ask(p, "s.one");
    /* A process that asks for the first time gets all of them, and the barrier. */
    CHECK_INT(now->count, 3);
    CHECK(now->barrier);
    CHECK(is_add(&now->changes[0], PLAIN_INT, 1, 0));
    CHECK(is_add(&now->changes[1], PLAIN_INT, 2, 0));
    CHECK(is_add(&now->changes[2], PLAIN_INT, 3, USER));
    for (size_t i = 0; i < 3; i++) {
        tokens[i] = now->changes[i].token;
        CHECK(tokens[i] > last);
        last = tokens[i];
    }
    /* Nothing new: the request waits. A second one takes its place. */
    CHECK_INT(next(p, "s.one", &t), 0);
    CHECK_INT(t.calls, 0);
    CHECK_INT(next(p, "s.one", &t2), 0);
    CHECK(is_cancelled_told(&t));
    CHECK_INT(t2.calls, 0);

    /* A new entry is an addition, at once. */
    start(b);
    CHECK_INT(set(b, "s.one", "x", 9), 0);
    CHECK_INT(t2.calls, 1);
    CHECK_INT(t2.count, 1);
    CHECK(!t2.barrier);
    CHECK(is_add(&t2.changes[0], PLAIN_UINT, 9, USER));
    tokens[3] = t2.changes[0].token;
    CHECK(tokens[3] > last);
    /* Another descriptor for it: the old token is gone and there is a new one. */
    CHECK_INT(next(p, "s.one", &t), 0);
    CHECK_INT(set(b, "s.one", "x", 10), 0);
    CHECK_INT(t.calls, 1);
    CHECK_INT(t.count, 2);
    CHECK(!t.changes[0].add && t.changes[0].token == tokens[3]);
    CHECK(is_add(&t.changes[1], PLAIN_UINT, 10, USER));
    CHECK(t.changes[1].token > tokens[3]);
    tokens[3] = t.changes[1].token;
    /* The same descriptor again is a new token all the same. */
    CHECK_INT(set(b, "s.one", "x", 10), 0);
    now = ask(p, "s.one");
    CHECK_INT(now->count, 2);
    CHECK(!now->changes[0].add && now->changes[0].token == tokens[3]);
    CHECK(now->changes[1].add && now->changes[1].token > tokens[3]);
    tokens[3] = now->changes[1].token;
    /* Its removal. */
    CHECK_INT(next(p, "s.one", &t), 0);
    CHECK_INT(unset(b, "s.one", "x"), 0);
    CHECK_INT(t.calls, 1);
    CHECK_INT(t.count, 1);
    CHECK(!t.changes[0].add && t.changes[0].token == tokens[3] && !t.barrier);
    /* What is not there is gone as well. */
    CHECK_INT(unset(b, "s.one", "x"), 0);
    CHECK_INT(unset(b, "s.none", "x"), 0);
    /* What was added and removed between two requests is nothing. */
    CHECK_INT(set(b, "s.one", "y", 1), 0);
    CHECK_INT(unset(b, "s.one", "y"), 0);
    CHECK_INT(next(p, "s.one", &t), 0);
    CHECK_INT(t.calls, 0);

    /* Who may ask. */
    start(a);
    CHECK_INT(next(a, "s.one", &t2), EPERM);
    CHECK_INT(next(b, "s.one", &t2), EPERM);
    CHECK_INT(next(p, "s.two", &t2), EPERM);
    CHECK_INT(next(p, "", &t2), EPERM);
    CHECK_INT(next(p, long_name(EVENT_STREAM_NAME_MAX + 1, 's'), &t2), EPERM);
    CHECK_INT(fire(a, "s.one", tokens[0], 1), EPERM);
    CHECK_INT(fire(p, "s.two", tokens[0], 1), EPERM);
    CHECK_INT(limit(a, "s.one", 1), EPERM);
    CHECK_INT(limit(p, "s.two", 1), EPERM);
    caller = of(p);
    caller.pid += 1000; /* a child of it, or anybody */
    CHECK_INT(next_as(caller, "s.one", &t2), EPERM);
    CHECK_INT(events_fire(&rt, &caller, "s.one", tokens[0], NULL, 0), EPERM);
    CHECK_INT(events_limit(&rt, &caller, "s.one", 1), EPERM);
    CHECK_INT(take_as(caller, "s.one", &k), EPERM);
    CHECK_INT(events_set(&rt, &caller, "s.one", "e", NULL, 0), EPERM);
    caller.pid = 0;
    CHECK_INT(next_as(caller, "s.one", &t2), EPERM);
    caller.pid = -1;
    CHECK_INT(next_as(caller, "s.one", &t2), EPERM);
    /* The same pid with another version is another program. */
    caller = of(p);
    caller.pid_version = 2;
    CHECK_INT(next_as(caller, "s.one", &t2), EPERM);
    CHECK_INT(events_fire(&rt, &caller, "s.one", tokens[0], NULL, 0), EPERM);
    CHECK_INT(events_limit(&rt, &caller, "s.one", 1), EPERM);
    caller = of(b);
    caller.pid_version = 2;
    CHECK_INT(events_set(&rt, &caller, "s.one", "e", NULL, 0), EPERM);
    CHECK_INT(take_as(caller, "s.one", &k), EPERM);
    CHECK_INT(k.calls, 0);
    CHECK_INT(t2.calls, 0);
    CHECK_INT(t.calls, 0);
    /* The next process of the job has a version of its own. */
    end(b);
    start(b);
    caller = of(b);
    caller.pid_version = 2;
    CHECK_INT(events_set(&rt, &caller, "s.one", "e", NULL, 0), 0);
    CHECK_INT(unset(b, "s.one", "e"), EPERM);
    end(b);
    start(b);

    /* A stream has one publisher. */
    CHECK_INT(try_load(&rt.system, "second", PUBLISHES("s.one"), &other), EEXIST);
    CHECK_INT(try_load(&rt.system, "second",
                       "<key>PublishesEvents</key><array><string>s.new</string>"
                       "<string>s.one</string></array>" LAUNCH(STREAM("s.one", EVENT("e", "5"))),
                       &other),
              EEXIST);
    CHECK_INT(t.calls, 0);
    /* Nothing of it was kept: the name that was free is free. */
    other = load(&rt.system, "third", PUBLISHES("s.new"));
    start(other);
    CHECK_INT(next(other, "s.one", &t2), EPERM);
    now = ask(other, "s.new");
    CHECK(now->count == 0 && now->barrier);
    unload(other);
    /* A job of a user that names a stream does not publish it. */
    other = load(user, "mine", PUBLISHES("s.mine"));
    start(other);
    CHECK_INT(next(other, "s.mine", &t2), EPERM);
    CHECK_INT(next(other, "s.one", &t2), EPERM);
    unload(other);
    other = load(&rt.system, "third", PUBLISHES("s.mine"));
    unload(other);

    /* More than one answer holds: 64, 64 and the rest, with the barrier at the end. */
    for (unsigned i = 0; i < 100; i++) {
        char name[16];

        snprintf(name, sizeof(name), "n%u", i);
        CHECK_INT(set(i % 2 == 0 ? a : b, "s.one", name, i), 0);
    }
    CHECK_INT(t.calls, 1);
    CHECK_INT(t.count, 1);
    end(p);
    start(p);
    total = 0;
    last = 0;
    for (int round = 0; round < 2; round++) {
        now = ask(p, "s.one");
        CHECK_INT(now->count, round == 0 ? EVENT_CHANGES_MAX : 3 + 100 - EVENT_CHANGES_MAX);
        CHECK_INT(now->barrier, round == 1);
        for (size_t i = 0; i < now->count; i++) {
            CHECK(now->changes[i].add && now->changes[i].token > last);
            last = now->changes[i].token;
        }
        total += now->count;
    }
    CHECK_INT(total, 3 + 100);
    CHECK_INT(next(p, "s.one", &t), 0);
    CHECK_INT(t.calls, 0);
    unload(b);
    CHECK_INT(t.calls, 1);
    CHECK(t.error == 0 && !t.barrier);
    /* Those of b in this stream: one from its property list and those it set. */
    CHECK_INT(t.count, 1 + 50);
    for (size_t i = 0; i < t.count; i++) {
        CHECK(!t.changes[i].add);
    }
    unload(a);
    unload(p);
    /* The removals of the answer that nobody named are freed a few in each call. */
    close_world();
}

/* A publisher with no subscription hears that, and 65 removals take two answers. */
static void test_barrier(void)
{
    static struct told t;
    struct service *p;
    struct service *a;
    struct told *now;

    open_world();
    p = load(&rt.system, "pub", PUBLISHES("s.one"));
    a = load(&rt.system, "a", "");
    start(p);
    start(a);
    now = ask(p, "s.one");
    CHECK(now->count == 0 && now->barrier);
    CHECK_INT(next(p, "s.one", &t), 0);
    CHECK_INT(t.calls, 0);
    for (unsigned i = 0; i < 64; i++) {
        CHECK_INT(set(a, "s.one", long_name(1 + i, 'n'), i), 0);
    }
    CHECK(t.calls == 1 && t.count == 1 && !t.barrier);
    now = ask(p, "s.one");
    CHECK(now->count == 63 && !now->barrier);
    /* The publisher's own subscription is one more, so that 65 go at once. */
    CHECK_INT(set(p, "s.one", "own", 1), 0);
    now = ask(p, "s.one");
    CHECK(now->count == 1 && now->changes[0].add);
    for (unsigned i = 0; i < 64; i++) {
        CHECK_INT(unset(a, "s.one", long_name(1 + i, 'n')), 0);
    }
    CHECK_INT(unset(p, "s.one", "own"), 0);
    now = ask(p, "s.one");
    CHECK(now->count == EVENT_CHANGES_MAX && !now->barrier);
    now = ask(p, "s.one");
    CHECK(now->count == 1 && !now->changes[0].add && !now->barrier);
    CHECK_INT(next(p, "s.one", &t), 0);
    CHECK_INT(t.calls, 0);
    unload(a);
    unload(p);
    CHECK(is_cancelled_told(&t));
    close_world();
}

/* An answer that cannot be sent tells nothing: the next request gets the same. */
static void test_unsent(void)
{
    static struct told t;
    static struct taken k;
    struct service *p;
    struct service *a;
    struct told *now;
    uint64_t token;
    uint64_t second;

    open_world();
    p = load(&rt.system, "pub", PUBLISHES("s.one"));
    a = load(&rt.system, "a", LAUNCH(STREAM("s.one", EVENT("e1", "1"))));
    start(p);
    start(a);
    unsent = 1;
    CHECK_INT(next(p, "s.one", &t), 0);
    CHECK(t.calls == 1 && t.error == ENOMEM);
    now = ask(p, "s.one");
    CHECK(now->count == 1 && now->changes[0].add && now->barrier);
    token = now->changes[0].token;

    /* A removal, and a request that waited. */
    CHECK_INT(set(a, "s.one", "e2", 2), 0);
    now = ask(p, "s.one");
    CHECK(now->count == 1 && now->changes[0].add && !now->barrier);
    second = now->changes[0].token;
    CHECK_INT(next(p, "s.one", &t), 0);
    CHECK_INT(t.calls, 0);
    unsent = 1;
    CHECK_INT(unset(a, "s.one", "e2"), 0);
    CHECK(t.calls == 1 && t.error == ENOMEM);
    now = ask(p, "s.one");
    CHECK(now->count == 1 && !now->changes[0].add && now->changes[0].token == second);
    CHECK(!now->barrier);
    CHECK_INT(next(p, "s.one", &t), 0);
    CHECK_INT(t.calls, 0);

    /* An event stays the oldest one, not handed out. */
    CHECK_INT(fire(p, "s.one", token, 100), 0);
    unsent = 1;
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(k.calls == 1 && k.error == ENOMEM);
    CHECK(events_wanted(&rt, a));
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 100));
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK_INT(k.calls, 0);
    CHECK(!events_wanted(&rt, a));
    unsent = 1;
    CHECK_INT(fire(p, "s.one", token, 101), 0);
    CHECK(k.calls == 1 && k.error == ENOMEM);
    CHECK(events_wanted(&rt, a));
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 101));
    CHECK_INT(unsent, 0);
    unload(a);
    unload(p);
    close_world();
}

/* Only what a process names is taken in: anything else gets the same answer again. */
static void test_acknowledged(void)
{
    static struct told t;
    static struct taken k;
    struct told_change first;
    struct events_caller pc;
    struct events_caller ac;
    struct service *p;
    struct service *a;
    uint64_t token;
    uint64_t id;

    open_world();
    p = load(&rt.system, "pub", PUBLISHES("s.one"));
    a = load(&rt.system, "a", LAUNCH(STREAM("s.one", EVENT("e1", "1"))));
    start(p);
    start(a);
    pc = of(p);
    ac = of(a);

    /* The first answer, and again for a request that does not name it. */
    CHECK_INT(next_after(pc, "s.one", 0, &t), 0);
    CHECK(t.calls == 1 && t.error == 0 && t.count == 1 && t.barrier);
    CHECK_INT(t.serial, 1);
    first = t.changes[0];
    token = first.token;
    CHECK_INT(next_after(pc, "s.one", 0, &t), 0);
    CHECK(t.calls == 1 && t.error == 0 && t.count == 1 && t.barrier);
    CHECK_INT(t.serial, 1);
    CHECK(memcmp(&t.changes[0], &first, sizeof(first)) == 0);
    CHECK_INT(next_after(pc, "s.one", 7, &t), 0);
    CHECK(t.calls == 1 && t.count == 1 && t.barrier && t.serial == 1);
    /* Also when what it told is gone meanwhile: the removal comes after it. */
    CHECK_INT(set(a, "s.one", "e2", 2), 0);
    CHECK_INT(unset(a, "s.one", "e1"), 0);
    CHECK_INT(next_after(pc, "s.one", 0, &t), 0);
    CHECK(t.calls == 1 && t.count == 1 && t.barrier && t.serial == 1);
    CHECK(memcmp(&t.changes[0], &first, sizeof(first)) == 0);
    CHECK_INT(fire(p, "s.one", token, 1), ESRCH);
    /* Named: the next answer has what came since. */
    CHECK_INT(next_after(pc, "s.one", 1, &t), 0);
    CHECK(t.calls == 1 && t.count == 2 && !t.barrier);
    CHECK_INT(t.serial, 2);
    CHECK(!t.changes[0].add && t.changes[0].token == token);
    CHECK(t.changes[1].add && t.changes[1].token > token);
    token = t.changes[1].token;
    /* A request that waits is answered with the next serial. */
    CHECK_INT(next_after(pc, "s.one", 2, &t), 0);
    CHECK_INT(t.calls, 0);
    CHECK_INT(set(a, "s.one", "e3", 3), 0);
    CHECK(t.calls == 1 && t.count == 1 && t.serial == 3);
    /* An answer that was not sent is none: its serial comes with the next one. */
    CHECK_INT(next_after(pc, "s.one", 3, &t), 0);
    CHECK_INT(t.calls, 0);
    unsent = 1;
    CHECK_INT(set(a, "s.one", "e4", 4), 0);
    CHECK(t.calls == 1 && t.error == ENOMEM);
    CHECK_INT(next_after(pc, "s.one", 3, &t), 0);
    CHECK(t.calls == 1 && t.error == 0 && t.count == 1 && t.changes[0].add);
    CHECK_INT(t.serial, 4);
    /* A new process starts from nothing, whatever it names. */
    end(p);
    start(p);
    pc = of(p);
    CHECK_INT(next_after(pc, "s.one", 4, &t), 0);
    CHECK(t.calls == 1 && t.error == 0 && t.count == 3 && t.barrier);
    CHECK_INT(t.serial, 1);
    CHECK_INT(t.changes[0].token, token);

    CHECK_INT(fire(p, "s.one", token, 10), 0);
    CHECK_INT(fire(p, "s.one", token, 11), 0);
    CHECK_INT(take_handled(ac, "s.one", 0, &k), 0);
    CHECK(is_event(&k, "e2", 10));
    id = k.id;
    CHECK(id != 0);
    /* Without `handled`, or with another number, the same event again. */
    CHECK_INT(take_handled(ac, "s.one", 0, &k), 0);
    CHECK(is_event(&k, "e2", 10));
    CHECK_INT(k.id, id);
    CHECK_INT(take_handled(ac, "s.one", id + 1, &k), 0);
    CHECK(is_event(&k, "e2", 10));
    CHECK_INT(k.id, id);
    /* Named: the next one. */
    CHECK_INT(take_handled(ac, "s.one", id, &k), 0);
    CHECK(is_event(&k, "e2", 11));
    CHECK(k.id > id);
    /* The id of the one before, as after an answer that was lost: nothing is dropped. */
    CHECK_INT(take_handled(ac, "s.one", id, &k), 0);
    CHECK(is_event(&k, "e2", 11));
    id = k.id;
    /* An event that this process was not handed is not handled by its id. */
    end(a);
    start(a);
    ac = of(a);
    CHECK_INT(take_handled(ac, "s.one", id, &k), 0);
    CHECK(is_event(&k, "e2", 11));
    CHECK_INT(k.id, id);
    CHECK_INT(take_handled(ac, "s.one", id, &k), 0);
    CHECK_INT(k.calls, 0);
    CHECK(!events_wanted(&rt, a));
    /* Nor one whose answer was not sent. */
    unsent = 1;
    CHECK_INT(fire(p, "s.one", token, 12), 0);
    CHECK(k.calls == 1 && k.error == ENOMEM);
    CHECK_INT(take_handled(ac, "s.one", id + 1, &k), 0);
    CHECK(is_event(&k, "e2", 12));
    CHECK_INT(k.id, id + 1);
    CHECK(events_wanted(&rt, a));
    unload(a);
    unload(p);
    close_world();
}

/* The version of a job's process is kept for its run, also when launchd keeps nothing else. */
static void test_bound(void)
{
    static unsigned char one[EVENT_VALUE_MAX + 1];
    struct events_caller caller;
    struct service *a;
    size_t length;

    open_world();
    a = load(&rt.system, "a", "");
    start(a);
    caller = of(a);
    CHECK_INT(set(a, "s.one", "e", 1), 0);
    CHECK_INT(unset(a, "s.one", "e"), 0);
    CHECK(a->events == NULL);
    /* A program that the process executed later is not the job. */
    caller.pid_version = 2;
    length = plain(PLAIN_UINT, 1, one);
    CHECK_INT(events_set(&rt, &caller, "s.one", "e", one, length), EPERM);
    CHECK(a->events == NULL);
    caller.pid_version = 1;
    CHECK_INT(events_set(&rt, &caller, "s.one", "e", one, length), 0);
    CHECK_INT(unset(a, "s.one", "e"), 0);
    /* The next process is known by the version it asks with first. */
    end(a);
    start(a);
    caller = of(a);
    caller.pid_version = 2;
    CHECK_INT(events_set(&rt, &caller, "s.one", "e", one, length), 0);
    CHECK_INT(events_set(&rt, &caller, "s.one", "e", NULL, 0), 0);
    CHECK(a->events == NULL);
    caller.pid_version = 1;
    CHECK_INT(events_set(&rt, &caller, "s.one", "e", one, length), EPERM);
    unload(a);
    close_world();
}

/* What a publisher set for its stream holds for its process, not for the next one. */
static void test_limit_forgotten(void)
{
    struct service *p;
    struct service *a;
    uint64_t token;

    open_world();
    p = load(&rt.system, "pub", PUBLISHES("s.one"));
    a = load(&rt.system, "a", LAUNCH(STREAM("s.one", EVENT("e1", "1"))));
    start(p);
    token = ask(p, "s.one")->changes[0].token;
    CHECK_INT(limit(p, "s.one", 0), EINVAL);
    CHECK_INT(limit(p, "s.one", 1), 0);
    CHECK_INT(fire(p, "s.one", token, 1), 0);
    CHECK_INT(fire(p, "s.one", token, 2), ENOBUFS);
    end(p);
    start(p);
    CHECK_INT(fire(p, "s.one", token, 2), 0);
    /* More than launchd's own number is that number. */
    CHECK_INT(limit(p, "s.one", 1000), 0);
    for (uint64_t n = 3; n <= EVENT_QUEUE_MAX; n++) {
        CHECK_INT(fire(p, "s.one", token, n), 0);
    }
    CHECK_INT(fire(p, "s.one", token, 65), ENOBUFS);
    unload(a);
    unload(p);
    close_world();
}

/* The events of an entry go with it, and start nothing. */
static void test_entry_gone(void)
{
    static struct taken k;
    struct service *p;
    struct service *a;
    struct told *now;
    uint64_t one;
    uint64_t two;

    open_world();
    p = load(&rt.system, "pub", PUBLISHES("s.one"));
    a = load(&rt.system, "a", LAUNCH(STREAM("s.one", EVENT("e1", "1"))));
    start(p);
    start(a);
    one = ask(p, "s.one")->changes[0].token;
    CHECK_INT(set(a, "s.one", "e2", 2), 0);
    two = ask(p, "s.one")->changes[0].token;
    CHECK_INT(fire(p, "s.one", one, 10), 0);
    CHECK_INT(fire(p, "s.one", one, 11), 0);
    CHECK_INT(fire(p, "s.one", two, 20), 0);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 10));
    /* Removed: the one that waited is gone, the one that the process has is its own. */
    CHECK_INT(unset(a, "s.one", "e1"), 0);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e2", 20));
    /* Replaced: the event was for the entry that was there. */
    CHECK_INT(fire(p, "s.one", two, 21), 0);
    CHECK_INT(set(a, "s.one", "e2", 3), 0);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK_INT(k.calls, 0);
    CHECK(!events_wanted(&rt, a));
    now = ask(p, "s.one");
    CHECK(now->count == 3 && now->changes[2].add);
    two = now->changes[2].token;
    /* The process ends with an event of an entry that is gone: nothing waits for the job. */
    CHECK_INT(fire(p, "s.one", two, 30), 0);
    CHECK(is_event(&k, "e2", 30));
    CHECK_INT(fire(p, "s.one", two, 31), 0);
    CHECK_INT(unset(a, "s.one", "e2"), 0);
    CHECK(events_wanted(&rt, a));
    end(a);
    CHECK(!events_wanted(&rt, a));
    hold(a, false);
    f.now_ms += 2 * THROTTLE;
    settle();
    CHECK(a->pid <= 0);
    CHECK_INT(fake_log_count_with(&f, DROPPED), 0);
    unload(a);
    unload(p);
    close_world();
}

/* What the events and the descriptors of one user may hold. */
static void test_bytes(void)
{
    static struct taken k;
    static uint64_t tokens[8][8];
    struct service *jobs[8];
    struct domain *user;
    struct service *p;
    struct service *root;
    struct events_caller caller;
    uint64_t root_token;
    unsigned long fired = 0;
    size_t n = 0;
    int error = 0;
    char stream[16];
    char label[16];

    open_world();
    user = user_domain(USER);
    add_text(&n, "<key>PublishesEvents</key><array>");
    for (int s = 0; s < 8; s++) {
        add_text(&n, "<string>b.%d</string>", s);
    }
    add_text(&n, "</array>");
    p = load(&rt.system, "pub", keys_text);
    n = 0;
    add_text(&n, "<key>LaunchEvents</key><dict>");
    for (int s = 0; s < 8; s++) {
        add_text(&n, "<key>b.%d</key><dict><key>e</key><dict/></dict>", s);
    }
    add_text(&n, "</dict>");
    for (int j = 0; j < 8; j++) {
        snprintf(label, sizeof(label), "user%d", j);
        jobs[j] = load(user, label, keys_text);
        hold(jobs[j], true);
    }
    root = load(&rt.system, "root", LAUNCH(STREAM("b.0", EVENT("e", "1"))));
    hold(root, true);
    start(p);
    for (int s = 0; s < 8; s++) {
        struct told *now;

        snprintf(stream, sizeof(stream), "b.%d", s);
        now = ask(p, stream);
        CHECK_INT(now->count, s == 0 ? 9 : 8);
        /* In the order in which the jobs were loaded. */
        for (int j = 0; j < 8; j++) {
            tokens[j][s] = now->changes[j].token;
            CHECK_INT(now->changes[j].uid, USER);
        }
        if (s == 0) {
            root_token = now->changes[8].token;
        }
    }
    /* 64 feeds of 64 events of 4096 bytes are more than one user may have. */
    for (int j = 0; j < 8 && error == 0; j++) {
        for (int s = 0; s < 8 && error == 0; s++) {
            snprintf(stream, sizeof(stream), "b.%d", s);
            for (unsigned i = 0; i < EVENT_QUEUE_MAX && error == 0; i++) {
                error = fire_kind(p, stream, tokens[j][s], PLAIN_FULL, i);
                fired += error == 0;
            }
        }
    }
    CHECK_INT(error, ENOBUFS);
    CHECK(fired * EVENT_VALUE_MAX <= USER_EVENT_BYTES_MAX);
    CHECK((fired + 1) * (EVENT_VALUE_MAX + 256) > USER_EVENT_BYTES_MAX - 64 * 256);
    /* Not in another feed either, and no descriptor; another user is not held up by it. */
    CHECK_INT(fire_kind(p, "b.7", tokens[7][7], PLAIN_FULL, 1), ENOBUFS);
    start(jobs[7]);
    caller = of(jobs[7]);
    (void)plain(PLAIN_FULL, 1, value);
    CHECK_INT(events_set(&rt, &caller, "b.7", "more", value, EVENT_VALUE_MAX), ENOSPC);
    CHECK_INT(fire_kind(p, "b.0", root_token, PLAIN_FULL, 1), 0);
    /* An event that is handled makes room for one. */
    start(jobs[0]);
    CHECK_INT(take(jobs[0], "b.0", &k), 0);
    CHECK_INT(k.calls, 1);
    CHECK_INT(fire_kind(p, "b.7", tokens[7][7], PLAIN_FULL, 1), ENOBUFS);
    CHECK_INT(take(jobs[0], "b.0", &k), 0);
    CHECK_INT(k.calls, 1);
    CHECK_INT(fire_kind(p, "b.7", tokens[7][7], PLAIN_FULL, 1), 0);
    CHECK_INT(fire_kind(p, "b.7", tokens[7][7], PLAIN_FULL, 2), ENOBUFS);
    for (int j = 0; j < 8; j++) {
        unload(jobs[j]);
    }
    /* Nothing is counted for a user who has nothing. */
    jobs[0] = load(user, "again", keys_text);
    hold(jobs[0], true);
    snprintf(stream, sizeof(stream), "b.%d", 3);
    CHECK_INT(fire_kind(p, stream, ask(p, stream)->changes[8].token, PLAIN_FULL, 1), 0);
    unload(jobs[0]);
    unload(root);
    unload(p);
    close_world();
}

/* An event starts the job it is for, and one that was not handled starts it again. */
static void test_starts(void)
{
    static struct taken k;
    struct service *p;
    struct service *a;
    struct told *now;
    uint64_t token;
    pid_t first;

    open_world();
    p = load(&rt.system, "pub", PUBLISHES("s.one"));
    a = load(&rt.system, "a", LAUNCH(STREAM("s.one", EVENT("e1", "1"))));
    start(p);
    now = ask(p, "s.one");
    CHECK_INT(now->count, 1);
    token = now->changes[0].token;
    settle();
    CHECK(a->pid <= 0);
    /* Not within the request, and then at once. */
    CHECK_INT(fire(p, "s.one", token, 7), 0);
    CHECK(a->pid <= 0);
    settle();
    CHECK(a->pid > 0);
    first = a->pid;
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 7));
    /* It ends without asking again: the event was not handled, so it is started once more. */
    f.now_ms += THROTTLE;
    fake_exit_child(&f, first, 0);
    settle();
    CHECK(a->pid > 0 && a->pid != first);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 7));
    /* Handled: it ends and stays so. */
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK_INT(k.calls, 0);
    f.now_ms += THROTTLE;
    fake_exit_child(&f, a->pid, 0);
    settle();
    CHECK(a->pid <= 0);
    f.now_ms += 10 * THROTTLE;
    settle();
    CHECK(a->pid <= 0);
    /* Nothing is started while the system goes down. */
    rt.shutting_down = true;
    CHECK(fire(p, "s.one", token, 8) != 0 || a->pid <= 0);
    settle();
    CHECK(a->pid <= 0);
    rt.shutting_down = false;
    unload(a);
    unload(p);
    close_world();
}

/* How many lines of the log have this text. */
static int logged(const char *text)
{
    int count = 0;

    for (size_t i = 0; i < (size_t)f.nlogs; i++) {
        count += strstr(f.logs[i].line, text) != NULL;
    }
    return count;
}

/* Turns in which no time passes and after which a timer is due: launchd would not sleep. */
static unsigned busy_turns(int turns, uint64_t step_ms)
{
    unsigned due = 0;

    for (int i = 0; i < turns; i++) {
        f.now_ms += step_ms;
        runtime_turn(&rt, 0);
        runtime_turn(&rt, 0);
        due += rt.timers.first != NULL && rt.timers.first->deadline_ms <= f.now_ms;
    }
    return due;
}

/* An event that waits for a job that cannot be started now costs nothing until it can. */
static void test_waits(void)
{
    static struct taken k;
    struct service *p;
    struct service *a;
    struct event_arg arg;
    uint64_t token;
    int spawns;

    memset(&arg, 0, sizeof(arg));
    open_world();
    p = load(&rt.system, "pub", PUBLISHES("s.one"));
    a = load(&rt.system, "a", LAUNCH(STREAM("s.one", EVENT("e1", "1"))));
    start(p);
    token = ask(p, "s.one")->changes[0].token;

    /* Throttled: its process ended at once, and the event is still there. */
    CHECK_INT(fire(p, "s.one", token, 7), 0);
    settle();
    CHECK(a->pid > 0);
    fake_exit_child(&f, a->pid, 1);
    settle();
    CHECK(a->pid <= 0);
    spawns = f.spawn_calls;
    CHECK_INT(busy_turns(100, 0), 0);
    CHECK_INT(f.spawn_calls, spawns);
    /* The throttle is what starts it again, once. */
    f.now_ms += THROTTLE;
    settle();
    CHECK(a->pid > 0);
    CHECK_INT(f.spawn_calls, spawns + 1);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 7));
    CHECK_INT(take(a, "s.one", &k), 0);
    f.now_ms += THROTTLE;
    fake_exit_child(&f, a->pid, 0);
    settle();
    CHECK(a->pid <= 0);

    /* Disabled: nothing, for as long as it is, and the start when it is enabled. */
    arg.now_ms = f.now_ms;
    (void)runtime_event(&rt, a, EV_JOB_DISABLE, &arg);
    settle();
    CHECK_INT(fire(p, "s.one", token, 8), 0);
    spawns = f.spawn_calls;
    CHECK_INT(busy_turns(100, 60000), 0);
    CHECK_INT(f.spawn_calls, spawns);
    CHECK(a->pid <= 0);
    arg.now_ms = f.now_ms;
    (void)runtime_event(&rt, a, EV_JOB_ENABLE, &arg);
    settle();
    CHECK(a->pid > 0);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 8));
    CHECK_INT(take(a, "s.one", &k), 0);
    f.now_ms += THROTTLE;
    fake_exit_child(&f, a->pid, 0);
    settle();

    /* A program that cannot be started: launchd's own pauses, and no turn without sleep. */
    hold(a, true);
    CHECK_INT(fire(p, "s.one", token, 9), 0);
    settle();
    CHECK_INT(busy_turns(100, 0), 0);
    CHECK(a->pid <= 0);
    start(a);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 9));
    unload(a);
    unload(p);
    close_world();
}

/* A job that never asks for its event is not started for it for ever. */
static void test_never_taken(void)
{
    static struct taken k;
    struct service *p;
    struct service *a;
    uint64_t token;
    int spawns;

    open_world();
    p = load(&rt.system, "pub", PUBLISHES("s.one"));
    a = load(&rt.system, "a", LAUNCH(STREAM("s.one", EVENT("e1", "1"))));
    start(p);
    token = ask(p, "s.one")->changes[0].token;
    CHECK_INT(fire(p, "s.one", token, 7), 0);
    settle();
    spawns = f.spawn_calls;
    for (unsigned i = 0; i < EVENT_DELIVERIES_MAX; i++) {
        CHECK(a->pid > 0);
        CHECK_INT(f.spawn_calls, spawns + (int)i);
        CHECK_INT(logged("an event of the stream s.one is dropped"), 0);
        f.now_ms += THROTTLE;
        fake_exit_child(&f, a->pid, 0);
        settle();
    }
    CHECK(a->pid <= 0);
    CHECK_INT(logged("an event of the stream s.one is dropped"), 1);
    f.now_ms += 10 * THROTTLE;
    settle();
    CHECK(a->pid <= 0);
    CHECK_INT(f.spawn_calls, spawns + (int)EVENT_DELIVERIES_MAX - 1);
    /* The next event is one like any other. */
    CHECK_INT(fire(p, "s.one", token, 8), 0);
    settle();
    CHECK(a->pid > 0);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 8));
    unload(a);
    unload(p);
    close_world();
}

/* ---- events ---- */

static void test_events(void)
{
    static struct taken k;
    static struct taken k2;
    struct service *p;
    struct service *q;
    struct service *a;
    struct told *now;
    uint64_t token;
    uint64_t other;

    open_world();
    p = load(&rt.system, "pub",
             "<key>PublishesEvents</key><array><string>s.one</string>"
             "<string>s.two</string></array>");
    q = load(&rt.system, "q", PUBLISHES("s.q"));
    a = load(&rt.system, "a",
             LAUNCH(STREAM("s.one", EVENT("e1", "1")) STREAM("s.q", EVENT("eq", "2"))));
    start(p);
    start(q);
    now = ask(p, "s.one");
    CHECK_INT(now->count, 1);
    token = now->changes[0].token;
    now = ask(q, "s.q");
    CHECK_INT(now->count, 1);
    other = now->changes[0].token;
    CHECK(other != token);

    /* The subscriber does not run: the event waits, and is a reason to start it. */
    CHECK(!events_wanted(&rt, a));
    CHECK(!events_wanted(&rt, p));
    CHECK_INT(fire(p, "s.one", token, 100), 0);
    CHECK(events_wanted(&rt, a));
    CHECK(!events_wanted(&rt, p));
    /* No such token in this stream: gone, never there, or of another publisher. */
    CHECK_INT(fire(p, "s.one", 0, 1), ESRCH);
    CHECK_INT(fire(p, "s.one", token + 1000, 1), ESRCH);
    CHECK_INT(fire(p, "s.one", other, 1), ESRCH);
    CHECK_INT(fire(p, "s.two", token, 1), ESRCH);
    CHECK_INT(fire(q, "s.q", token, 1), ESRCH);
    CHECK_INT(fire(p, "s.q", other, 1), EPERM);
    CHECK_INT(fire(q, "s.one", token, 1), EPERM);

    start(a);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 100));
    /* It is handed out and not yet known to be handled. */
    CHECK(events_wanted(&rt, a));
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK_INT(k.calls, 0);
    CHECK(!events_wanted(&rt, a));
    /* The request that waits is answered by the event. */
    CHECK_INT(fire(p, "s.one", token, 101), 0);
    CHECK(is_event(&k, "e1", 101));
    /* One waiting request for a stream and process. */
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK_INT(take(a, "s.one", &k2), 0);
    CHECK(is_cancelled_taken(&k));
    CHECK_INT(k2.calls, 0);
    /* In the order in which they came. */
    CHECK_INT(fire(p, "s.one", token, 102), 0);
    CHECK_INT(fire(p, "s.one", token, 103), 0);
    CHECK_INT(fire(p, "s.one", token, 104), 0);
    CHECK(is_event(&k2, "e1", 102));
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 103));
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 104));
    /* Each stream of the job has its own. */
    CHECK_INT(fire(q, "s.q", other, 200), 0);
    CHECK_INT(take(a, "s.q", &k2), 0);
    CHECK(is_event(&k2, "eq", 200));
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK_INT(take(a, "s.q", &k2), 0);
    CHECK(k.calls == 0 && k2.calls == 0);
    CHECK(!events_wanted(&rt, a));

    /* The payload: none, the longest, one byte more, and what is not plain. */
    CHECK_INT(fire_kind(p, "s.one", token, PLAIN_NONE, 0), 0);
    CHECK(k.calls == 1 && k.error == 0 && !k.payload && k.length == 0);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK_INT(fire_kind(p, "s.one", token, PLAIN_FULL, 7), 0);
    CHECK(k.calls == 1 && k.length == EVENT_VALUE_MAX && k.bytes[15] == 7);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK_INT(fire_kind(p, "s.one", token, PLAIN_DEEP, 7), 0);
    CHECK(k.calls == 1 && k.error == 0);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK_INT(fire_kind(p, "s.one", token, PLAIN_LONG, 7), E2BIG);
    CHECK_INT(fire_kind(p, "s.one", token, PLAIN_DEEPER, 7), EINVAL);
    CHECK_INT(fire_kind(p, "s.one", token, PLAIN_BROKEN, 7), EINVAL);
    CHECK_INT(fire_kind(p, "s.one", token, PLAIN_ERROR, 7), EINVAL);
    {
        struct events_caller caller = of(p);

        CHECK_INT(events_fire(&rt, &caller, "s.one", token, NULL, 1), EINVAL);
        CHECK_INT(events_fire(&rt, &caller, "s.one", token, value, 0), EINVAL);
    }
    CHECK_INT(k.calls, 0);
    CHECK(!events_wanted(&rt, a));

    /* The system refuses new starts. */
    rt.shutting_down = true;
    CHECK_INT(fire(p, "s.one", token, 1), ESHUTDOWN);
    rt.shutting_down = false;
    CHECK_INT(k.calls, 0);
    CHECK(!events_wanted(&rt, a));

    /* A job takes from a stream in which it has nothing yet, and may subscribe later. */
    CHECK_INT(take(a, "s.two", &k2), 0);
    CHECK_INT(k2.calls, 0);
    CHECK_INT(set(a, "s.two", "late", 1), 0);
    now = ask(p, "s.two");
    CHECK_INT(now->count, 1);
    CHECK_INT(fire(p, "s.two", now->changes[0].token, 300), 0);
    CHECK(is_event(&k2, "late", 300));
    /* An event that waits goes with its entry. */
    CHECK_INT(fire(p, "s.two", now->changes[0].token, 301), 0);
    CHECK_INT(unset(a, "s.two", "late"), 0);
    CHECK_INT(fire(p, "s.two", now->changes[0].token, 302), ESRCH);
    CHECK_INT(take(a, "s.two", &k2), 0);
    CHECK_INT(k2.calls, 0);
    /* The stream of activities is not one of these. */
    CHECK_INT(take(a, "com.apple.xpc.activity", &k2), EINVAL);
    CHECK_INT(set(a, "com.apple.xpc.activity", "e", 1), EINVAL);
    unload(a);
    CHECK(is_cancelled_taken(&k));
    unload(q);
    unload(p);
    close_world();
}

static void test_queue(void)
{
    static struct taken k;
    struct service *p;
    struct service *a;
    struct service *b;
    uint64_t ta;
    uint64_t tb;
    struct told *now;

    open_world();
    p = load(&rt.system, "pub", PUBLISHES("s.one"));
    a = load(&rt.system, "a", LAUNCH(STREAM("s.one", EVENT("e1", "1") EVENT("e2", "2"))));
    b = load(&rt.system, "b", LAUNCH(STREAM("s.one", EVENT("e1", "3"))));
    start(p);
    now = ask(p, "s.one");
    ta = now->changes[0].token;
    tb = now->changes[2].token;
    /* The events of one stream that wait for one job, at the limit and one over it. */
    for (unsigned i = 0; i < EVENT_QUEUE_MAX; i++) {
        CHECK_INT(fire(p, "s.one", i % 2 == 0 ? ta : now->changes[1].token, i), 0);
    }
    CHECK_INT(fire(p, "s.one", ta, 64), ENOBUFS);
    CHECK_INT(fire(p, "s.one", now->changes[1].token, 64), ENOBUFS);
    /* That of another job is its own. */
    CHECK_INT(fire(p, "s.one", tb, 500), 0);
    start(a);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 0));
    /* The one that is handed out still waits. */
    CHECK_INT(fire(p, "s.one", ta, 64), ENOBUFS);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e2", 1));
    CHECK_INT(fire(p, "s.one", ta, 64), 0);
    CHECK_INT(fire(p, "s.one", ta, 65), ENOBUFS);

    /* The publisher lowers the number. What waits stays; only a new one is refused. */
    CHECK_INT(limit(p, "s.one", 0), EINVAL);
    CHECK_INT(limit(p, "s.one", 3), 0);
    CHECK_INT(fire(p, "s.one", ta, 66), ENOBUFS);
    for (unsigned i = 2; i < EVENT_QUEUE_MAX - 1; i++) {
        CHECK_INT(take(a, "s.one", &k), 0);
        CHECK(is_event(&k, i % 2 == 0 ? "e1" : "e2", i));
        /* Three wait at the least: the one that is handed out and two more. */
        CHECK_INT(fire(p, "s.one", ta, 66), ENOBUFS);
    }
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e2", 63));
    CHECK_INT(fire(p, "s.one", ta, 67), 0);
    CHECK_INT(fire(p, "s.one", ta, 68), ENOBUFS);
    CHECK_INT(fire(p, "s.one", tb, 501), 0);
    CHECK_INT(fire(p, "s.one", tb, 502), 0);
    CHECK_INT(fire(p, "s.one", tb, 503), ENOBUFS);
    /* Not above launchd's own number. */
    CHECK_INT(limit(p, "s.one", 1000), 0);
    for (unsigned i = 3; i < EVENT_QUEUE_MAX; i++) {
        CHECK_INT(fire(p, "s.one", tb, i), 0);
    }
    CHECK_INT(fire(p, "s.one", tb, 1), ENOBUFS);
    CHECK_INT(limit(p, "s.one", 1), 0);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 64));
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 67));
    CHECK_INT(fire(p, "s.one", ta, 69), ENOBUFS);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK_INT(k.calls, 0);
    CHECK_INT(fire(p, "s.one", ta, 70), 0);
    CHECK(is_event(&k, "e1", 70));
    CHECK_INT(fire(p, "s.one", ta, 71), ENOBUFS);
    /* The number is the stream's as long as the process lives that set it. */
    end(p);
    start(p);
    CHECK_INT(fire(p, "s.one", ta, 71), 0);
    unload(p);
    p = load(&rt.system, "pub", PUBLISHES("s.one"));
    start(p);
    CHECK_INT(fire(p, "s.one", ta, 72), 0);
    unload(a);
    unload(b);
    unload(p);
    close_world();
}

/* An event is delivered at least once, and not for ever. */
static void test_at_least_once(void)
{
    static struct taken k;
    struct service *p;
    struct service *a;
    uint64_t token;

    open_world();
    p = load(&rt.system, "pub", PUBLISHES("s.one"));
    a = load(&rt.system, "a", LAUNCH(STREAM("s.one", EVENT("e1", "1"))));
    start(p);
    token = ask(p, "s.one")->changes[0].token;
    start(a);
    CHECK_INT(fire(p, "s.one", token, 1), 0);
    CHECK_INT(fire(p, "s.one", token, 2), 0);
    CHECK_INT(fire(p, "s.one", token, 3), 0);
    f.nlogs = 0;
    /* They came while it ran: that this run ends without asking counts for nothing. */
    end(a);
    CHECK_INT(fake_log_count_with(&f, DROPPED), 0);
    for (unsigned run = 1; run <= EVENT_DELIVERIES_MAX; run++) {
        start(a);
        CHECK_INT(take(a, "s.one", &k), 0);
        CHECK(is_event(&k, "e1", 1));
        CHECK_INT(fake_log_count_with(&f, DROPPED), 0);
        end(a);
        CHECK(events_wanted(&rt, a));
    }
    /* It ended three runs: it is dropped, with one line, and the next one comes. */
    CHECK_INT(fake_log_count_with(&f, DROPPED), 1);
    CHECK_INT(fake_log_count_with(&f, "a: an event of the stream s.one is dropped"), 1);
    start(a);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 2));
    /* Asking again says that it was handled: it does not come again. */
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 3));
    end(a);
    start(a);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 3));
    end(a);
    start(a);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 3));
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK_INT(k.calls, 0);
    CHECK(!events_wanted(&rt, a));
    end(a);
    CHECK(is_cancelled_taken(&k));
    CHECK(!events_wanted(&rt, a));
    CHECK_INT(fake_log_count_with(&f, DROPPED), 1);
    /* The last one that waits is dropped as well, and then nothing is wanted. */
    CHECK_INT(fire(p, "s.one", token, 4), 0);
    for (unsigned run = 1; run <= EVENT_DELIVERIES_MAX; run++) {
        CHECK(events_wanted(&rt, a));
        start(a);
        CHECK_INT(take(a, "s.one", &k), 0);
        CHECK(is_event(&k, "e1", 4));
        end(a);
    }
    CHECK(!events_wanted(&rt, a));
    CHECK_INT(fake_log_count_with(&f, DROPPED), 2);
    unload(a);
    unload(p);
    close_world();
}

/* ---- when one of them dies ---- */

static void test_deaths(void)
{
    static struct told t;
    static struct taken k;
    struct service *p;
    struct service *a;
    struct service *b;
    struct told *now;
    uint64_t tokens[3];
    uint64_t token;

    open_world();
    p = load(&rt.system, "pub", PUBLISHES("s.one"));
    a = load(&rt.system, "a", LAUNCH(STREAM("s.one", EVENT("e1", "1"))));
    b = load(&rt.system, "b", "");
    start(p);
    start(a);
    start(b);
    CHECK_INT(set(b, "s.one", "x", 2), 0);
    CHECK_INT(set(b, "s.one", "y", 3), 0);
    now = ask(p, "s.one");
    CHECK_INT(now->count, 3);
    for (size_t i = 0; i < 3; i++) {
        tokens[i] = now->changes[i].token;
    }
    CHECK_INT(fire(p, "s.one", tokens[1], 10), 0);

    /* The publisher's process ends: its request goes, everything else stays. */
    CHECK_INT(next(p, "s.one", &t), 0);
    end(p);
    CHECK(is_cancelled_told(&t));
    CHECK(events_wanted(&rt, b));
    /* What happens while no publisher runs is kept, and removals are not news then. */
    CHECK_INT(unset(b, "s.one", "y"), 0);
    CHECK_INT(set(b, "s.one", "z", 4), 0);
    start(p);
    now = ask(p, "s.one");
    CHECK_INT(now->count, 3);
    CHECK(now->barrier);
    CHECK(now->changes[0].add && now->changes[0].token == tokens[0]);
    CHECK(now->changes[1].add && now->changes[1].token == tokens[1]);
    CHECK(is_add(&now->changes[2], PLAIN_UINT, 4, 0));
    CHECK(now->changes[2].token > tokens[2]);
    CHECK_INT(fire(p, "s.one", tokens[2], 1), ESRCH);
    tokens[2] = now->changes[2].token;

    /* The subscriber's process ends: what it set stays, and so do its events. */
    CHECK_INT(next(p, "s.one", &t), 0);
    CHECK_INT(take(a, "s.one", &k), 0);
    end(b);
    end(a);
    CHECK(is_cancelled_taken(&k));
    CHECK_INT(t.calls, 0);
    CHECK_INT(fire(p, "s.one", tokens[2], 11), 0);
    start(b);
    CHECK_INT(take(b, "s.one", &k), 0);
    CHECK(is_event(&k, "x", 10));
    CHECK_INT(take(b, "s.one", &k), 0);
    CHECK(is_event(&k, "z", 11));

    /* One more that the publisher has not been told, and then the job is unloaded. */
    end(p);
    start(p);
    now = ask(p, "s.one");
    CHECK(now->count == 3 && now->barrier);
    CHECK_INT(set(b, "s.one", "new", 5), 0);
    CHECK_INT(fire(p, "s.one", tokens[1], 12), 0);
    CHECK_INT(next(p, "s.one", &t), 0);
    CHECK(t.calls == 1 && t.count == 1 && t.changes[0].add);
    token = t.changes[0].token;
    CHECK_INT(set(b, "s.one", "untold", 6), 0);
    CHECK_INT(next(p, "s.one", &t), 0);
    CHECK(t.calls == 1 && t.count == 1);
    CHECK_INT(set(b, "s.one", "never", 7), 0);
    unload(b);
    /* Each token it was told is a removal; the one it never heard of is nothing. */
    now = ask(p, "s.one");
    CHECK_INT(now->count, 4);
    CHECK(!now->barrier);
    for (size_t i = 0; i < now->count; i++) {
        CHECK(!now->changes[i].add);
        CHECK(now->changes[i].token == tokens[1] || now->changes[i].token == tokens[2] ||
              now->changes[i].token == token || now->changes[i].token == t.changes[0].token);
    }
    CHECK_INT(fire(p, "s.one", tokens[1], 13), ESRCH);
    CHECK_INT(fire(p, "s.one", tokens[0], 14), 0);

    /* The publisher's job is unloaded: the stream has none, and all of it stays. */
    CHECK_INT(next(p, "s.one", &t), 0);
    unload(p);
    CHECK(is_cancelled_told(&t));
    CHECK(rt.events != NULL);
    start(a);
    CHECK_INT(take(a, "s.one", &k), 0);
    CHECK(is_event(&k, "e1", 14));
    CHECK_INT(set(a, "s.one", "more", 8), 0);
    /* A later publisher sees the subscriptions. */
    p = load(&rt.system, "pub2", PUBLISHES("s.one"));
    start(p);
    now = ask(p, "s.one");
    CHECK(now->count == 2 && now->barrier);
    CHECK(now->changes[0].token == tokens[0]);
    CHECK(is_add(&now->changes[1], PLAIN_UINT, 8, 0));
    unload(a);
    now = ask(p, "s.one");
    CHECK(now->count == 2 && !now->changes[0].add && !now->changes[1].add);
    unload(p);
    CHECK(rt.events == NULL);

    /* A stream without a publisher is not an error. */
    a = load(&rt.system, "a", LAUNCH(STREAM("s.apple", EVENT("e1", "1"))));
    start(a);
    CHECK_INT(take(a, "s.apple", &k), 0);
    CHECK_INT(set(a, "s.apple", "e2", 2), 0);
    CHECK_INT(k.calls, 0);
    CHECK(!events_wanted(&rt, a));
    /* events_free ends what is left, whoever has it. */
    events_free(&rt);
    CHECK(is_cancelled_taken(&k));
    CHECK(rt.events == NULL && a->events == NULL);
    events_free(&rt);
    events_definition_free(&rt.mem, &a->def);
    close_world();
}

/* ---- limits ---- */

static void test_limits(void)
{
    static struct taken takes[JOB_SUBSCRIPTIONS_MAX + 1];
    struct service *jobs[USER_SUBSCRIPTIONS_MAX / JOB_SUBSCRIPTIONS_MAX + 1];
    struct service *other = NULL;
    struct domain *user;
    struct domain *second;
    struct service *a;
    char name[32];

    open_world();
    user = user_domain(USER);
    second = user_domain(OTHER_USER);
    a = load(&rt.system, "a", "");
    start(a);
    /* The names, at the limit and one over it. */
    CHECK_INT(set(a, long_name(EVENT_STREAM_NAME_MAX, 's'), "e", 1), 0);
    CHECK_INT(set(a, long_name(EVENT_STREAM_NAME_MAX + 1, 's'), "e", 1), ENOSPC);
    CHECK_INT(set(a, "", "e", 1), EINVAL);
    CHECK_INT(set(a, "s", long_name(EVENT_NAME_MAX, 'e'), 1), 0);
    CHECK_INT(set(a, "s", long_name(EVENT_NAME_MAX + 1, 'e'), 1), ENOSPC);
    CHECK_INT(set(a, "s", "", 1), EINVAL);
    CHECK_INT(unset(a, "s", long_name(EVENT_NAME_MAX + 1, 'e')), ENOSPC);
    CHECK_INT(unset(a, long_name(EVENT_STREAM_NAME_MAX + 1, 's'), "e"), ENOSPC);
    CHECK_INT(take(a, long_name(EVENT_STREAM_NAME_MAX, 't'), &takes[0]), 0);
    CHECK_INT(take(a, long_name(EVENT_STREAM_NAME_MAX + 1, 't'), &takes[1]), ENOSPC);
    CHECK_INT(take(a, "", &takes[1]), EINVAL);
    /* Names are bytes. */
    CHECK_INT(set(a, "\1\2\377 ", "\3\n\177\200", 1), 0);
    CHECK_INT(unset(a, "\1\2\377 ", "\3\n\177\200"), 0);
    /* A descriptor. */
    CHECK_INT(set_kind(a, "s", "e", PLAIN_FULL, 1), 0);
    CHECK_INT(set_kind(a, "s", "e", PLAIN_LONG, 1), E2BIG);
    CHECK_INT(set_kind(a, "s", "e", PLAIN_DEEP, 1), 0);
    CHECK_INT(set_kind(a, "s", "e", PLAIN_DEEPER, 1), EINVAL);
    CHECK_INT(set_kind(a, "s", "e", PLAIN_BROKEN, 1), EINVAL);
    CHECK_INT(set_kind(a, "s", "e", PLAIN_ERROR, 1), EINVAL);
    {
        struct events_caller caller = of(a);

        CHECK_INT(events_set(&rt, &caller, "s", "e", value, 0), EINVAL);
    }
    end(a);
    CHECK(is_cancelled_taken(&takes[0]));
    start(a);
    CHECK_INT(unset(a, long_name(EVENT_STREAM_NAME_MAX, 's'), "e"), 0);
    CHECK_INT(unset(a, "s", long_name(EVENT_NAME_MAX, 'e')), 0);
    CHECK_INT(unset(a, "s", "e"), 0);
    CHECK(a->events == NULL && rt.events == NULL);

    /* The subscriptions of one job. */
    for (unsigned i = 0; i < JOB_SUBSCRIPTIONS_MAX; i++) {
        snprintf(name, sizeof(name), "e%u", i);
        CHECK_INT(set(a, i % 2 == 0 ? "s" : "t", name, i), 0);
    }
    CHECK_INT(set(a, "s", "more", 1), ENOSPC);
    CHECK_INT(set(a, "u", "more", 1), ENOSPC);
    /* Another descriptor for one of them is not one more. */
    CHECK_INT(set(a, "s", "e0", 100), 0);
    CHECK_INT(unset(a, "t", "e1"), 0);
    CHECK_INT(set(a, "u", "more", 1), 0);
    CHECK_INT(set(a, "s", "more", 1), ENOSPC);
    /* Requests for streams in which the job has nothing. */
    for (unsigned i = 0; i < JOB_SUBSCRIPTIONS_MAX; i++) {
        snprintf(name, sizeof(name), "bare.%u", i);
        CHECK_INT(take(a, name, &takes[i]), 0);
    }
    CHECK_INT(take(a, "bare.more", &takes[JOB_SUBSCRIPTIONS_MAX]), ENOSPC);
    CHECK_INT(take(a, "s", &takes[JOB_SUBSCRIPTIONS_MAX]), 0);
    end(a);
    for (unsigned i = 0; i <= JOB_SUBSCRIPTIONS_MAX; i++) {
        CHECK(is_cancelled_taken(&takes[i]));
    }
    start(a);

    /* The subscriptions of one uid: root's jobs have the limit too. */
    for (unsigned j = 0; j < USER_SUBSCRIPTIONS_MAX / JOB_SUBSCRIPTIONS_MAX; j++) {
        snprintf(name, sizeof(name), "job.%u", j);
        jobs[j] = load(user, name, "");
        start(jobs[j]);
        for (unsigned i = 0; i < JOB_SUBSCRIPTIONS_MAX; i++) {
            snprintf(name, sizeof(name), "e%u", i);
            CHECK_INT(set(jobs[j], "s", name, i), 0);
        }
    }
    other = load(user, "over", "");
    start(other);
    CHECK_INT(set(other, "s", "e", 1), ENOSPC);
    CHECK(other->events == NULL);
    /* From a property list, the job is not loaded. */
    CHECK_INT(try_load(user, "listed", LAUNCH(STREAM("s", EVENT("e", "1"))), &jobs[16]), ENOSPC);
    CHECK_INT(set(jobs[0], "s", "e0", 100), 0);
    CHECK_INT(unset(jobs[3], "s", "e5"), 0);
    CHECK_INT(set(other, "s", "e", 1), 0);
    CHECK_INT(set(other, "s", "f", 1), ENOSPC);
    /* Another user has its own. */
    jobs[16] = load(second, "theirs", LAUNCH(STREAM("s", EVENT("e", "1"))));
    start(jobs[16]);
    CHECK_INT(set(jobs[16], "s", "f", 1), 0);
    CHECK_INT(set(a, "s", "more", 1), ENOSPC);
    CHECK_INT(unset(a, "s", "e0"), 0);
    CHECK_INT(set(a, "s", "more", 1), 0);
    /* A job that is unloaded gives back what it had. */
    unload(jobs[1]);
    jobs[1] = NULL;
    for (unsigned i = 0; i < JOB_SUBSCRIPTIONS_MAX; i++) {
        snprintf(name, sizeof(name), "f%u", i);
        CHECK_INT(set(other, "t", name, i), i < JOB_SUBSCRIPTIONS_MAX - 1 ? 0 : ENOSPC);
    }
    CHECK_INT(try_load(user, "listed", LAUNCH(STREAM("s", EVENT("e", "1"))), &jobs[1]), 0);
    CHECK_INT(try_load(user, "listed2", LAUNCH(STREAM("s", EVENT("e", "1"))), &jobs[17 - 1]),
              ENOSPC);
    close_world();
}

/* ---- no memory ---- */

/* What can be seen of the state without changing it. */
static long state_of(const struct service *const *jobs, size_t count)
{
    long state = rt.events != NULL;

    for (size_t i = 0; i < count; i++) {
        state = state * 4 + (jobs[i]->events != NULL) * 2 + events_wanted(&rt, jobs[i]);
    }
    return state;
}

static void test_no_memory(void)
{
    static struct told t;
    static struct taken k;
    const struct service *all[3];
    struct service *p;
    struct service *a;
    struct service *b;
    struct told *now;
    uint64_t token;
    long failed;
    long state;
    long live;

    open_world();
    p = load(&rt.system, "pub", "");
    a = load(&rt.system, "a", "");
    b = load(&rt.system, "b", "");
    all[0] = p;
    all[1] = a;
    all[2] = b;
    start(a);
    start(b);
    live = f.live;
    state = state_of(all, 3);
    CHECK(rt.events == NULL);

    /* A first entry: the engine, the job, the stream, the feed, the user and the entry. */
    failed = 0;
    for (long at = 1;; at++) {
        int error;

        f.fail_at = f.alloc_calls + at;
        error = set(a, "s.one", "e", 1);
        f.fail_at = 0;
        if (error == 0) {
            break;
        }
        failed++;
        CHECK_INT(error, ENOMEM);
        CHECK_INT(f.live, live);
        CHECK_INT(state_of(all, 3), state);
    }
    CHECK_INT(failed, 6);
    CHECK_INT(unset(a, "s.one", "e"), 0);
    CHECK_INT(f.live, live);
    CHECK_INT(state_of(all, 3), state);

    /* A first request for an event: the same but for the last two. */
    failed = 0;
    for (long at = 1;; at++) {
        int error;

        f.fail_at = f.alloc_calls + at;
        error = take(a, "s.one", &k);
        f.fail_at = 0;
        if (error == 0) {
            break;
        }
        failed++;
        CHECK_INT(error, ENOMEM);
        CHECK_INT(k.calls, 0);
        CHECK_INT(f.live, live);
        CHECK_INT(state_of(all, 3), state);
    }
    CHECK_INT(failed, 4);
    end(a);
    CHECK(is_cancelled_taken(&k));
    CHECK_INT(f.live, live);
    start(a);

    /* Loading: all of it or nothing, whatever is there already. */
    for (int with = 0; with < 2; with++) {
        const char *text = job_text("pub", "<key>PublishesEvents</key><array><string>s.one</string>"
                                           "<string>s.two</string></array>" LAUNCH(
                                               STREAM("s.one", EVENT("e1", "1") EVENT("e2", "2"))
                                                   STREAM("s.three", EVENT("e3", "3"))));
        struct plist *plist = plist_parse(&rt.mem, (const unsigned char *)text, strlen(text), NULL);

        if (with == 1) {
            CHECK_INT(set(b, "s.one", "x", 5), 0);
            CHECK_INT(set(b, "s.four", "x", 5), 0);
        }
        CHECK_INT(events_parse(&f.p, &rt.log, DOMAIN_SYSTEM, plist, &p->def), 0);
        plist_free(&rt.mem, plist);
        live = f.live;
        state = state_of(all, 3);
        failed = 0;
        for (long at = 1;; at++) {
            int error;

            f.fail_at = f.alloc_calls + at;
            error = events_service_loaded(&rt, p);
            f.fail_at = 0;
            if (error == 0) {
                break;
            }
            failed++;
            CHECK_INT(error, ENOMEM);
            CHECK_INT(f.live, live);
            CHECK_INT(state_of(all, 3), state);
        }
        /* With nothing there: the engine, the job, the user, 3 streams, 2 feeds, 3 entries. */
        /* With a stream and the rest there: no engine, no user, and a stream less. */
        CHECK_INT(failed, with == 0 ? 11 : 8);
        CHECK_INT(events_service_loaded(&rt, p), 0);
        start(p);
        now = ask(p, "s.one");
        CHECK_INT(now->count, with == 0 ? 2 : 3);
        CHECK(now->barrier);
        if (with == 0) {
            end(p);
            events_service_gone(&rt, p);
            events_definition_free(&rt.mem, &p->def);
            CHECK(rt.events == NULL);
        }
    }
    /* Its own entries are told after that of b, which was there first. */
    token = now->changes[0].token;
    CHECK(is_add(&now->changes[0], PLAIN_UINT, 5, 0));

    /* Another descriptor for an entry: the old one stays until the new one is there. */
    live = f.live;
    CHECK_INT(next(p, "s.one", &t), 0);
    f.fail_at = f.alloc_calls + 1;
    CHECK_INT(set(b, "s.one", "x", 6), ENOMEM);
    f.fail_at = 0;
    CHECK_INT(t.calls, 0);
    CHECK_INT(f.live, live);
    /* A second entry where all else is there. */
    f.fail_at = f.alloc_calls + 1;
    CHECK_INT(set(b, "s.one", "y", 6), ENOMEM);
    f.fail_at = 0;
    CHECK_INT(t.calls, 0);
    CHECK_INT(f.live, live);

    /* An event: the queue is as it was, and the publisher hears ENOMEM. */
    CHECK_INT(fire(p, "s.one", token, 1), 0);
    live = f.live;
    state = state_of(all, 3);
    f.fail_at = f.alloc_calls + 1;
    CHECK_INT(fire(p, "s.one", token, 2), ENOMEM);
    f.fail_at = 0;
    CHECK_INT(f.live, live);
    CHECK_INT(state_of(all, 3), state);
    /* However many: none of them counts for what the user may have waiting. */
    for (long i = 0; i < USER_EVENT_BYTES_MAX / 16 && failures == 0; i++) {
        f.fail_at = f.alloc_calls + 1;
        CHECK_INT(fire(p, "s.one", token, 2), ENOMEM);
    }
    f.fail_at = 0;
    CHECK_INT(fire(p, "s.one", token, 3), 0);
    CHECK_INT(take(b, "s.one", &k), 0);
    CHECK(is_event(&k, "x", 1));
    CHECK_INT(take(b, "s.one", &k), 0);
    CHECK(is_event(&k, "x", 3));
    CHECK_INT(take(b, "s.one", &k), 0);
    CHECK_INT(k.calls, 0);
    /* With a request that waits, too. */
    f.fail_at = f.alloc_calls + 1;
    CHECK_INT(fire(p, "s.one", token, 4), ENOMEM);
    f.fail_at = 0;
    CHECK_INT(k.calls, 0);
    CHECK(!events_wanted(&rt, b));

    /* What never needs memory: the end of a process and of a job. */
    CHECK_INT(fire(p, "s.one", token, 5), 0);
    CHECK_INT(set(b, "s.two", "z", 7), 0);
    CHECK_INT(t.calls, 0);
    live = f.alloc_calls;
    f.fail_at = f.alloc_calls + 1;
    f.fail_sticky = true;
    events_service_gone(&rt, b);
    f.fail_at = 0;
    f.fail_sticky = false;
    CHECK_INT(f.alloc_calls, live);
    CHECK(t.calls == 1 && t.error == 0 && t.count == 1);
    CHECK(!t.changes[0].add && t.changes[0].token == token);
    CHECK(b->events == NULL);
    CHECK_INT(fire(p, "s.one", token, 6), ESRCH);
    unload(b);
    unload(a);
    unload(p);
    CHECK(rt.events == NULL);
    close_world();
}

/* ---- the work of one call ---- */

static void test_bounded(void)
{
    static struct told t;
    struct service *p;
    struct service *a;
    struct service *b;
    uint64_t tokens[PUBLISHER_STREAMS_MAX];
    char stream[16];
    long before;
    long all;

    open_world();
    p = load(&rt.system, "pub", published_keys(PUBLISHER_STREAMS_MAX));
    a = load(&rt.system, "a", launch_keys(PUBLISHER_STREAMS_MAX, 1, "s.", "e"));
    b = load(&rt.system, "b", "");
    start(p);
    start(b);
    all = f.live;
    for (unsigned s = 0; s < PUBLISHER_STREAMS_MAX; s++) {
        snprintf(stream, sizeof(stream), "s.%u", s);
        tokens[s] = ask(p, stream)->changes[0].token;
        for (unsigned i = 0; i < EVENT_QUEUE_MAX; i++) {
            CHECK_INT(fire(p, stream, tokens[s], i), 0);
        }
    }
    CHECK_INT(f.live - all, PUBLISHER_STREAMS_MAX * EVENT_QUEUE_MAX);
    CHECK_INT(next(p, "s.0", &t), 0);
    /* The job goes with 512 events: one call frees a few of them, and so does each later one. */
    before = f.live;
    events_service_gone(&rt, a);
    CHECK(t.calls == 1 && t.count == 1 && !t.changes[0].add);
    CHECK(before - f.live >= (long)EVENT_CHANGES_MAX);
    CHECK(before - f.live <= (long)EVENT_CHANGES_MAX + 2 * PUBLISHER_STREAMS_MAX + 4);
    CHECK(rt.events != NULL);
    for (unsigned i = 1; i < PUBLISHER_STREAMS_MAX; i++) {
        before = f.live;
        tell_changed(b);
        CHECK_INT(before - f.live, EVENT_CHANGES_MAX);
    }
    before = f.live;
    tell_changed(b);
    CHECK_INT(before - f.live, 0);
    CHECK_INT(fire(p, "s.1", tokens[1], 1), ESRCH);
    /* Removals that the publisher did not ask for go the same way when it ends. */
    /* With the one of the answer that no request named. */
    before = f.live;
    end(p);
    CHECK_INT(before - f.live, PUBLISHER_STREAMS_MAX);
    unload(a);
    unload(b);
    unload(p);
    CHECK(rt.events == NULL);
    close_world();

    /* events_free frees all of it, also what no later call came for. */
    open_world();
    p = load(&rt.system, "pub", published_keys(PUBLISHER_STREAMS_MAX));
    a = load(&rt.system, "a", launch_keys(PUBLISHER_STREAMS_MAX, 1, "s.", "e"));
    start(p);
    all = f.live;
    for (unsigned s = 0; s < PUBLISHER_STREAMS_MAX; s++) {
        snprintf(stream, sizeof(stream), "s.%u", s);
        tokens[s] = ask(p, stream)->changes[0].token;
        for (unsigned i = 0; i < EVENT_QUEUE_MAX; i++) {
            CHECK_INT(fire(p, stream, tokens[s], i), 0);
        }
    }
    CHECK_INT(limit(p, "s.0", 1), 0);
    CHECK_INT(next(p, "s.0", &t), 0);
    events_free(&rt);
    /* With the removal, or without an answer: whichever job went first. */
    CHECK_INT(t.calls, 1);
    CHECK(rt.events == NULL && a->events == NULL && p->events == NULL);
    CHECK(f.live < all);
    close_world();
}

/* ---- a model that says what every call answers ---- */

#define JOBS 6
#define STREAMS 5
#define NAMES 3
#define NO_JOB (-1)
#define GONE_MAX 256
#define HISTORY 32
/* launchd counts tokens from 1, so that none gets this far. */
#define NO_TOKEN (UINT64_MAX / 2)

struct model_event {
    int name;
    enum plain_kind kind;
    uint64_t n;
    unsigned runs;
    bool late;
    uint64_t id; /* once it was handed out */
    bool orphan; /* its entry went while the process had it */
};

struct model_entry {
    bool alive;
    bool told; /* to the publisher's process of now; then the token is known */
    uint64_t token;
    unsigned long order;
    enum plain_kind kind;
    uint64_t n;
};

struct model_feed {
    struct model_entry entries[NAMES];
    struct model_event events[EVENT_QUEUE_MAX];
    size_t count;
    bool handed;
    uint64_t last_id; /* of the newest event that was handed out */
    struct taken *waiter;
};

struct model_stream {
    uint64_t gone[GONE_MAX];
    size_t ngone;
    bool barrier;
    struct told *waiter;
    uint64_t limit;
    /* The last answer to the publisher's process of now, until it names the serial. */
    uint64_t serial;
    bool unacked;
    struct told last;
    uint64_t held[EVENT_CHANGES_MAX]; /* tokens of that answer which are gone since */
    size_t nheld;
};

struct model_job {
    struct service *svc; /* NULL: not loaded */
    uint32_t bound;      /* the version its process asked with, or 0 */
    struct model_feed feeds[STREAMS];
};

static struct model {
    struct model_job jobs[JOBS];
    struct model_stream streams[STREAMS];
    struct domain *user;
    unsigned long order;
    uint64_t *tokens; /* by order, when known */
    size_t ntokens;
    uint64_t history[HISTORY]; /* tokens that are gone */
    size_t nhistory;
    uint64_t counter;
    unsigned long drops;
    unsigned long delivered;
    unsigned long handed_again;
    unsigned long told_changes;
    unsigned long told_again;
    bool failing; /* some calls meet an allocation that fails */
    unsigned long refused;
    unsigned long survived;
    uint32_t seed;
    /* The choices come from here instead, until it ends; then each is 0. */
    const unsigned char *input;
    size_t input_left;
} m;

static char model_stream_names[STREAMS][EVENT_STREAM_NAME_MAX + 1] = {
    "com.example.one", "com.example.two", "com.example.three", "\1\376\177 odd\377", ""};
static char model_names[NAMES][EVENT_NAME_MAX + 1] = {"n0", "\2\n\377 an event\177", ""};
static const int model_publisher[STREAMS] = {0, 0, 1, NO_JOB, NO_JOB};
static const bool model_user[JOBS] = {false, false, false, false, true, true};
static const char *const model_keys[JOBS] = {
    "<key>PublishesEvents</key><array><string>com.example.one</string>"
    "<string>com.example.two</string></array>",
    PUBLISHES("com.example.three") LAUNCH(STREAM("com.example.one", EVENT("n0", "1000"))),
    LAUNCH(STREAM("com.example.one", EVENT("n0", "2000"))
               STREAM("com.example.three", EVENT("n0", "2001"))),
    "",
    LAUNCH(STREAM("com.example.two", EVENT("n0", "4000"))),
    "",
};
/* What each property list subscribes to: the stream, and the number in the descriptor. */
static const struct {
    int job;
    int stream;
    uint64_t n;
} model_listed[] = {{1, 0, 1000}, {2, 0, 2000}, {2, 2, 2001}, {4, 1, 4000}};

static uint32_t any(uint32_t below)
{
    uint32_t value_of = 0;

    if (m.input == NULL) {
        return next_random(&m.seed) % below;
    }
    for (uint32_t most = below - 1; most != 0 && m.input_left != 0; most >>= 8) {
        value_of = value_of << 8 | *m.input++;
        m.input_left--;
    }
    return value_of % below;
}

/* One of the next allocations of launchd fails, perhaps. */
static void may_fail(uint32_t among)
{
    f.failed_allocs = 0;
    f.fail_at = m.failing && any(4) == 0 ? f.alloc_calls + 1 + (long)any(among) : 0;
}

/*
 * Whether the call was refused for it: then launchd has as much as before. It is not when the
 * table of a map could not grow, as that one goes on with the table it has.
 */
static bool has_failed(int error, int want, long live)
{
    bool failed = f.failed_allocs != 0;

    f.fail_at = 0;
    f.failed_allocs = 0;
    if (error != ENOMEM) {
        m.survived += failed;
        return false;
    }
    CHECK(failed);
    /* It looks at all that it was given before it takes memory for it. */
    CHECK_INT(want, 0);
    CHECK_INT(f.live, live);
    m.refused++;
    return true;
}

static bool model_running(int j)
{
    return m.jobs[j].svc != NULL && m.jobs[j].svc->pid > 0;
}

static bool feed_exists(const struct model_feed *feed)
{
    for (int n = 0; n < NAMES; n++) {
        if (feed->entries[n].alive) {
            return true;
        }
    }
    return feed->count != 0 || feed->waiter != NULL;
}

/* Whether launchd keeps anything for the job. */
static bool model_exists(int j)
{
    if (m.jobs[j].svc == NULL) {
        return false;
    }
    if (model_keys[j][0] != '\0') {
        return true;
    }
    for (int s = 0; s < STREAMS; s++) {
        if (feed_exists(&m.jobs[j].feeds[s])) {
            return true;
        }
    }
    return false;
}

static size_t model_waiting(int j)
{
    size_t count = 0;

    for (int s = 0; s < STREAMS; s++) {
        count += m.jobs[j].feeds[s].count;
    }
    return count;
}

static void forget_token(uint64_t token)
{
    m.history[m.nhistory++ % HISTORY] = token;
}

static void model_pop_at(struct model_feed *feed, size_t at)
{
    memmove(&feed->events[at], &feed->events[at + 1],
            (feed->count - at - 1) * sizeof(feed->events[0]));
    feed->count--;
}

/*
 * The entry is no more: a removal for the publisher that was told of it, once the publisher
 * has taken in the answer that told it. The events that wait for the entry go with it; the
 * one that the process has stays until the process says it is handled, or ends.
 */
static void model_remove(int j, int s, int n)
{
    struct model_stream *stream = &m.streams[s];
    struct model_feed *feed = &m.jobs[j].feeds[s];
    struct model_entry *entry = &feed->entries[n];
    bool held = false;

    if (entry->told) {
        for (size_t i = 0; stream->unacked && i < stream->last.count; i++) {
            held = held ||
                   (stream->last.changes[i].add && stream->last.changes[i].token == entry->token);
        }
        if (held) {
            stream->held[stream->nheld++] = entry->token;
        }
        else {
            if (stream->ngone == GONE_MAX) {
                abort();
            }
            stream->gone[stream->ngone++] = entry->token;
        }
        forget_token(entry->token);
    }
    for (size_t i = feed->count; i-- > 0;) {
        if (feed->events[i].name != n || feed->events[i].orphan) {
            continue;
        }
        if (i == 0 && feed->handed) {
            feed->events[i].orphan = true;
        }
        else {
            model_pop_at(feed, i);
        }
    }
    memset(entry, 0, sizeof(*entry));
}

static void model_add(int j, int s, int n, enum plain_kind kind, uint64_t value_n)
{
    struct model_entry *entry = &m.jobs[j].feeds[s].entries[n];

    entry->alive = true;
    entry->told = false;
    entry->token = 0;
    entry->order = m.order++;
    entry->kind = kind;
    entry->n = value_n;
}

static void expect_cancelled_taken(struct taken **waiter)
{
    if (*waiter != NULL) {
        CHECK(is_cancelled_taken(*waiter));
        free(*waiter);
        *waiter = NULL;
    }
}

static void expect_cancelled_told(struct told **waiter)
{
    if (*waiter != NULL) {
        CHECK(is_cancelled_told(*waiter));
        free(*waiter);
        *waiter = NULL;
    }
}

/* A token that is told for the first time: later than all before it, earlier than all after. */
static void learn_token(struct model_entry *entry, uint64_t token)
{
    CHECK(token != 0);
    if (entry->order >= m.ntokens) {
        abort();
    }
    for (unsigned long i = entry->order; i-- > 0;) {
        if (m.tokens[i] != 0) {
            CHECK(m.tokens[i] < token);
            break;
        }
    }
    for (unsigned long i = entry->order + 1; i < m.order; i++) {
        if (m.tokens[i] != 0) {
            CHECK(m.tokens[i] > token);
            break;
        }
    }
    CHECK(m.tokens[entry->order] == 0 || m.tokens[entry->order] == token);
    m.tokens[entry->order] = token;
    entry->token = token;
    entry->told = true;
}

/* The request of the publisher that waits is answered when there is something to tell. */
static void model_tell(int s)
{
    struct model_stream *stream = &m.streams[s];
    struct model_entry *fresh[JOBS * NAMES];
    uid_t uids[JOBS * NAMES];
    struct told *t = stream->waiter;
    size_t nfresh = 0;
    size_t count = 0;

    if (t == NULL) {
        return;
    }
    if (stream->unacked) {
        /* The same answer again, whatever has happened since. */
        CHECK_INT(t->calls, 1);
        CHECK_INT(t->error, 0);
        CHECK_INT(t->serial, stream->serial);
        CHECK_INT(t->count, stream->last.count);
        CHECK_INT(t->barrier, stream->last.barrier);
        CHECK(memcmp(t->changes, stream->last.changes, sizeof(t->changes)) == 0);
        m.told_again++;
        free(t);
        stream->waiter = NULL;
        return;
    }
    for (int j = 0; j < JOBS; j++) {
        for (int n = 0; n < NAMES; n++) {
            struct model_entry *entry = &m.jobs[j].feeds[s].entries[n];
            size_t at = nfresh;

            if (m.jobs[j].svc == NULL || !entry->alive || entry->told) {
                continue;
            }
            /* In the order in which they came. */
            while (at > 0 && fresh[at - 1]->order > entry->order) {
                fresh[at] = fresh[at - 1];
                uids[at] = uids[at - 1];
                at--;
            }
            fresh[at] = entry;
            uids[at] = model_user[j] ? USER : 0;
            nfresh++;
        }
    }
    if (stream->ngone == 0 && nfresh == 0 && stream->barrier) {
        return;
    }
    if (stream->ngone + nfresh > EVENT_CHANGES_MAX) {
        abort();
    }
    CHECK_INT(t->calls, 1);
    CHECK_INT(t->error, 0);
    CHECK_INT(t->count, stream->ngone + nfresh);
    CHECK_INT(t->barrier, !stream->barrier);
    if (t->count == stream->ngone + nfresh) {
        /* The removals first, each once, in any order. */
        for (size_t i = 0; i < stream->ngone; i++, count++) {
            size_t at = 0;

            while (at < stream->ngone && stream->gone[at] != t->changes[count].token) {
                at++;
            }
            CHECK(!t->changes[count].add && at < stream->ngone);
            if (at < stream->ngone) {
                stream->gone[at] = 0;
            }
        }
        for (size_t i = 0; i < nfresh; i++, count++) {
            CHECK(is_add(&t->changes[count], fresh[i]->kind, fresh[i]->n, uids[i]));
            learn_token(fresh[i], t->changes[count].token);
        }
    }
    m.told_changes += t->count;
    stream->ngone = 0;
    stream->barrier = true;
    CHECK_INT(t->serial, stream->serial + 1);
    stream->serial++;
    stream->unacked = true;
    stream->last = *t;
    free(t);
    stream->waiter = NULL;
}

/* The request of the subscriber that waits is answered when an event does. */
static void model_hand(int j, int s)
{
    struct model_feed *feed = &m.jobs[j].feeds[s];
    struct taken *t = feed->waiter;
    unsigned char want[EVENT_VALUE_MAX + 1];
    size_t length;

    if (t == NULL || feed->count == 0 || feed->handed) {
        return;
    }
    length = plain(feed->events[0].kind, feed->events[0].n, want);
    CHECK_INT(t->calls, 1);
    CHECK_INT(t->error, 0);
    CHECK(strcmp(t->name, model_names[feed->events[0].name]) == 0);
    CHECK_INT(t->length, length);
    CHECK(t->length == length && memcmp(t->bytes, want, length) == 0);
    /* An event has one id, and no two have the same. */
    CHECK(t->id != 0);
    if (feed->events[0].id == 0) {
        CHECK(t->id > feed->last_id);
        feed->events[0].id = t->id;
        feed->last_id = t->id;
    }
    else {
        CHECK_INT(t->id, feed->events[0].id);
        m.handed_again++;
    }
    m.delivered++;
    feed->handed = true;
    free(t);
    feed->waiter = NULL;
}

static void model_pop(struct model_feed *feed)
{
    model_pop_at(feed, 0);
    feed->handed = false;
}

/* After each call: all that had to be answered was, and nothing else. */
static void model_settle(unsigned long drops_before)
{
    for (int s = 0; s < STREAMS; s++) {
        model_tell(s);
        CHECK(m.streams[s].waiter == NULL || m.streams[s].waiter->calls == 0);
    }
    for (int j = 0; j < JOBS; j++) {
        struct model_job *job = &m.jobs[j];

        for (int s = 0; s < STREAMS; s++) {
            model_hand(j, s);
            CHECK(job->feeds[s].waiter == NULL || job->feeds[s].waiter->calls == 0);
        }
        if (job->svc != NULL) {
            CHECK_INT(job->svc->events != NULL, model_exists(j));
            CHECK_INT(events_wanted(&rt, job->svc), model_waiting(j) != 0);
        }
    }
    /* One line for each event that is dropped. */
    CHECK_INT(fake_log_count_with(&f, DROPPED), m.drops - drops_before);
}

static void model_begin(void)
{
    f.nlogs = 0;
    f.nkills = 0;
    f.now_ms += SECOND;
}

static void model_process_ended(int j)
{
    struct model_job *job = &m.jobs[j];

    for (int s = 0; s < STREAMS; s++) {
        struct model_feed *feed = &job->feeds[s];

        if (model_publisher[s] == j) {
            struct model_stream *stream = &m.streams[s];

            expect_cancelled_told(&stream->waiter);
            stream->ngone = 0;
            stream->barrier = false;
            stream->serial = 0;
            stream->unacked = false;
            stream->nheld = 0;
            /* What it set for its stream goes with it. */
            stream->limit = EVENT_QUEUE_MAX;
            for (int k = 0; k < JOBS; k++) {
                for (int n = 0; n < NAMES; n++) {
                    m.jobs[k].feeds[s].entries[n].told = false;
                }
            }
        }
        expect_cancelled_taken(&feed->waiter);
        if (feed->count != 0 && feed->events[0].orphan) {
            /* Nobody waits for it any more. */
            model_pop(feed);
        }
        if (feed->count != 0) {
            bool counts = feed->handed || !feed->events[0].late;

            feed->handed = false;
            feed->events[0].late = false;
            if (counts && ++feed->events[0].runs >= EVENT_DELIVERIES_MAX) {
                model_pop(feed);
                m.drops++;
            }
        }
    }
    job->bound = 0;
}

static void op_load(int j)
{
    unsigned long drops = m.drops;
    char label[16];

    if (m.jobs[j].svc != NULL) {
        return;
    }
    model_begin();
    snprintf(label, sizeof(label), "job%d", j);
    may_fail(64);
    if (try_load(model_user[j] ? m.user : &rt.system, label, model_keys[j], &m.jobs[j].svc) != 0) {
        CHECK(m.failing);
        m.refused++;
        model_settle(drops);
        return;
    }
    for (size_t i = 0; i < sizeof(model_listed) / sizeof(model_listed[0]); i++) {
        if (model_listed[i].job == j) {
            model_add(j, model_listed[i].stream, 0, PLAIN_INT, model_listed[i].n);
        }
    }
    model_settle(drops);
}

static void op_start(int j)
{
    unsigned long drops = m.drops;

    if (m.jobs[j].svc == NULL || model_running(j)) {
        return;
    }
    model_begin();
    start(m.jobs[j].svc);
    model_settle(drops);
}

static void op_crash(int j)
{
    unsigned long drops = m.drops;

    if (!model_running(j)) {
        return;
    }
    model_begin();
    end(m.jobs[j].svc);
    model_process_ended(j);
    model_settle(drops);
}

static void op_unload(int j)
{
    struct model_job *job = &m.jobs[j];
    unsigned long drops;

    if (job->svc == NULL) {
        return;
    }
    op_crash(j);
    drops = m.drops;
    model_begin();
    unload(job->svc);
    job->svc = NULL;
    for (int s = 0; s < STREAMS; s++) {
        struct model_feed *feed = &job->feeds[s];

        if (model_publisher[s] == j) {
            m.streams[s].limit = EVENT_QUEUE_MAX;
        }
        for (int n = 0; n < NAMES; n++) {
            if (feed->entries[n].alive) {
                model_remove(j, s, n);
            }
        }
        feed->count = 0;
        feed->handed = false;
    }
    model_settle(drops);
}

enum who {
    WHO_ITSELF,
    WHO_VERSION, /* the same pid, another version */
    WHO_OTHER,   /* a process that is no job */
    WHO_NOBODY,
};

/* Who asks for the job, and whether launchd takes it for the job's main process. */
static bool model_caller(int j, enum who who, struct events_caller *caller)
{
    struct model_job *job = &m.jobs[j];
    bool known;

    caller->uid = model_user[j] ? USER : 0;
    caller->pid_version = who == WHO_VERSION ? 2 : 1;
    caller->pid = who == WHO_OTHER    ? 77777
                  : who == WHO_NOBODY ? 0
                  : model_running(j)  ? job->svc->pid
                                      : 88888;
    known = model_running(j) && who != WHO_OTHER && who != WHO_NOBODY;
    /* Also of a job that launchd keeps nothing else for. */
    if (known) {
        if (job->bound != 0 && job->bound != caller->pid_version) {
            return false;
        }
        job->bound = caller->pid_version;
    }
    return known;
}

enum name_kind {
    NAME_GOOD,
    NAME_EMPTY,
    NAME_LONG,
    NAME_ACTIVITY,
};

static const char *stream_arg(int s, enum name_kind kind)
{
    return kind == NAME_EMPTY      ? ""
           : kind == NAME_LONG     ? long_name(EVENT_STREAM_NAME_MAX + 1, 'z')
           : kind == NAME_ACTIVITY ? "com.apple.xpc.activity"
                                   : model_stream_names[s];
}

static int stream_error(enum name_kind kind)
{
    return kind == NAME_GOOD ? 0 : kind == NAME_LONG ? ENOSPC : EINVAL;
}

static void op_set(int j, enum who who, int s, enum name_kind stream_kind, int n,
                   enum name_kind name_kind, enum plain_kind kind)
{
    struct model_entry *entry = &m.jobs[j].feeds[s].entries[n];
    unsigned long drops = m.drops;
    uint64_t number = ++m.counter;
    struct events_caller caller;
    const char *name = name_kind == NAME_EMPTY  ? ""
                       : name_kind == NAME_LONG ? long_name(EVENT_NAME_MAX + 1, 'y')
                                                : model_names[n];
    size_t length = plain(kind, number, value);
    long live;
    int error;
    int want;

    model_begin();
    if (!model_caller(j, who, &caller)) {
        want = EPERM;
    }
    else if (stream_error(stream_kind) != 0) {
        want = stream_error(stream_kind);
    }
    else if (name_kind != NAME_GOOD) {
        want = name_kind == NAME_LONG ? ENOSPC : EINVAL;
    }
    else if (plain_error(kind) != 0) {
        want = plain_error(kind);
    }
    else if (kind == PLAIN_NONE) {
        /* One that is not there is gone as well. */
        want = 0;
    }
    else {
        want = 0;
    }
    live = f.live;
    may_fail(6);
    error = events_set(&rt, &caller, stream_arg(s, stream_kind), name,
                       kind == PLAIN_NONE ? NULL : value, length);
    if (!has_failed(error, want, live)) {
        CHECK_INT(error, want);
        if (want == 0 && entry->alive) {
            model_remove(j, s, n);
        }
        if (want == 0 && kind != PLAIN_NONE) {
            model_add(j, s, n, kind, number);
        }
    }
    model_settle(drops);
}

/* What a request says of the answer before it. */
enum says {
    SAYS_RIGHT,   /* what the process has taken in */
    SAYS_NOTHING, /* as after an answer that was lost */
    SAYS_OTHER,   /* a number that is not it */
};

static void op_take(int j, enum who who, int s, enum name_kind stream_kind, enum says says)
{
    struct model_feed *feed = &m.jobs[j].feeds[s];
    unsigned long drops = m.drops;
    struct events_caller caller;
    struct taken *t = calloc(1, sizeof(*t));
    uint64_t first = feed->count != 0 ? feed->events[0].id : 0;
    /* The one it has, or the one it had last when the answer after that was lost. */
    uint64_t handled = says == SAYS_NOTHING ? 0
                       : says == SAYS_OTHER ? first + 1 + any(3)
                       : feed->handed       ? first
                                            : feed->last_id;
    bool refused;
    long live;
    int error;
    int want;

    if (t == NULL) {
        abort();
    }
    model_begin();
    want = !model_caller(j, who, &caller) ? EPERM : stream_error(stream_kind);
    live = f.live;
    may_fail(4);
    error = take_handled(caller, stream_arg(s, stream_kind), handled, t);
    refused = has_failed(error, want, live);
    CHECK(refused || error == want);
    if (refused || want != 0) {
        CHECK_INT(t->calls, 0);
        free(t);
    }
    else {
        expect_cancelled_taken(&feed->waiter);
        if (feed->handed && handled != 0 && handled == first) {
            model_pop(feed);
        }
        else {
            /* Nothing is dropped, and the first one is the answer again. */
            feed->handed = false;
        }
        feed->waiter = t;
    }
    model_settle(drops);
}

static bool model_publishes(int j, int s, enum name_kind stream_kind)
{
    return stream_kind == NAME_GOOD && model_publisher[s] == j;
}

static void op_next(int j, enum who who, int s, enum name_kind stream_kind, enum says says)
{
    struct model_stream *stream = &m.streams[s];
    unsigned long drops = m.drops;
    struct events_caller caller;
    struct told *t = calloc(1, sizeof(*t));
    uint64_t after = says == SAYS_NOTHING ? 0
                     : says == SAYS_OTHER ? stream->serial + 1 + any(3)
                                          : stream->serial;
    int want;

    if (t == NULL) {
        abort();
    }
    model_begin();
    want = model_caller(j, who, &caller) && model_publishes(j, s, stream_kind) ? 0 : EPERM;
    CHECK_INT(next_after(caller, stream_arg(s, stream_kind), after, t), want);
    if (want != 0) {
        CHECK_INT(t->calls, 0);
        free(t);
    }
    else {
        expect_cancelled_told(&stream->waiter);
        if (stream->unacked && after == stream->serial) {
            /* It has the last answer: what went since is a removal now. */
            stream->unacked = false;
            for (size_t i = 0; i < stream->nheld; i++) {
                if (stream->ngone == GONE_MAX) {
                    abort();
                }
                stream->gone[stream->ngone++] = stream->held[i];
            }
            stream->nheld = 0;
        }
        stream->waiter = t;
    }
    model_settle(drops);
}

static void op_limit(int j, enum who who, int s, enum name_kind stream_kind, uint64_t queued)
{
    unsigned long drops = m.drops;
    struct events_caller caller;
    int want;

    model_begin();
    want = !(model_caller(j, who, &caller) && model_publishes(j, s, stream_kind)) ? EPERM
           : queued == 0                                                          ? EINVAL
                                                                                  : 0;
    CHECK_INT(events_limit(&rt, &caller, stream_arg(s, stream_kind), queued), want);
    if (want == 0) {
        m.streams[s].limit = queued < EVENT_QUEUE_MAX ? queued : EVENT_QUEUE_MAX;
    }
    model_settle(drops);
}

/* The entry of the stream that the publisher knows by this token. */
static struct model_feed *feed_of_token(int s, uint64_t token, int *name)
{
    for (int j = 0; j < JOBS; j++) {
        for (int n = 0; n < NAMES; n++) {
            const struct model_entry *entry = &m.jobs[j].feeds[s].entries[n];

            /* One that was told to a process before this one has its token still. */
            if (m.jobs[j].svc != NULL && entry->alive && token != 0 &&
                m.tokens[entry->order] == token) {
                *name = n;
                return &m.jobs[j].feeds[s];
            }
        }
    }
    return NULL;
}

static void op_fire(int j, enum who who, int s, enum name_kind stream_kind, uint64_t token,
                    enum plain_kind kind)
{
    unsigned long drops = m.drops;
    uint64_t number = ++m.counter;
    struct events_caller caller;
    size_t length = plain(kind, number, value);
    struct model_feed *feed = NULL;
    int name = 0;
    long live;
    int error;
    int want;

    model_begin();
    if (!(model_caller(j, who, &caller) && model_publishes(j, s, stream_kind))) {
        want = EPERM;
    }
    else if (plain_error(kind) != 0) {
        want = plain_error(kind);
    }
    else if ((feed = feed_of_token(s, token, &name)) == NULL) {
        want = ESRCH;
    }
    else if (feed->count >= m.streams[s].limit) {
        want = ENOBUFS;
    }
    else {
        want = 0;
    }
    live = f.live;
    may_fail(1);
    error = events_fire(&rt, &caller, stream_arg(s, stream_kind), token,
                        kind == PLAIN_NONE ? NULL : value, length);
    if (has_failed(error, want, live)) {
        model_settle(drops);
        return;
    }
    CHECK_INT(error, want);
    if (want == 0) {
        struct model_event *event = &feed->events[feed->count++];

        event->name = name;
        event->kind = kind;
        event->n = number;
        event->runs = 0;
        event->late = false;
        event->id = 0;
        event->orphan = false;
        for (int k = 0; k < JOBS; k++) {
            if (feed == &m.jobs[k].feeds[s]) {
                event->late = model_running(k);
            }
        }
    }
    model_settle(drops);
}

/* A token for the stream: one that lives there, mostly. */
static uint64_t any_token(int s)
{
    uint64_t found[JOBS * NAMES * STREAMS];
    size_t count = 0;
    int from = any(8) == 0 ? (int)any(STREAMS) : s;

    switch (any(12)) {
    case 0:
        return 0;
    case 1:
        return UINT64_MAX - any(3);
    case 2:
        return m.nhistory != 0
                   ? m.history[any(HISTORY) % (m.nhistory < HISTORY ? m.nhistory : HISTORY)]
                   : NO_TOKEN;
    default:
        break;
    }
    for (int j = 0; j < JOBS; j++) {
        for (int n = 0; n < NAMES; n++) {
            const struct model_entry *entry = &m.jobs[j].feeds[from].entries[n];

            if (m.jobs[j].svc != NULL && entry->alive && m.tokens[entry->order] != 0) {
                found[count++] = m.tokens[entry->order];
            }
        }
    }
    return count != 0 ? found[any((uint32_t)count)] : NO_TOKEN;
}

static void model_open(uint32_t seed, unsigned long orders)
{
    memset(&m, 0, sizeof(m));
    m.seed = seed;
    m.ntokens = orders;
    m.tokens = calloc(orders, sizeof(*m.tokens));
    if (m.tokens == NULL) {
        abort();
    }
    for (int s = 0; s < STREAMS; s++) {
        m.streams[s].limit = EVENT_QUEUE_MAX;
    }
    /* The longest names that there may be. */
    memset(model_stream_names[STREAMS - 1], 'z', EVENT_STREAM_NAME_MAX);
    memset(model_names[NAMES - 1], 'y', EVENT_NAME_MAX);
    open_world();
    m.user = user_domain(USER);
}

static void model_close(void)
{
    for (int j = 0; j < JOBS; j++) {
        op_unload(j);
    }
    CHECK(rt.events == NULL);
    free(m.tokens);
    close_world();
}

/* ---- the cycle, many times ---- */

static void cycle(bool user)
{
    const int p = 0;
    const int a = user ? 4 : 2;
    const int s = user ? 1 : 0;
    int fired = 1 + (int)any(4);

    op_load(p);
    op_load(a);
    op_start(p);
    op_next(p, WHO_ITSELF, s, NAME_GOOD, SAYS_RIGHT);
    op_start(a);
    op_set(a, WHO_ITSELF, s, NAME_GOOD, 1 + (int)any(2), NAME_GOOD,
           any(6) == 0 ? PLAIN_FULL : PLAIN_UINT);
    op_next(p, WHO_ITSELF, s, NAME_GOOD, SAYS_RIGHT);
    for (int i = 0; i < fired; i++) {
        op_fire(p, WHO_ITSELF, s, NAME_GOOD, any_token(s), any(8) == 0 ? PLAIN_NONE : PLAIN_UINT);
    }
    op_take(a, WHO_ITSELF, s, NAME_GOOD, SAYS_RIGHT);
    if (any(2) == 0) {
        op_take(a, WHO_ITSELF, s, NAME_GOOD, SAYS_RIGHT);
    }
    /* The subscriber ends on what it was handed, and its next run gets that again. */
    op_crash(a);
    op_start(a);
    op_take(a, WHO_ITSELF, s, NAME_GOOD, SAYS_RIGHT);
    if (any(4) == 0) {
        op_crash(a);
        op_start(a);
        op_take(a, WHO_ITSELF, s, NAME_GOOD, SAYS_RIGHT);
        op_crash(a);
        op_start(a);
        op_take(a, WHO_ITSELF, s, NAME_GOOD, SAYS_RIGHT);
    }
    /* The publisher ends and starts from the whole list. */
    op_next(p, WHO_ITSELF, s, NAME_GOOD, SAYS_RIGHT);
    op_crash(p);
    op_start(p);
    op_next(p, WHO_ITSELF, s, NAME_GOOD, SAYS_RIGHT);
    op_fire(p, WHO_ITSELF, s, NAME_GOOD, any_token(s), PLAIN_UINT);
    op_next(p, WHO_ITSELF, s, NAME_GOOD, SAYS_RIGHT);
    if (any(2) == 0) {
        op_unload(a);
        op_unload(p);
    }
    else {
        op_unload(p);
        op_unload(a);
    }
}

static void test_cycles(void)
{
    long live = 0;

    model_open(0x5eed1234u, 8ul * EVENT_CYCLES + 64);
    for (int i = 0; i < EVENT_CYCLES; i++) {
        cycle(i % 3 == 1);
        CHECK(rt.events == NULL);
        if (i == 1) {
            /* The tables of the runtime have their size by now. */
            live = f.live;
        }
        if (i > 1 && f.live != live) {
            CHECK_INT(f.live, live);
            break;
        }
    }
    /* It did deliver, drop and tell. */
    CHECK(m.delivered > 1ul * EVENT_CYCLES);
    CHECK(m.drops > EVENT_CYCLES / 64);
    CHECK(m.told_changes > 3ul * EVENT_CYCLES);
    model_close();
}

/* ---- requests of any kind, from anybody ---- */

static enum who any_who(void)
{
    switch (any(24)) {
    case 0:
        return WHO_VERSION;
    case 1:
        return WHO_OTHER;
    case 2:
        return WHO_NOBODY;
    default:
        return WHO_ITSELF;
    }
}

static enum name_kind any_name(void)
{
    uint32_t r = any(30);

    return r == 0 ? NAME_EMPTY : r == 1 ? NAME_LONG : r == 2 ? NAME_ACTIVITY : NAME_GOOD;
}

static enum plain_kind any_plain(bool none)
{
    uint32_t r = any(40);

    return r < 8 && none ? PLAIN_NONE
           : r < 10      ? PLAIN_FULL
           : r < 11      ? PLAIN_LONG
           : r < 12      ? PLAIN_DEEP
           : r < 13      ? PLAIN_DEEPER
           : r < 14      ? PLAIN_BROKEN
           : r < 15      ? PLAIN_ERROR
                         : PLAIN_UINT;
}

static enum says any_says(void)
{
    uint32_t r = any(8);

    return r == 0 ? SAYS_NOTHING : r == 1 ? SAYS_OTHER : SAYS_RIGHT;
}

/* One request or event of a job's life. */
static void any_operation(void)
{
    int j = (int)any(JOBS);
    int s = (int)any(STREAMS);
    uint32_t r = any(100);
    enum name_kind stream_kind = any_name();
    enum name_kind name_kind = any_name();

    if (r < 4) {
        op_load(j);
    }
    else if (r < 6) {
        op_unload(j);
    }
    else if (r < 14) {
        op_load(j);
        op_start(j);
    }
    else if (r < 17) {
        op_crash(j);
    }
    else if (r < 40) {
        op_set(j, any_who(), s, stream_kind, (int)any(NAMES),
               name_kind == NAME_ACTIVITY ? NAME_GOOD : name_kind, any_plain(true));
    }
    else if (r < 58) {
        op_take(j, any_who(), s, stream_kind, any_says());
    }
    else if (r < 72) {
        /* Mostly the publisher itself. */
        op_next(any(6) != 0 && model_publisher[s] != NO_JOB ? model_publisher[s] : j, any_who(), s,
                stream_kind, any_says());
    }
    else if (r < 96) {
        op_fire(any(6) != 0 && model_publisher[s] != NO_JOB ? model_publisher[s] : j, any_who(), s,
                stream_kind, any_token(s), any_plain(true));
    }
    else {
        op_limit(any(6) != 0 && model_publisher[s] != NO_JOB ? model_publisher[s] : j, any_who(), s,
                 stream_kind, any(4) == 0 ? any(3) : 1 + any(80));
    }
}

static void test_requests(uint32_t seed, bool failing)
{
    int before = failures;

    model_open(seed, 2ul * EVENT_FUZZ_ROUNDS + 64);
    m.failing = failing;
    for (int round = 0; round < EVENT_FUZZ_ROUNDS; round++) {
        any_operation();
        if (failures != before) {
            printf("events: round %d of seed %#x\n", round, (unsigned)seed);
            break;
        }
    }
    CHECK(m.delivered > EVENT_FUZZ_ROUNDS / (failing ? 150 : 100));
    CHECK(m.told_changes > EVENT_FUZZ_ROUNDS / 100);
    CHECK(m.drops > 0);
    /* Answers were given twice, to requests that did not name them. */
    CHECK(m.handed_again > EVENT_FUZZ_ROUNDS / 1000);
    CHECK(m.told_again > EVENT_FUZZ_ROUNDS / 1000);
    CHECK(failing ? m.refused > EVENT_FUZZ_ROUNDS / 100 : m.refused == 0);
    CHECK_INT(m.survived != 0, failing);
    model_close();
}

/* The same, with the choices of a fuzzer. */
void run_events_input(const unsigned char *bytes, size_t length)
{
    model_open(1, 2 * length + 64);
    m.failing = true;
    m.input = bytes;
    m.input_left = length;
    while (m.input_left != 0 && failures == 0) {
        any_operation();
    }
    m.failing = false;
    model_close();
}

void run_events_tests(void)
{
    test_parse();
    test_publisher();
    test_barrier();
    test_unsent();
    test_acknowledged();
    test_bound();
    test_limit_forgotten();
    test_entry_gone();
    test_bytes();
    test_starts();
    test_waits();
    test_never_taken();
    test_events();
    test_queue();
    test_at_least_once();
    test_deaths();
    test_limits();
    test_no_memory();
    test_bounded();
    test_cycles();
    test_requests(0x0ddba11u, false);
    test_requests(0x0ddba12u, true);
}
