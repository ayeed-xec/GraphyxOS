/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The engine for conditions, src/demand.c, with the whole runtime around it. This file is a
 * program of its own: it has calendar_*, watch_* and sockets_* itself, so that the test
 * decides what they say. At the end a random run is compared with a model that knows only
 * the rules of Docs/spec/launchd.md, "Starting on demand".
 */

#include "check.h"
#include "demand.h"
#include "fake_platform.h"
#include "manage.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int checks;
int failures;

static struct fake_platform f;
static struct runtime rt;

/* ---- what the engine asks of others ---- */

#define WATCHES_MAX 20000

static struct watch *watches[WATCHES_MAX]; /* a watch has its place + 1 as its id */
static size_t nwatches;
static uid_t watch_uids[WATCHES_MAX];
static int watch_error; /* of the watch_add that watch_error_at counts down to */
static int watch_error_at;

static size_t sockets_opened;
static int sockets_error;
static bool sockets_are_ready = true;

/* Local time is ahead of UTC by this. */
struct zone {
    int64_t offset;
};

int calendar_parse(const struct alloc *mem, struct log *log, const char *label,
                   const struct plist *value, struct calendar_entry **entries, size_t *count)
{
    (void)log;
    (void)label;
    *entries = NULL;
    *count = 0;
    if (value->type != PLIST_ARRAY || value->u.array.count == 0) {
        return 0;
    }
    *entries = mem->alloc(mem->ctx, value->u.array.count * sizeof(**entries));
    if (*entries == NULL) {
        return ENOMEM;
    }
    for (size_t i = 0; i < value->u.array.count; i++) {
        memset(&(*entries)[i], 0, sizeof(**entries));
        (*entries)[i].minute = (int8_t)value->u.array.items[i]->u.integer;
    }
    *count = value->u.array.count;
    return 0;
}

/* The bytes are a number of seconds; "bad" is a damaged file. */
struct zone *zone_parse(const struct alloc *mem, const unsigned char *bytes, size_t length,
                        const char **why)
{
    struct zone *zone;
    char text[32] = "";

    memcpy(text, bytes, length < sizeof(text) ? length : sizeof(text) - 1);
    if (strcmp(text, "bad") == 0) {
        *why = "it is damaged";
        return NULL;
    }
    zone = mem->alloc(mem->ctx, sizeof(*zone));
    if (zone == NULL) {
        *why = plist_no_memory;
        return NULL;
    }
    zone->offset = atoll(text);
    return zone;
}

void zone_free(const struct alloc *mem, struct zone *zone)
{
    mem->free(mem->ctx, zone);
}

int32_t zone_offset(const struct zone *zone, int64_t utc)
{
    (void)utc;
    return zone != NULL ? (int32_t)zone->offset : 0;
}

/* An entry is due whenever the local time is a multiple of its minutes; 0 is never. */
static bool due_after(int64_t period, int64_t offset, int64_t after, int64_t *next)
{
    if (period == 0) {
        return false;
    }
    *next = ((after + offset) / period + 1) * period - offset;
    return true;
}

bool calendar_next(const struct calendar_entry *entries, size_t count, const struct zone *zone,
                   int64_t after, int64_t *next)
{
    bool found = false;

    for (size_t i = 0; i < count; i++) {
        int64_t one;

        if (due_after(entries[i].minute * 60, zone != NULL ? zone->offset : 0, after, &one) &&
            (!found || one < *next)) {
            *next = one;
            found = true;
        }
    }
    return found;
}

int watch_add(struct runtime *r, struct watch *watch, uid_t uid, enum watch_kind kind,
              const char *path, watch_changed *changed, void *owner)
{
    (void)r;
    CHECK_INT(watch->id, 0);
    if (watch_error != 0 && --watch_error_at <= 0) {
        return watch_error;
    }
    if (nwatches == WATCHES_MAX) {
        return ENOSPC;
    }
    memset(watch, 0, sizeof(*watch));
    watches[nwatches] = watch;
    watch_uids[nwatches] = uid;
    watch->id = (uint32_t)++nwatches;
    watch->kind = kind;
    watch->path = path;
    watch->changed = changed;
    watch->owner = owner;
    return 0;
}

void watch_remove(struct runtime *r, struct watch *watch)
{
    (void)r;
    if (watch->id != 0) {
        size_t at = watch->id - 1;

        CHECK(at < nwatches && watches[at] == watch);
        watches[at] = watches[--nwatches];
        watch_uids[at] = watch_uids[nwatches];
        watches[at]->id = (uint32_t)at + 1;
        watch->id = 0;
    }
}

static bool looks_wait; /* the watcher is slow: answer_looks() is called by the test */

void watch_look(struct runtime *r, struct watch *watch)
{
    (void)r;
    CHECK(watch->id != 0);
    CHECK(watch->kind == WATCH_EXISTS || watch->kind == WATCH_NOT_EMPTY);
    watch->look = 1;
}

/* The watcher has looked again and found what it said last. */
static void answer_looks(void)
{
    struct watch_state state;

    memset(&state, 0, sizeof(state));
    state.fresh = true;
    for (size_t i = 0; i < nwatches; i++) {
        /* The first word of a path is its answer, too. */
        if (watches[i]->look != 0 && watches[i]->known) {
            struct watch *watch = watches[i];

            watch->look = 0;
            state.holds = watch->stamp[0] != 0;
            watch->changed(&rt, watch, &state);
            i = (size_t)-1; /* it may have removed any */
        }
    }
}

bool watch_ready(struct runtime *r, int channel, uint64_t now_ms)
{
    (void)r;
    (void)channel;
    (void)now_ms;
    return false;
}

void watch_timer(struct runtime *r, struct timer *timer, uint64_t now_ms)
{
    (void)r;
    (void)timer;
    (void)now_ms;
}

bool watch_reaped(struct runtime *r, pid_t pid, uint64_t now_ms)
{
    (void)r;
    (void)pid;
    (void)now_ms;
    return false;
}

void watch_stop(struct runtime *r)
{
    (void)r;
}

void watch_free(struct runtime *r)
{
    (void)r;
    CHECK_INT(nwatches, 0);
}

/* One dictionary for each name of the key. */
int sockets_parse(const struct alloc *mem, struct log *log, const char *label, bool root,
                  const struct plist *value, struct socket_def **defs, size_t *count)
{
    (void)log;
    (void)label;
    (void)root;
    *defs = NULL;
    *count = 0;
    if (value->type != PLIST_DICT || value->u.dict.count == 0) {
        return 0;
    }
    *defs = mem->alloc(mem->ctx, value->u.dict.count * sizeof(**defs));
    if (*defs == NULL) {
        return ENOMEM;
    }
    memset(*defs, 0, value->u.dict.count * sizeof(**defs));
    *count = value->u.dict.count;
    return 0;
}

void sockets_defs_free(const struct alloc *mem, struct socket_def *defs, size_t count)
{
    (void)count;
    mem->free(mem->ctx, defs);
}

int sockets_open(struct runtime *r, struct service *svc)
{
    (void)r;
    CHECK(svc->sockets == NULL);
    if (sockets_error != 0) {
        return sockets_error;
    }
    svc->sockets = (struct service_sockets *)(void *)&sockets_opened;
    sockets_opened++;
    return 0;
}

bool sockets_ready(const struct service *svc)
{
    return svc->sockets == NULL || sockets_are_ready;
}

void sockets_close(struct runtime *r, struct service *svc)
{
    (void)r;
    if (svc->sockets != NULL) {
        svc->sockets = NULL;
        sockets_opened--;
    }
}

void sockets_service_changed(struct runtime *r, struct service *svc)
{
    (void)r;
    (void)svc;
}

int sockets_activate(struct runtime *r, pid_t pid, const char *name, uint64_t *ports, size_t *count)
{
    (void)r;
    (void)pid;
    (void)name;
    (void)ports;
    (void)count;
    return ESRCH;
}

bool sockets_describe(const struct service *svc, size_t index, const char **name,
                      size_t *descriptors, int *error)
{
    (void)svc;
    (void)index;
    (void)name;
    (void)descriptors;
    (void)error;
    return false;
}

bool sockets_helper_ready(struct runtime *r, int channel, uint64_t now_ms)
{
    (void)r;
    (void)channel;
    (void)now_ms;
    return false;
}

void sockets_timer(struct runtime *r, struct timer *timer, uint64_t now_ms)
{
    (void)r;
    (void)timer;
    (void)now_ms;
}

bool sockets_reaped(struct runtime *r, pid_t pid, uint64_t now_ms)
{
    (void)r;
    (void)pid;
    (void)now_ms;
    return false;
}

void sockets_mounted(struct runtime *r)
{
    (void)r;
}

void sockets_stop(struct runtime *r)
{
    (void)r;
}

void sockets_free(struct runtime *r)
{
    (void)r;
}

/* ---- the world of a test ---- */

#define START_WALL 1000000000000ull /* a multiple of 60 s, but for 40 s */
#define MINUTE 60000u
#define HOUR (60 * MINUTE)

static void open_world(void)
{
    fake_platform_init(&f);
    f.now_ms = 1000;
    fake_set_clock(&f, START_WALL);
    f.clock_was_set = false;
    CHECK_INT(runtime_init(&rt, &f.p, NULL, 0), 0);
    CHECK_INT(runtime_load(&rt), 0);
}

static void close_world(void)
{
    runtime_free(&rt);
    CHECK_INT(nwatches, 0);
    CHECK_INT(sockets_opened, 0);
    CHECK(!f.mounts_watched);
    CHECK_INT(fake_live(&f, &rt), 0);
    fake_platform_free(&f);
}

static void settle(void)
{
    for (int i = 0; i < 6; i++) {
        if (!looks_wait) {
            answer_looks();
        }
        runtime_turn(&rt, 0);
    }
}

static void pass(uint64_t ms)
{
    f.now_ms += ms;
    settle();
}

static int load_in(struct domain *domain, const char *label, const char *keys, struct service **out)
{
    static char text[65536];
    const char *why = NULL;
    int error;

    *out = NULL;
    snprintf(text, sizeof(text),
             "<plist><dict><key>Label</key><string>%s</string>"
             "<key>ProgramArguments</key><array><string>/bin/job</string></array>%s</dict></plist>",
             label, keys);
    error = manage_load(&rt, domain, (const unsigned char *)text, strlen(text), false, out, &why);
    CHECK(error == 0 || why != NULL);
    return error;
}

static struct service *load(const char *label, const char *keys)
{
    struct service *svc;

    CHECK_INT(load_in(&rt.system, label, keys, &svc), 0);
    if (svc == NULL) {
        abort();
    }
    return svc;
}

static void event(struct service *svc, enum event what)
{
    (void)runtime_event(&rt, svc, what, NULL);
}

static void end(struct service *svc)
{
    fake_exit_child(&f, svc->pid, 0);
    settle();
}

static void unload(struct service *svc)
{
    pid_t pid = svc->pid;

    event(svc, EV_REMOVE);
    if (pid > 0) {
        fake_exit_child(&f, pid, 0);
    }
    settle();
}

/* What the watcher says of a path, to all that watch it in this way. */
static void say(const char *path, enum watch_kind kind, bool holds)
{
    struct watch_state state;

    memset(&state, 0, sizeof(state));
    state.holds = holds;
    for (size_t i = 0; i < nwatches; i++) {
        if (watches[i]->kind == kind && strcmp(watches[i]->path, path) == 0) {
            state.first = !watches[i]->known;
            state.fresh = watches[i]->look != 0 && !looks_wait;
            watches[i]->look = state.fresh ? 0 : watches[i]->look;
            watches[i]->known = true;
            watches[i]->stamp[0] = holds;
            watches[i]->changed(&rt, watches[i], &state);
        }
    }
}

static bool say_zone(const char *text)
{
    struct watch_state state;

    memset(&state, 0, sizeof(state));
    state.bytes = (const unsigned char *)text;
    state.length = text != NULL ? strlen(text) : 0;
    for (size_t i = 0; i < nwatches; i++) {
        if (watches[i]->kind == WATCH_CONTENT) {
            CHECK_INT(watch_uids[i], 0);
            CHECK(strcmp(watches[i]->path, "/etc/localtime") == 0);
            state.first = !watches[i]->known;
            watches[i]->known = true;
            watches[i]->changed(&rt, watches[i], &state);
            return true;
        }
    }
    return false;
}

#define INTERVAL(n) "<key>StartInterval</key><integer>" #n "</integer>"
#define EVERY(n) "<key>StartCalendarInterval</key><array><integer>" #n "</integer></array>"
#define WATCHES(p) "<key>WatchPaths</key><array><string>" p "</string></array>"
#define QUEUE(p) "<key>QueueDirectories</key><array><string>" p "</string></array>"
#define KEEP(x) "<key>KeepAlive</key><dict>" x "</dict>"
#define PATH(p, v) "<key>PathState</key><dict><key>" p "</key><" v "/></dict>"
#define OTHER(l, v) "<key>OtherJobEnabled</key><dict><key>" l "</key><" v "/></dict>"
#define ON_MOUNT "<key>StartOnMount</key><true/>"
#define THROTTLE(n) "<key>ThrottleInterval</key><integer>" #n "</integer>"

/* ---- property lists ---- */

static struct plist *parse(const char *text, size_t length)
{
    return plist_parse(&rt.mem, (const unsigned char *)text, length, NULL);
}

static int define(const char *keys, struct definition *def)
{
    static char text[262144];
    struct plist *plist;
    int error;

    snprintf(text, sizeof(text),
             "<plist><dict><key>Label</key><string>j</string><key>Program</key>"
             "<string>/j</string>%s</dict></plist>",
             keys);
    plist = parse(text, strlen(text));
    if (plist == NULL) {
        return ENOMEM;
    }
    error = definition_from_plist(&f.p, &rt.log, DOMAIN_SYSTEM, plist, def);
    plist_free(&rt.mem, plist);
    return error;
}

static const char every_key[] = INTERVAL(30) EVERY(5) ON_MOUNT
    "<key>WatchPaths</key><array><string>/w1</string><string>/w2</string></array>" QUEUE("/q") KEEP(
        PATH("/there", "true")
            OTHER("other", "false") "<key>AfterInitialDemand</key><true/>"
                                    "<key>Crashed</key><true/>") "<key>Sockets</key><dict><key>s</"
                                                                 "key><dict/></dict>";

static void test_parse(void)
{
    /* What is wrong leaves nothing, and says so. */
    static const struct {
        const char *keys;
        const char *line;
    } wrong[] = {
        {INTERVAL(0), "StartInterval: value out of range"},
        {INTERVAL(-5), "StartInterval: value out of range"},
        {INTERVAL(9223372036854775807), "StartInterval: value out of range"},
        {"<key>StartInterval</key><string>5</string>", "StartInterval: key is not an integer"},
        {"<key>StartOnMount</key><integer>1</integer>", "StartOnMount: key is not a boolean"},
        {"<key>WatchPaths</key><string>/a</string>", "WatchPaths: key is not an array"},
        {WATCHES("relative"), "WatchPaths: 1 entries ignored: not an absolute path"},
        {"<key>QueueDirectories</key><array><integer>1</integer><string></string></array>",
         "QueueDirectories: 2 entries ignored"},
        {KEEP("<key>PathState</key><true/>"), "KeepAlive PathState: not a dictionary"},
        {KEEP(PATH("a/b", "true")), "PathState: 1 entries ignored"},
        {KEEP("<key>OtherJobEnabled</key><dict><key>x</key><integer>1</integer></dict>"),
         "OtherJobEnabled: 1 entries ignored"},
        {KEEP(OTHER("a/b", "true")), "OtherJobEnabled: 1 entries ignored: not a label"},
        {KEEP("<key>AfterInitialDemand</key><string>x</string>"),
         "AfterInitialDemand: key is not a boolean"},
        {KEEP("<key>NetworkState</key><true/>"), "KeepAlive NetworkState: not supported"},
        {KEEP("<key>Whatever</key><true/>"), "KeepAlive Whatever: not supported"},
        {"<key>LaunchEvents</key><dict/>", "j: LaunchEvents: not supported"},
        {"<key>inetdCompatibility</key><dict/>", "j: inetdCompatibility: not supported"},
    };
    struct definition def;
    const struct demand_def *d;

    open_world();
    CHECK_INT(define(every_key, &def), 0);
    d = def.demand;
    CHECK(d != NULL);
    CHECK_INT(d->interval_ms, 30000);
    CHECK_INT(d->ncalendar, 1);
    CHECK_INT(d->nwatch_paths, 2);
    CHECK(strcmp(d->watch_paths[1], "/w2") == 0);
    CHECK_INT(d->nqueue_directories, 1);
    CHECK(d->start_on_mount && d->after_initial_demand);
    CHECK_INT(d->npath_states, 1);
    CHECK(strcmp(d->path_states[0].name, "/there") == 0 && d->path_states[0].value);
    CHECK_INT(d->nother_jobs, 1);
    CHECK(strcmp(d->other_jobs[0].name, "other") == 0 && !d->other_jobs[0].value);
    CHECK_INT(d->nsockets, 1);
    CHECK(def.keep_alive_crash_set && def.keep_alive_crash && !def.run_at_load);
    CHECK(demand_def_bytes(d) > sizeof(*d) + 2 * sizeof(struct watch));
    CHECK_INT(demand_def_bytes(NULL), 0);
    definition_free(&rt.mem, &def);

    CHECK_INT(define("", &def), 0);
    CHECK(def.demand == NULL);
    definition_free(&rt.mem, &def);
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        f.nlogs = 0;
        f.now_ms += 1000;
        CHECK_INT(define(wrong[i].keys, &def), 0);
        CHECK(def.demand == NULL);
        if (fake_log_count_with(&f, wrong[i].line) != 1) {
            printf("no line \"%s\"\n", wrong[i].line);
            failures++;
        }
        definition_free(&rt.mem, &def);
    }

    /* There is no exit to look at before the first run, but a demand has to come first. */
    CHECK_INT(define(KEEP("<key>SuccessfulExit</key><true/>"), &def), 0);
    CHECK(def.keep_alive_after_exit && def.run_at_load && def.demand == NULL);
    definition_free(&rt.mem, &def);
    CHECK_INT(
        define(KEEP("<key>AfterInitialDemand</key><true/><key>SuccessfulExit</key><true/>"), &def),
        0);
    CHECK(def.keep_alive_after_exit && !def.run_at_load);
    definition_free(&rt.mem, &def);
    close_world();
}

static void test_parse_limits(void)
{
    static char keys[262144];
    struct definition def;
    size_t used = 0;

    open_world();
    used += (size_t)snprintf(keys, sizeof(keys), "<key>WatchPaths</key><array><string>/");
    memset(keys + used, 'a', 1022);
    used += 1022;
    used += (size_t)snprintf(keys + used, sizeof(keys) - used, "</string><string>/");
    memset(keys + used, 'b', 1023);
    used += 1023;
    used += (size_t)snprintf(keys + used, sizeof(keys) - used, "</string></array>");
    CHECK_INT(define(keys, &def), 0);
    CHECK(def.demand != NULL && def.demand->nwatch_paths == 1);
    CHECK_INT(strlen(def.demand->watch_paths[0]), 1023);
    definition_free(&rt.mem, &def);

    used = (size_t)snprintf(keys, sizeof(keys), "<key>WatchPaths</key><array>");
    for (int i = 0; i < 600; i++) {
        used += (size_t)snprintf(keys + used, sizeof(keys) - used, "<string>/%d</string>", i);
    }
    used += (size_t)snprintf(keys + used, sizeof(keys) - used,
                             "</array><key>KeepAlive</key><dict><key>PathState</key><dict>");
    for (int i = 0; i < 600; i++) {
        used += (size_t)snprintf(keys + used, sizeof(keys) - used, "<key>/%d</key><true/>", i);
    }
    (void)snprintf(keys + used, sizeof(keys) - used, "</dict></dict>");
    CHECK_INT(define(keys, &def), 0);
    CHECK_INT(def.demand->nwatch_paths, 512);
    CHECK_INT(def.demand->npath_states, 512);
    CHECK_INT(fake_log_count_with(&f, "more than 512"), 2);
    definition_free(&rt.mem, &def);
    close_world();
}

static uint32_t random_state;

static unsigned below(unsigned n)
{
    random_state = random_state * 1103515245u + 12345u;
    return (random_state >> 12) % n;
}

/* Bytes changed at random: whatever is still a property list is taken or refused whole. */
static void test_parse_fuzz(void)
{
    char text[2048];
    char changed[2048];
    size_t length;
    long before;

    open_world();
    random_state = 7;
    length = (size_t)snprintf(text, sizeof(text),
                              "<plist><dict><key>Label</key><string>j</string><key>Program</key>"
                              "<string>/j</string>%s</dict></plist>",
                              every_key);
    before = fake_live(&f, &rt);
    for (int round = 0; round < 30000; round++) {
        struct definition def;
        struct plist *plist;

        memcpy(changed, text, length);
        for (unsigned n = 1 + below(3); n > 0; n--) {
            changed[200 + below((unsigned)length - 200)] = "<>/abk0-\x01\xff"[below(10)];
        }
        plist = parse(changed, length);
        if (plist != NULL) {
            if (definition_from_plist(&f.p, &rt.log, DOMAIN_SYSTEM, plist, &def) == 0) {
                definition_free(&rt.mem, &def);
            }
            plist_free(&rt.mem, plist);
        }
        f.nlogs = 0;
        if (fake_live(&f, &rt) != before) {
            CHECK_INT(fake_live(&f, &rt), before);
            break;
        }
    }
    close_world();
}

/* ---- loading ---- */

static void test_load_is_whole(void)
{
    struct service *svc;
    long failed = 0;
    long live;
    int error;

    /* Each allocation in turn. */
    open_world();
    live = fake_live(&f, &rt);
    for (long at = 1;; at++) {
        f.fail_at = f.alloc_calls + at;
        error = load_in(&rt.system, "j", every_key, &svc);
        f.fail_at = 0;
        if (error == 0 && f.failed_allocs == failed) {
            break;
        }
        failed = f.failed_allocs;
        if (error == 0) {
            /* A larger table for a map: it works without. */
            unload(svc);
        }
        CHECK_INT(nwatches, 0);
        CHECK_INT(sockets_opened, 0);
        CHECK(rt.demand == NULL);
        CHECK(!f.mounts_watched);
        CHECK(rt.timers.first == NULL);
        CHECK(domain_find(&rt.system, "j") == NULL);
        CHECK_INT(fake_live(&f, &rt), live);
    }
    CHECK(failed > 30);
    CHECK_INT(nwatches, 5); /* two paths, a queue, a state and the zone */
    unload(svc);
    CHECK_INT(fake_live(&f, &rt), live);

    for (int at = 1; at <= 5; at++) {
        for (int kind = 0; kind < 2; kind++) {
            const char *why = NULL;
            char text[2048];

            watch_error = kind == 0 ? ENOSPC : ENOMEM;
            watch_error_at = at;
            snprintf(text, sizeof(text),
                     "<plist><dict><key>Label</key><string>j</string><key>Program</key>"
                     "<string>/j</string>%s</dict></plist>",
                     every_key);
            CHECK_INT(manage_load(&rt, &rt.system, (const unsigned char *)text, strlen(text), false,
                                  &svc, &why),
                      watch_error);
            CHECK(why != NULL && (strstr(why, "paths") != NULL) == (kind == 0));
            CHECK_INT(nwatches, 0);
            CHECK(rt.demand == NULL && rt.timers.first == NULL);
            CHECK_INT(fake_live(&f, &rt), live);
        }
    }
    watch_error = 0;
    sockets_error = ENOMEM;
    CHECK_INT(load_in(&rt.system, "j", every_key, &svc), ENOMEM);
    sockets_error = 0;
    CHECK_INT(nwatches, 0);
    CHECK_INT(fake_live(&f, &rt), live);
    close_world();
}

/* Loading and removing again and again, in every state, leaves nothing. */
static void test_cycles(void)
{
    long live;

    open_world();
    live = fake_live(&f, &rt);
    for (int round = 0; round < 2000; round++) {
        struct service *svc = load("j", every_key);

        if (round % 2 == 0) {
            (void)say_zone("0");
        }
        if (round % 3 == 0) {
            say("/q", WATCH_NOT_EMPTY, true);
        }
        if (round % 5 != 0) {
            settle();
        }
        if (round % 7 == 0) {
            fake_mount(&f);
        }
        unload(svc);
        if (fake_live(&f, &rt) != live || rt.timers.first != NULL) {
            CHECK_INT(fake_live(&f, &rt), live);
            break;
        }
    }
    CHECK_INT(nwatches, 0);
    close_world();
}

static int answered_error;

static void answered(struct service_waiter *waiter, int error, pid_t pid)
{
    (void)waiter;
    (void)pid;
    answered_error = error;
}

static void test_user_domain(void)
{
    static struct service_waiter waiter;
    struct target target;
    struct service *svc;
    struct domain *domain;

    open_world();
    memset(&waiter, 0, sizeof(waiter));
    waiter.done = answered;
    answered_error = -1;
    CHECK_INT(target_parse("user/501", &target), 0);
    CHECK_INT(manage_create_domain(&rt, &target, &waiter), 0);
    settle();
    fake_state_end(&f, ENOENT, NULL);
    settle();
    CHECK_INT(answered_error, 0);
    domain = manage_find_domain(&rt, &target);
    CHECK(domain != NULL);
#define BACKGROUND "<key>LimitLoadToSessionType</key><string>Background</string>"
    CHECK_INT(load_in(domain, "j", BACKGROUND WATCHES("/w") EVERY(1), &svc), 0);
    CHECK_INT(nwatches, 2);
    for (size_t i = 0; i < nwatches; i++) {
        /* The zone is launchd's own question. */
        CHECK_INT(watch_uids[i], watches[i]->kind == WATCH_CONTENT ? 0 : 501);
    }
    /* A label is one of its own domain. */
    {
        struct service *other;

        CHECK_INT(load_in(domain, "k", BACKGROUND KEEP(OTHER("s", "true")), &other), 0);
        (void)load("s", "");
        settle();
        CHECK_INT(other->runs, 0);
        CHECK_INT(load_in(domain, "s", BACKGROUND, &svc), 0);
        settle();
        CHECK_INT(other->runs, 1);
    }
    close_world();
}

/* ---- moments ---- */

static void test_interval(void)
{
    struct service *svc;

    open_world();
    svc = load("j", INTERVAL(30) THROTTLE(1));
    pass(29999);
    CHECK_INT(svc->runs, 0);
    pass(1);
    CHECK_INT(svc->runs, 1);
    CHECK(strcmp(manage_because(svc), "event") == 0);
    /* Missed while it runs, and the grid stays that of the load. */
    pass(35000);
    end(svc);
    pass(24999);
    CHECK_INT(svc->runs, 1);
    pass(1);
    CHECK_INT(svc->runs, 2);
    end(svc);
    /* Late, and for more than one: once. */
    pass(95000);
    CHECK_INT(svc->runs, 3);
    end(svc);
    pass(24999);
    CHECK_INT(svc->runs, 3);
    pass(1);
    CHECK_INT(svc->runs, 4);
    end(svc);

    /* 12 s of the next 30 pass awake, 50 asleep: that firing is missed, and one is left. */
    pass(12000);
    fake_sleep(&f, 50000);
    settle();
    CHECK_INT(svc->runs, 4);
    pass(27999);
    CHECK_INT(svc->runs, 4);
    pass(1);
    CHECK_INT(svc->runs, 5);
    end(svc);
    /* Awake again at the moment itself. */
    pass(10000);
    fake_sleep(&f, 20000);
    settle();
    CHECK_INT(svc->runs, 6);
    end(svc);
    /* A clock that was set, or a sleep that ends right after a firing, is no second one. */
    pass(30000);
    CHECK_INT(svc->runs, 7);
    end(svc);
    fake_set_clock(&f, START_WALL * 2);
    settle();
    pass(29999);
    CHECK_INT(svc->runs, 7);
    pass(1);
    CHECK_INT(svc->runs, 8);

    /* Disabled jobs miss them, too. */
    end(svc);
    event(svc, EV_JOB_DISABLE);
    pass(60000);
    event(svc, EV_JOB_ENABLE);
    settle();
    CHECK_INT(svc->runs, 8);
    pass(30000);
    CHECK_INT(svc->runs, 9);
    close_world();
}

/* The job ran at the moment of the firing, but not any more when launchd looks. */
static void test_interval_at_exit(void)
{
    struct service *svc;

    open_world();
    svc = load("j", INTERVAL(30) THROTTLE(1));
    pass(28000);
    event(svc, EV_START);
    settle();
    f.now_ms += 2000;
    CHECK_INT(rt.timers.first->event, TIMER_DEMAND);
    CHECK_INT(rt.timers.first->deadline_ms, f.now_ms);
    demand_timer(&rt, rt.timers.first, f.now_ms);
    end(svc);
    pass(5000);
    CHECK_INT(svc->runs, 1);
    close_world();
}

static void to_wall(uint64_t period_ms, uint64_t rest_ms)
{
    uint64_t wall = f.p.clock_realtime_ms(&f);

    fake_set_clock(&f, wall - wall % period_ms + rest_ms);
    f.clock_was_set = false;
}

/* START_WALL is 40 s after a minute. */
static void test_calendar(void)
{
    struct service *svc;

    open_world();
    svc = load("j", EVERY(1) THROTTLE(1));
    CHECK_INT(nwatches, 1);
    /* Nothing is due before the zone is known, and nothing is lost. */
    pass(25000);
    CHECK_INT(svc->runs, 0);
    CHECK(say_zone("0"));
    settle();
    CHECK_INT(svc->runs, 1);
    /* The time comes again while it runs: once more after the exit. */
    pass(130000);
    CHECK_INT(svc->runs, 1);
    end(svc);
    CHECK_INT(svc->runs, 2);
    end(svc);
    CHECK_INT(svc->runs, 2);
    unload(svc);
    CHECK_INT(nwatches, 0);
    CHECK(rt.demand == NULL);

    /* A far time is looked at every hour. */
    to_wall(2 * HOUR, 0);
    svc = load("h", EVERY(120));
    CHECK(say_zone("0"));
    settle();
    CHECK_INT(rt.timers.first->deadline_ms, f.now_ms + HOUR);
    pass(HOUR);
    CHECK_INT(svc->runs, 0);
    CHECK(rt.timers.first->deadline_ms <= f.now_ms + HOUR);
    unload(svc);
    close_world();
}

static void test_calendar_clock(void)
{
    struct service *svc;
    uint64_t wall;

    open_world();
    to_wall(HOUR, 5 * MINUTE);
    svc = load("j", EVERY(20) THROTTLE(1)); /* at 0, 20 and 40 */
    CHECK(say_zone("0"));
    settle();
    wall = f.p.clock_realtime_ms(&f); /* x:05 */
    /* Forwards over three of them. */
    fake_set_clock(&f, wall + 60 * MINUTE);
    settle();
    CHECK_INT(svc->runs, 1);
    pass(1000);
    end(svc);
    CHECK_INT(svc->runs, 1);
    /* Slept through two: x+1:05 becomes x+1:50. */
    fake_sleep(&f, 45 * MINUTE);
    settle();
    CHECK_INT(svc->runs, 2);
    pass(1000);
    end(svc);
    /* Back by 45 min to x+1:05: 20 and 40 stay done, and 0 is next. */
    fake_set_clock(&f, wall + 60 * MINUTE);
    settle();
    pass(54 * MINUTE);
    CHECK_INT(svc->runs, 2);
    pass(MINUTE);
    CHECK_INT(svc->runs, 3);
    pass(1000);
    end(svc);
    /* Back by two hours: what is passed again runs again. */
    fake_set_clock(&f, wall);
    settle();
    CHECK_INT(svc->runs, 3);
    pass(15 * MINUTE);
    CHECK_INT(svc->runs, 4);
    pass(1000);
    end(svc);
    /* Small steps that add up to more than an hour. */
    fake_set_clock(&f, wall - 20 * MINUTE); /* 35 min: x-1:45 */
    settle();
    fake_set_clock(&f, wall - 50 * MINUTE); /* 65 min: x-1:15 */
    settle();
    pass(5 * MINUTE);
    CHECK_INT(svc->runs, 5);
    pass(1000);
    end(svc);
    /* A clock that runs slowly without a word from the kernel is looked at again. */
    pass(10 * MINUTE);
    f.realtime_ms -= 3 * MINUTE;
    pass(10 * MINUTE);
    CHECK_INT(svc->runs, 5);
    pass(3 * MINUTE);
    CHECK_INT(svc->runs, 6);
    close_world();
}

static void test_zone(void)
{
    struct service *svc;
    struct service *other;

    open_world();
    to_wall(HOUR, 5 * MINUTE);
    svc = load("j", EVERY(60) THROTTLE(1));
    /* Half an hour ahead: due in 25 minutes. */
    CHECK(say_zone("1800"));
    settle();
    pass(24 * MINUTE);
    CHECK_INT(svc->runs, 0);
    pass(MINUTE);
    CHECK_INT(svc->runs, 1);
    end(svc);
    /* Another zone: due in 10 minutes now, not in 60. */
    CHECK(say_zone("1200"));
    settle();
    pass(10 * MINUTE);
    CHECK_INT(svc->runs, 2);
    end(svc);
    /* No file, and a damaged one: UTC, due in 20. */
    CHECK(say_zone(NULL));
    settle();
    CHECK_INT(fake_log_count_with(&f, "local time is UTC"), 1);
    pass(19 * MINUTE);
    CHECK_INT(svc->runs, 2);
    pass(MINUTE);
    CHECK_INT(svc->runs, 3);
    end(svc);
    CHECK(say_zone("bad"));
    settle();
    CHECK_INT(fake_log_count_with(&f, "it is damaged; local time is UTC"), 1);

    /* Without memory the old rules hold until it is asked for again. */
    f.fail_at = f.alloc_calls + 1;
    CHECK(say_zone("1800"));
    f.fail_at = 0;
    settle();
    pass(1000);
    CHECK(nwatches == 1 && !watches[0]->known);
    /* The watch itself fails, too. */
    f.fail_at = f.alloc_calls + 1;
    CHECK(say_zone("1800"));
    f.fail_at = 0;
    watch_error = ENOMEM;
    watch_error_at = 1;
    pass(1000);
    CHECK_INT(nwatches, 0);
    watch_error = 0;
    pass(1000);
    CHECK_INT(nwatches, 1);
    CHECK(say_zone("1800"));
    settle();
    pass(30 * MINUTE - 3000);
    CHECK_INT(svc->runs, 4);

    /* One watch for all, as long as there is one job. */
    other = load("k", EVERY(1));
    CHECK_INT(nwatches, 1);
    unload(svc);
    CHECK_INT(nwatches, 1);
    unload(other);
    CHECK_INT(nwatches, 0);
    close_world();
}

static void test_watch_paths(void)
{
    struct service *svc;

    open_world();
    svc = load("j", "<key>WatchPaths</key><array><string>/a</string><string>/b</string></array>");
    say("/a", WATCH_CHANGE, false);
    say("/b", WATCH_CHANGE, false);
    settle();
    CHECK_INT(svc->runs, 0);
    say("/a", WATCH_CHANGE, false);
    say("/b", WATCH_CHANGE, false);
    say("/a", WATCH_CHANGE, false);
    settle();
    CHECK_INT(svc->runs, 1);
    end(svc);
    CHECK_INT(svc->runs, 1);
    /* While it waits for its throttle: one. */
    say("/a", WATCH_CHANGE, false);
    settle();
    CHECK_INT(svc->state, STATE_THROTTLED);
    say("/b", WATCH_CHANGE, false);
    pass(10000);
    CHECK_INT(svc->runs, 2);
    /* While it runs: one more. */
    pass(10000);
    say("/a", WATCH_CHANGE, false);
    say("/b", WATCH_CHANGE, false);
    settle();
    CHECK_INT(svc->runs, 2);
    end(svc);
    CHECK_INT(svc->runs, 3);
    pass(10000);
    end(svc);
    CHECK_INT(svc->runs, 3);
    /* A disabled job hears of it when it is enabled. */
    event(svc, EV_JOB_DISABLE);
    say("/a", WATCH_CHANGE, false);
    settle();
    CHECK_INT(svc->runs, 3);
    event(svc, EV_JOB_ENABLE);
    settle();
    CHECK_INT(svc->runs, 4);
    close_world();
}

static void test_mounts(void)
{
    struct service *a;
    struct service *b;

    open_world();
    CHECK(!f.mounts_watched);
    a = load("a", ON_MOUNT);
    CHECK(f.mounts_watched);
    b = load("b", ON_MOUNT);
    fake_mount(&f);
    settle();
    CHECK_INT(a->runs, 1);
    CHECK_INT(b->runs, 1);
    unload(a);
    CHECK(f.mounts_watched);
    unload(b);
    CHECK(!f.mounts_watched);

    /* sockets.c wants to hear of them, too, and neither ends or restarts the other's watch. */
    a = load("a", ON_MOUNT);
    fake_mount(&f);
    runtime_watch_mounts(&rt, true);
    settle();
    CHECK_INT(a->runs, 1);
    unload(a);
    CHECK(f.mounts_watched);
    runtime_watch_mounts(&rt, false);
    CHECK(!f.mounts_watched);
    close_world();
}

/* ---- levels ---- */

static void test_queue(void)
{
    struct service *svc;

    open_world();
    svc = load("j", QUEUE("/q"));
    settle();
    CHECK_INT(svc->runs, 0);
    /* Also what was in it at the load. */
    say("/q", WATCH_NOT_EMPTY, true);
    /* The loop must not sleep before it has looked at this. */
    CHECK(rt.timers.first != NULL && rt.timers.first->deadline_ms <= f.now_ms);
    settle();
    CHECK_INT(svc->runs, 1);
    CHECK(strcmp(manage_because(svc), "inefficient") == 0);
    /* The job did not empty it. */
    end(svc);
    CHECK_INT(svc->state, STATE_THROTTLED);
    pass(9999);
    CHECK_INT(svc->runs, 1);
    pass(1);
    CHECK_INT(svc->runs, 2);
    /* It did. */
    say("/q", WATCH_NOT_EMPTY, false);
    end(svc);
    pass(20000);
    CHECK_INT(svc->runs, 2);
    CHECK_INT(svc->state, STATE_LOADED);
    /*
     * It did, and the watcher has not seen that yet: what it said is of the time before. The
     * job ran for longer than its throttle, so nothing else holds back a start.
     */
    looks_wait = true;
    say("/q", WATCH_NOT_EMPTY, true);
    settle();
    CHECK_INT(svc->runs, 3);
    pass(20000);
    end(svc);
    pass(20000);
    CHECK_INT(svc->runs, 3);
    CHECK_INT(svc->state, STATE_LOADED);
    /* Nor is what it says before it has the question. */
    say("/q", WATCH_NOT_EMPTY, false);
    say("/q", WATCH_NOT_EMPTY, true);
    pass(20000);
    CHECK_INT(svc->runs, 3);
    say("/q", WATCH_NOT_EMPTY, false);
    answer_looks();
    pass(20000);
    CHECK_INT(svc->runs, 3);
    /* The same when it left something: that is known when the watcher has looked. */
    say("/q", WATCH_NOT_EMPTY, true);
    settle();
    CHECK_INT(svc->runs, 4);
    pass(20000);
    end(svc);
    pass(20000);
    CHECK_INT(svc->runs, 4);
    answer_looks();
    settle();
    CHECK_INT(svc->runs, 5);
    /* An answer is asked for after each exit, and the one before that is not it. */
    end(svc);
    answer_looks();
    settle();
    CHECK_INT(svc->state, STATE_THROTTLED);
    pass(10000);
    CHECK_INT(svc->runs, 6);
    say("/q", WATCH_NOT_EMPTY, false);
    looks_wait = false;
    end(svc);
    pass(20000);
    CHECK_INT(svc->runs, 6);
    CHECK_INT(svc->state, STATE_LOADED);
    /* Empty again before the throttle ends. */
    say("/q", WATCH_NOT_EMPTY, true);
    settle();
    CHECK_INT(svc->runs, 7);
    end(svc);
    CHECK_INT(svc->state, STATE_THROTTLED);
    say("/q", WATCH_NOT_EMPTY, false);
    settle();
    CHECK_INT(svc->state, STATE_LOADED);
    pass(20000);
    CHECK_INT(svc->runs, 7);
    /* Full and empty within one turn is nothing. */
    say("/q", WATCH_NOT_EMPTY, true);
    say("/q", WATCH_NOT_EMPTY, false);
    settle();
    CHECK_INT(svc->runs, 7);
    /* While it is disabled. */
    event(svc, EV_JOB_DISABLE);
    say("/q", WATCH_NOT_EMPTY, true);
    settle();
    CHECK_INT(svc->runs, 7);
    event(svc, EV_JOB_ENABLE);
    settle();
    CHECK_INT(svc->runs, 8);
    /* While it is on its way out. */
    event(svc, EV_REMOVE);
    say("/q", WATCH_NOT_EMPTY, false);
    say("/q", WATCH_NOT_EMPTY, true);
    settle();
    fake_exit_child(&f, svc->pid, 0);
    settle();
    CHECK(domain_find(&rt.system, "j") == NULL);
    close_world();
}

/*
 * A watcher that answers at once. What it says while the job runs is of that time: the job
 * empties its queue and ends, and only a look after that says whether there is more.
 */
static void test_queue_after_the_end(void)
{
    struct service *svc;

    open_world();
    svc = load("j", QUEUE("/q"));
    say("/q", WATCH_NOT_EMPTY, true);
    settle();
    CHECK_INT(svc->runs, 1);
    CHECK(svc->pid > 0 && svc->set_up);
    /* Longer than its throttle, and every question so far has its answer. */
    pass(20000);
    answer_looks();
    looks_wait = true;
    fake_exit_child(&f, svc->pid, 0);
    settle();
    pass(20000);
    CHECK_INT(svc->runs, 1);
    CHECK_INT(svc->state, STATE_LOADED);
    /* The look after the end finds it empty. */
    say("/q", WATCH_NOT_EMPTY, false);
    answer_looks();
    pass(20000);
    CHECK_INT(svc->runs, 1);
    looks_wait = false;
    close_world();
}

/* A start that waits for a descriptor or for sockets. */
static void test_waiting(void)
{
    struct service *svc;

    open_world();
    svc = load("j", QUEUE("/q") WATCHES("/w"));
    say("/w", WATCH_CHANGE, false);
    f.spawn_error = EMFILE;
    say("/q", WATCH_NOT_EMPTY, true);
    settle();
    CHECK_INT(svc->state, STATE_WAITING);
    /* The reason is gone, and so is the start. */
    say("/q", WATCH_NOT_EMPTY, false);
    settle();
    CHECK_INT(svc->state, STATE_LOADED);
    say("/q", WATCH_NOT_EMPTY, true);
    settle();
    CHECK_INT(svc->state, STATE_WAITING);
    /* A changed path is a reason that stays. */
    say("/w", WATCH_CHANGE, false);
    settle();
    say("/q", WATCH_NOT_EMPTY, false);
    settle();
    CHECK_INT(svc->state, STATE_WAITING);
    f.spawn_error = 0;
    settle();
    CHECK_INT(svc->runs, 1);
    end(svc);
    CHECK_INT(svc->runs, 1);
    unload(svc);

    sockets_are_ready = false;
    svc = load("s", "<key>Sockets</key><dict><key>s</key><dict/></dict>" QUEUE("/q"));
    CHECK_INT(sockets_opened, 1);
    say("/q", WATCH_NOT_EMPTY, true);
    settle();
    CHECK_INT(svc->runs, 0);
    sockets_are_ready = true;
    runtime_sockets_ready(&rt, svc);
    settle();
    CHECK_INT(svc->runs, 1);
    close_world();
}

/* What asked for a start that failed is not lost, and is still its reason. */
static void test_failed_start(void)
{
    struct service *svc;

    for (int what = 0; what < 4; what++) {
        open_world();
        svc = load("j", INTERVAL(30) WATCHES("/w") THROTTLE(10));
        say("/w", WATCH_CHANGE, false);
        f.spawn_error = ENOENT;
        if (what == 0) {
            pass(30000);
        }
        else {
            /* Seen while the job runs, or while it waits for the throttle. */
            f.spawn_error = 0;
            event(svc, EV_START);
            settle();
            if (what == 1) {
                say("/w", WATCH_CHANGE, false);
                settle();
            }
            end(svc);
            if (what == 2) {
                event(svc, EV_START);
                settle();
                end(svc);
                event(svc, EV_PATH);
            }
            if (what == 3) {
                say("/w", WATCH_CHANGE, false);
                settle();
            }
            f.spawn_error = ENOENT;
            pass(10000);
        }
        CHECK_INT(svc->pid, 0);
        CHECK_INT(svc->state, STATE_THROTTLED);
        f.spawn_error = 0;
        pass(10000);
        CHECK(svc->pid > 0);
        CHECK(strcmp(manage_because(svc), "event") == 0);
        /* And it is served by one start. */
        end(svc);
        CHECK_INT(svc->state, STATE_LOADED);
        close_world();
    }
}

/* What happened before a start for another reason, or while it is set up, is not lost with it. */
static void test_failed_set_up(void)
{
    for (int what = 0; what < 6; what++) {
        bool fails = what != 4;
        struct service *svc;
        pid_t pid;

        open_world();
        svc = load("j", (what == 2 ? EVERY(5) : WATCHES("/w")));
        if (what == 2) {
            say_zone("UTC");
        }
        say("/w", WATCH_CHANGE, false);
        settle();
        f.hold_set_up = true;
        if (what == 0) {
            /* The start waits for a descriptor, and the change comes then. */
            f.spawn_error = EMFILE;
            event(svc, EV_START);
            settle();
            say("/w", WATCH_CHANGE, false);
            settle();
            f.spawn_error = 0;
            settle();
        }
        else if (what == 5) {
            /* In one turn of the loop, the change first. */
            say("/w", WATCH_CHANGE, false);
            event(svc, EV_START);
            settle();
        }
        else {
            event(svc, EV_START);
            settle();
            if (what == 2) {
                pass(3600000);
            }
            else {
                say("/w", WATCH_CHANGE, false);
            }
            if (what == 3) {
                say("/w", WATCH_CHANGE, false);
                settle();
            }
        }
        pid = svc->pid;
        CHECK(pid > 0 && !svc->set_up);
        f.hold_set_up = false;
        if (fails) {
            fake_fail_child(&f, pid, "exec", ENOMEM);
            settle();
            /* An hour later the pause between two starts is over already. */
            CHECK(what == 2 ? svc->pid != pid : svc->pid == 0);
            pass(10000);
            CHECK(svc->pid > 0 && svc->pid != pid);
            CHECK(strcmp(manage_because(svc), "event") == 0);
        }
        /* The program that came to run has seen it. */
        else {
            settle();
            CHECK_INT(svc->pid, pid);
        }
        end(svc);
        pass(20000);
        CHECK_INT(svc->pid, 0);
        close_world();
    }
}

/* A condition that held when the job was enabled is no reason after it went. */
static void test_enable_while_held(void)
{
    struct service *svc;

    open_world();
    svc = load("j", QUEUE("/q") THROTTLE(10));
    say("/q", WATCH_NOT_EMPTY, true);
    settle();
    CHECK(svc->pid > 0);
    event(svc, EV_JOB_DISABLE);
    end(svc);
    CHECK_INT(svc->state, STATE_DISABLED);
    event(svc, EV_JOB_ENABLE);
    CHECK_INT(svc->state, STATE_THROTTLED);
    say("/q", WATCH_NOT_EMPTY, false);
    settle();
    CHECK_INT(svc->state, STATE_LOADED);
    pass(20000);
    CHECK_INT(svc->runs, 1);

    /* A change that came while it was disabled does start it, and says so. */
    unload(svc);
    svc = load("k", WATCHES("/w"));
    say("/w", WATCH_CHANGE, false);
    event(svc, EV_JOB_DISABLE);
    say("/w", WATCH_CHANGE, false);
    settle();
    event(svc, EV_JOB_ENABLE);
    settle();
    CHECK(svc->pid > 0);
    CHECK(strcmp(manage_because(svc), "event") == 0);
    close_world();
}

struct ready {
    struct service_waiter waiter;
    int calls;
    int error;
};

static void ready_done(struct service_waiter *waiter, int error, pid_t pid)
{
    struct ready *ready = (struct ready *)waiter;

    CHECK_INT(pid, 0);
    ready->calls++;
    ready->error = error;
}

static void wait_ready(struct service *svc, struct ready *ready)
{
    memset(ready, 0, sizeof(*ready));
    ready->waiter.done = ready_done;
    CHECK(!manage_ready(svc));
    manage_wait_ready(&rt, svc, &ready->waiter);
    settle();
    CHECK_INT(ready->calls, 0);
}

/* Who loaded a job hears when no change can be missed any more. */
static void test_ready(void)
{
#define ONE_SOCKET "<key>Sockets</key><dict><key>s</key><dict/></dict>"
    struct ready ready;
    struct service *svc;

    open_world();
    CHECK(manage_ready(load("plain", INTERVAL(30))));

    svc = load("j", WATCHES("/w") QUEUE("/q") KEEP(PATH("/p", "true")));
    wait_ready(svc, &ready);
    say("/w", WATCH_CHANGE, false);
    say("/p", WATCH_EXISTS, false);
    CHECK_INT(ready.calls, 0);
    say("/q", WATCH_NOT_EMPTY, false);
    CHECK_INT(ready.calls, 1);
    CHECK_INT(ready.error, 0);
    CHECK(manage_ready(svc));
    /* The next change is one. */
    say("/w", WATCH_CHANGE, false);
    settle();
    CHECK_INT(svc->runs, 1);
    CHECK_INT(ready.calls, 1);
    unload(svc);

    /* Paths and sockets. */
    sockets_are_ready = false;
    svc = load("s", ONE_SOCKET WATCHES("/w"));
    wait_ready(svc, &ready);
    say("/w", WATCH_CHANGE, false);
    CHECK_INT(ready.calls, 0);
    sockets_are_ready = true;
    runtime_sockets_ready(&rt, svc);
    CHECK_INT(ready.calls, 1);
    CHECK_INT(ready.error, 0);
    unload(svc);

    /* A path that hangs, a job that goes first, and launchd's own end. */
    svc = load("j", WATCHES("/w"));
    wait_ready(svc, &ready);
    pass(5000);
    CHECK_INT(ready.calls, 1);
    CHECK_INT(ready.error, EINPROGRESS);
    wait_ready(svc, &ready);
    unload(svc);
    CHECK_INT(ready.calls, 1);
    svc = load("j", WATCHES("/w"));
    wait_ready(svc, &ready);
    close_world();
    CHECK_INT(ready.calls, 1);
}

static void test_path_state(void)
{
    struct service *svc;

    open_world();
    svc = load("j", KEEP("<key>PathState</key><dict><key>/on</key><true/><key>/off</key><false/>"
                         "</dict>") THROTTLE(1));
    /* Nothing is known yet, also not that a path is missing. */
    settle();
    CHECK_INT(svc->runs, 0);
    say("/on", WATCH_EXISTS, false);
    say("/off", WATCH_EXISTS, true);
    settle();
    CHECK_INT(svc->runs, 0);
    say("/off", WATCH_EXISTS, false);
    settle();
    CHECK_INT(svc->runs, 1);
    say("/on", WATCH_EXISTS, true);
    pass(1000);
    end(svc);
    CHECK_INT(svc->runs, 2);
    /* One of two is enough. */
    say("/off", WATCH_EXISTS, true);
    pass(1000);
    end(svc);
    CHECK_INT(svc->runs, 3);
    /* Nothing stops it because its reason went away. */
    say("/on", WATCH_EXISTS, false);
    pass(1000);
    CHECK(svc->pid > 0);
    end(svc);
    CHECK_INT(svc->runs, 3);
    close_world();
}

static void test_other_jobs(void)
{
    struct service *wants;
    struct service *without;
    struct service *other;

    open_world();
    wants = load("wants", KEEP(OTHER("other", "true")) THROTTLE(1));
    without = load("without", KEEP(OTHER("other", "false")) THROTTLE(1));
    settle();
    CHECK_INT(wants->runs, 0);
    CHECK_INT(without->runs, 1);
    end(without);
    CHECK_INT(without->state, STATE_THROTTLED);

    other = load("other", "");
    settle();
    CHECK_INT(wants->runs, 1);
    CHECK_INT(without->state, STATE_LOADED);
    pass(1000);
    event(other, EV_JOB_DISABLE);
    settle();
    CHECK_INT(without->runs, 2);
    end(wants);
    CHECK_INT(wants->runs, 1);
    event(other, EV_JOB_ENABLE);
    settle();
    CHECK_INT(wants->runs, 2);
    pass(1000);
    end(without);
    CHECK_INT(without->runs, 2);

    /* One that is being removed is not there any more. */
    event(other, EV_START);
    settle();
    event(other, EV_REMOVE);
    settle();
    CHECK_INT(without->runs, 3);
    end(wants);
    CHECK_INT(wants->runs, 2);
    fake_exit_child(&f, other->pid, 0);
    settle();
    CHECK(domain_find(&rt.system, "other") == NULL);

    /* A job that names itself, and one that goes while others name it. */
    unload(wants);
    unload(without);
    CHECK(rt.demand == NULL);
    wants = load("self", KEEP(OTHER("self", "true")));
    settle();
    CHECK_INT(wants->runs, 1);
    unload(wants);
    CHECK(rt.demand == NULL);
    close_world();
}

static void test_after_initial_demand(void)
{
#define AFTER "<key>AfterInitialDemand</key><true/>"
    struct service *svc;

    open_world();
    (void)load("other", "");
    svc = load("j", KEEP(AFTER OTHER("other", "true")) THROTTLE(1));
    settle();
    CHECK_INT(svc->runs, 0);
    event(svc, EV_START);
    pass(1000);
    CHECK_INT(svc->runs, 1);
    end(svc);
    CHECK_INT(svc->runs, 2);
    unload(svc);
    /* PathState is none of those that wait. */
    svc = load("j", KEEP(AFTER PATH("/p", "true")));
    say("/p", WATCH_EXISTS, true);
    settle();
    CHECK_INT(svc->runs, 1);
    close_world();
}

static void test_together(void)
{
    struct service *svc;

    open_world();
    svc = load("j", INTERVAL(20) EVERY(1) ON_MOUNT WATCHES("/p") QUEUE("/q")
                        KEEP(PATH("/p", "true")) THROTTLE(1));
    (void)say_zone("0");
    say("/p", WATCH_CHANGE, false);
    settle();
    /* The interval, the minute, a mount, a changed path and two levels at one moment. */
    f.now_ms += 20000;
    fake_mount(&f);
    say("/p", WATCH_CHANGE, false);
    say("/p", WATCH_EXISTS, true);
    say("/q", WATCH_NOT_EMPTY, true);
    settle();
    CHECK_INT(svc->runs, 1);
    say("/p", WATCH_EXISTS, false);
    say("/q", WATCH_NOT_EMPTY, false);
    end(svc);
    CHECK_INT(svc->runs, 1);
    CHECK_INT(svc->state, STATE_LOADED);

    /* What happens while xpcproxy still works is seen by the program. */
    f.hold_set_up = true;
    event(svc, EV_START);
    settle();
    CHECK(svc->pid > 0 && !svc->set_up);
    say("/p", WATCH_CHANGE, false);
    settle();
    f.hold_set_up = false;
    settle();
    end(svc);
    CHECK_INT(svc->runs, 2);

    /* Nothing starts while launchd stops. */
    fake_add_signal(&f, SIGTERM);
    say("/q", WATCH_NOT_EMPTY, true);
    pass(120000);
    CHECK_INT(svc->runs, 2);
    close_world();
}

/* ---- how long it takes with many ---- */

#define MANY 4095 /* and the one that they name */

static double seconds(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void test_many(void)
{
    static struct service *svcs[MANY];
    struct service *named;
    char label[32];
    double begin;
    double clock_ms;
    double mount_ms;
    double turn_ms;
    double job_ms;
    unsigned turns = 0;

    open_world();
    fake_more_ports(&f, 1024);
    CHECK_INT(load_in(&rt.system, "zz", "", &named), 0);
    for (int i = 0; i < MANY; i++) {
        snprintf(label, sizeof(label), "job%d", i);
        /* Disabled: what is measured is the engine, not 4096 processes. */
        svcs[i] = load(
            label, i % 2 == 0 ? INTERVAL(3600) EVERY(60)
                                    ON_MOUNT KEEP(OTHER("zz", "true")) "<key>Disabled</key><true/>"
                              : INTERVAL(3600) EVERY(60) ON_MOUNT "<key>Disabled</key><true/>");
        f.nlogs = 0;
    }
    (void)say_zone("0");
    while (demand_turn(&rt, f.now_ms)) {
    }
    fake_set_clock(&f, START_WALL * 2);
    begin = seconds();
    demand_clock_changed(&rt, f.now_ms);
    clock_ms = (seconds() - begin) * 1e3;
    begin = seconds();
    demand_mounted(&rt, f.now_ms);
    mount_ms = (seconds() - begin) * 1e3;
    begin = seconds();
    do {
        turns++;
    } while (demand_turn(&rt, f.now_ms));
    turn_ms = (seconds() - begin) * 1e3;
    CHECK_INT(turns, 64);
    /* An event of one service that nobody names touches nothing else. */
    event(svcs[1], EV_JOB_DISABLE);
    CHECK(!demand_turn(&rt, f.now_ms));
    begin = seconds();
    event(named, EV_JOB_DISABLE);
    job_ms = (seconds() - begin) * 1e3;
    turns = 0;
    do {
        turns++;
    } while (demand_turn(&rt, f.now_ms));
    CHECK_INT(turns, 32);
    printf("demand: %d services: clock %.2f ms, mount %.2f ms and then %.2f ms in %d turns, "
           "a job that 2048 name %.2f ms\n",
           MANY + 1, clock_ms, mount_ms, turn_ms, 64, job_ms);
    close_world();
}

/* ---- random runs against the model ---- */

#ifndef RUNS
#define RUNS 400
#endif
#define STEPS 400
#define JOBS 6
#define PATHS 3

struct model {
    bool loaded;
    struct service *svc; /* only to end its process */

    /* What its property list says; -1 or 0 is nothing. */
    unsigned interval_s;
    unsigned minutes;
    int watch;
    bool mount;
    int queue;
    int path;
    bool path_value;
    int other;
    bool other_value;
    bool after;
    uint64_t throttle_ms;

    bool heard; /* the first word of the watcher */
    bool disabled;
    bool removing;
    bool running;
    bool exited; /* since the last turn */
    bool throttled;
    bool started;
    uint64_t last_start_ms;
    uint64_t starts;
    bool pending; /* a moment to serve after the exit or the throttle */
    bool demand;  /* one that also outlasts being disabled */
    bool path_hit;
    bool time_hit;
    uint64_t firing_ms;
    int64_t seen; /* calendar times up to here are dealt with */
    int64_t done;
    bool by_event; /* the last start */
    bool by_level;
};

static struct model models[JOBS];
static bool path_exists[PATHS];
static bool path_full[PATHS];
static bool zone_heard;
static int64_t zone_offset_now;
static int64_t ahead_most;
static bool spawns_fail;
static bool mounted;   /* launchd hears of it in its next turn */
static bool together;  /* several steps in one turn: which one started a job is open */
static unsigned kinds; /* of these steps */
static bool tracing;
static const char *const path_names[PATHS] = {"/p0", "/p1", "/p2"};

static uint64_t continuous(void)
{
    return f.now_ms + f.asleep_ms;
}

static int64_t wall(void)
{
    return (int64_t)(f.p.clock_realtime_ms(&f) / 1000);
}

static int64_t ahead(void)
{
    return (int64_t)(f.p.clock_realtime_ms(&f) - continuous());
}

static size_t calendars(void)
{
    size_t count = 0;

    for (int i = 0; i < JOBS; i++) {
        count += models[i].loaded && models[i].minutes != 0;
    }
    return count;
}

static bool model_level(const struct model *m)
{
    if (m->heard && m->queue >= 0 && path_full[m->queue]) {
        return true;
    }
    if (m->heard && m->path >= 0 && path_exists[m->path] == m->path_value) {
        return true;
    }
    if (m->other >= 0 && (!m->after || m->starts != 0)) {
        const struct model *other = &models[m->other];

        return (other->loaded && !other->disabled && !other->removing) == m->other_value;
    }
    return false;
}

/* What is due at this moment, by the clocks. */
static void model_clocks(struct model *m)
{
    if (m->interval_s != 0 && m->firing_ms <= continuous()) {
        while (m->firing_ms <= continuous()) {
            m->firing_ms += m->interval_s * 1000u;
        }
        m->time_hit = m->time_hit || !m->running;
    }
    if (m->minutes != 0 && zone_heard) {
        int64_t period = m->minutes * 60;
        int64_t now = wall();

        if (now > m->seen) {
            if ((now + zone_offset_now) / period != (m->seen + zone_offset_now) / period) {
                m->time_hit = true;
                m->done = now;
            }
            m->seen = now;
        }
    }
}

static void model_settle(struct model *m)
{
    bool holds = model_level(m);

    if (!m->loaded || m->removing) {
        return;
    }
    if (!m->running && !m->disabled && (m->path_hit || m->time_hit) &&
        (f.now_ms < m->last_start_ms + m->throttle_ms
             ? m->exited
             : spawns_fail && (m->exited || m->throttled))) {
        /* First what was there before: it does not use up what came in its turn. */
        bool path_hit = m->path_hit;
        bool time_hit = m->time_hit;

        m->path_hit = false;
        m->time_hit = false;
        m->exited = false;
        model_settle(m);
        m->path_hit = path_hit;
        m->time_hit = time_hit;
    }
    m->exited = false;
    if (m->path_hit || m->time_hit) {
        if (!m->running && m->disabled) {
            m->demand = m->demand || m->path_hit;
        }
        else {
            m->demand = m->demand || (!m->running && m->path_hit);
            m->pending = true;
        }
        m->path_hit = false;
        m->time_hit = false;
    }
    if (m->running || m->disabled) {
        m->throttled = false;
        return;
    }
    if (!m->pending && !m->demand && !holds) {
        m->throttled = false;
        return;
    }
    if (m->started && f.now_ms < m->last_start_ms + m->throttle_ms) {
        m->throttled = true;
        return;
    }
    if (spawns_fail) {
        m->demand = m->demand || m->pending;
        m->pending = false;
        m->throttled = m->demand || holds;
        if (m->throttled) {
            m->started = true;
            m->last_start_ms = f.now_ms;
        }
        return;
    }
    /* With one reason alone it is clear what a start has to show. */
    m->by_event = m->pending && !m->demand && !holds && !together;
    m->by_level = !m->pending && !m->demand && !together;
    m->pending = false;
    m->demand = false;
    m->throttled = false;
    m->running = true;
    m->started = true;
    m->last_start_ms = f.now_ms;
    m->starts++;
}

static void model_end(struct model *m)
{
    m->running = false;
    m->exited = true;
    if (m->removing) {
        memset(m, 0, sizeof(*m));
    }
    else if (m->disabled) {
        m->pending = false;
        m->demand = false;
    }
}

static bool compare(void)
{
    int before = failures;

    for (int i = 0; i < JOBS; i++) {
        model_clocks(&models[i]);
        models[i].path_hit |= mounted && models[i].loaded && models[i].mount;
    }
    for (int i = 0; i < JOBS; i++) {
        model_settle(&models[i]);
    }
    mounted = false;
    if (calendars() == 0) {
        zone_heard = false;
    }
    for (int i = 0; i < JOBS; i++) {
        const struct model *m = &models[i];
        const struct service *svc;
        char label[16];

        snprintf(label, sizeof(label), "j%d", i);
        svc = domain_find(&rt.system, label);
        CHECK((svc != NULL) == m->loaded);
        if (svc == NULL || !m->loaded) {
            continue;
        }
        CHECK_INT(svc->pid > 0, m->running);
        CHECK_INT(svc->starts, m->starts);
        CHECK_INT(svc->state == STATE_THROTTLED, m->throttled);
        CHECK_INT(svc->state == STATE_DISABLED, m->disabled && !m->running);
        CHECK(svc->state != STATE_WAITING && svc->state != STATE_SPAWNING);
        if (m->running) {
            CHECK_INT(svc->last_start_ms, m->last_start_ms);
            CHECK(svc->because == REASON_EVENT || svc->because == REASON_KEEP_ALIVE ||
                  svc->because == REASON_MESSAGE);
            CHECK(!m->by_event || svc->because == REASON_EVENT);
            CHECK(!m->by_level || svc->because == REASON_KEEP_ALIVE);
        }
        CHECK_INT(svc->condition_holds, model_level(m));
    }
    CHECK(rt.timers.first == NULL || rt.timers.first->deadline_ms > f.now_ms);
    return failures == before;
}

static uint64_t earlier(uint64_t a, uint64_t b)
{
    return a < b ? a : b;
}

/* Up to the moment, with a stop at each at which the runtime or the model has something. */
static bool advance(uint64_t ms)
{
    uint64_t target = f.now_ms + ms;
    bool good = true;

    while (good && f.now_ms < target) {
        uint64_t next = target;

        if (rt.timers.first != NULL) {
            next = earlier(next, rt.timers.first->deadline_ms);
        }
        for (int i = 0; i < JOBS; i++) {
            const struct model *m = &models[i];

            if (m->loaded && m->interval_s != 0) {
                next = earlier(next, m->firing_ms - f.asleep_ms);
            }
            if (m->loaded && m->throttled) {
                next = earlier(next, m->last_start_ms + m->throttle_ms);
            }
            if (m->loaded && m->minutes != 0 && zone_heard) {
                int64_t period = m->minutes * 60;
                int64_t due = ((m->seen + zone_offset_now) / period + 1) * period - zone_offset_now;

                next = earlier(next, f.now_ms + (uint64_t)due * 1000 - f.p.clock_realtime_ms(&f));
            }
        }
        CHECK(next > f.now_ms);
        if (next <= f.now_ms) {
            return false;
        }
        f.now_ms = next;
        settle();
        good = compare();
    }
    return good;
}

static void random_load(int i)
{
    struct model *m = &models[i];
    char keys[1024];
    char label[8];
    int used = 0;
    bool fails = below(4) == 0;
    int error;

    memset(m, 0, sizeof(*m));
    m->interval_s = below(3) == 0 ? 1 + below(40) : 0;
    m->minutes = below(3) == 0 ? 1 + below(90) : 0;
    m->watch = below(2) == 0 ? (int)below(PATHS) : -1;
    m->mount = below(3) == 0;
    m->queue = below(4) == 0 ? (int)below(PATHS) : -1;
    m->path = below(4) == 0 ? (int)below(PATHS) : -1;
    m->path_value = below(2) == 0;
    m->other = below(3) == 0 ? (int)below(JOBS) : -1;
    /* "While I am not enabled" ends with the event that would let it start. */
    m->other_value = below(2) == 0 || m->other == i;
    m->after = below(3) == 0;
    m->throttle_ms = (1 + below(12)) * 1000;
#define ADD(...) used += snprintf(keys + used, sizeof(keys) - (size_t)used, __VA_ARGS__)
    ADD("<key>ThrottleInterval</key><integer>%u</integer>", (unsigned)(m->throttle_ms / 1000));
    if (m->interval_s != 0) {
        ADD("<key>StartInterval</key><integer>%u</integer>", m->interval_s);
    }
    if (m->minutes != 0) {
        ADD("<key>StartCalendarInterval</key><array><integer>%u</integer></array>", m->minutes);
    }
    if (m->watch >= 0) {
        ADD("<key>WatchPaths</key><array><string>%s</string></array>", path_names[m->watch]);
    }
    if (m->mount) {
        ADD(ON_MOUNT);
    }
    if (m->queue >= 0) {
        ADD("<key>QueueDirectories</key><array><string>%s</string></array>", path_names[m->queue]);
    }
    ADD("<key>KeepAlive</key><dict><key>AfterInitialDemand</key><%s/>",
        m->after ? "true" : "false");
    if (m->path >= 0) {
        ADD("<key>PathState</key><dict><key>%s</key><%s/></dict>", path_names[m->path],
            m->path_value ? "true" : "false");
    }
    if (m->other >= 0) {
        ADD("<key>OtherJobEnabled</key><dict><key>j%d</key><%s/></dict>", m->other,
            m->other_value ? "true" : "false");
    }
    ADD("</dict>");
#undef ADD
    snprintf(label, sizeof(label), "j%d", i);
    f.fail_at = fails ? f.alloc_calls + 1 + (long)below(120) : 0;
    error = load_in(&rt.system, label, keys, &m->svc);
    f.fail_at = 0;
    CHECK(error == 0 || fails);
    if (error != 0) {
        memset(m, 0, sizeof(*m));
        return;
    }
    if (m->minutes != 0 && calendars() == 0) {
        ahead_most = ahead();
        zone_heard = false;
    }
    m->loaded = true;
    m->firing_ms = continuous() + m->interval_s * 1000u;
    m->seen = wall();
    m->done = INT64_MIN;
}

static void hear(void)
{
    for (size_t i = 0; i < nwatches; i++) {
        struct watch *watch = watches[i];
        struct watch_state state;

        if (watch->kind == WATCH_CONTENT || watch->known) {
            continue;
        }
        memset(&state, 0, sizeof(state));
        state.first = true;
        for (int p = 0; p < PATHS; p++) {
            if (strcmp(path_names[p], watch->path) == 0) {
                state.holds = watch->kind == WATCH_EXISTS ? path_exists[p] : path_full[p];
            }
        }
        watch->known = true;
        watch->stamp[0] = state.holds;
        state.fresh = watch->look != 0;
        watch->look = 0;
        watch->changed(&rt, watch, &state);
    }
    for (int i = 0; i < JOBS; i++) {
        models[i].heard = models[i].loaded;
    }
}

/* Only those that know the path as it was hear of a change. */
static void tell(int p, enum watch_kind kind, bool holds)
{
    struct watch_state state;

    memset(&state, 0, sizeof(state));
    state.holds = holds;
    for (size_t i = 0; i < nwatches; i++) {
        if (watches[i]->known && watches[i]->kind == kind &&
            strcmp(watches[i]->path, path_names[p]) == 0) {
            watches[i]->stamp[0] = holds;
            state.fresh = watches[i]->look != 0;
            watches[i]->look = 0;
            watches[i]->changed(&rt, watches[i], &state);
        }
    }
}

static void set_wall(int64_t by_ms)
{
    int64_t now;

    fake_set_clock(&f, f.p.clock_realtime_ms(&f) + (uint64_t)by_ms);
    now = wall();
    for (int i = 0; i < JOBS; i++) {
        struct model *m = &models[i];

        if (!zone_heard) {
            m->seen = m->seen < now ? m->seen : now;
        }
        else if (ahead_most - ahead() > 3600000) {
            m->done = INT64_MIN;
            m->seen = now;
        }
        else if (now < m->seen) {
            m->seen = now > m->done ? now : m->done;
        }
    }
    if (ahead() > ahead_most || ahead_most - ahead() > 3600000) {
        ahead_most = ahead();
    }
}

/* For one run that is repeated by its number. */
static void trace(unsigned what, int job, int path)
{
    printf("%llu: %u, job %d, path %d:", (unsigned long long)f.now_ms, what, job, path);
    for (int i = 0; i < JOBS; i++) {
        const struct model *m = &models[i];
        const struct service *svc = m->loaded ? m->svc : NULL;

        if (svc != NULL) {
            printf(" [%d %s %llu %s%s%s%s%s]", i, state_name(svc->state),
                   (unsigned long long)svc->starts, manage_because(svc),
                   svc->pending_start ? " pending" : "", svc->demand ? " demand" : "",
                   m->pending ? " m:pending" : "", m->demand ? " m:demand" : "");
        }
    }
    printf("\n");
    for (size_t i = 0; i < f.nlogs; i++) {
        printf("    %s\n", f.logs[i].line);
    }
    f.nlogs = 0;
}

static bool random_step(void)
{
    struct model *m = &models[below(JOBS)];
    int p = (int)below(PATHS);
    unsigned what = below(16);
    /*
     * Sleep, a clock that was set, another zone: launchd sees only the sum of a turn. A job
     * that is enabled starts at once and not in the next turn, and whether it can depends on
     * the moment.
     */
    bool alone = what >= 7 && what <= 12 && what != 11;
    /*
     * The runtime reaps before it looks at conditions: a job that exits in the turn in which
     * its reason goes may start once more. That is not what the model is about.
     */
    unsigned kind = what >= 13 ? 1u : what == 5 || what == 6 ? 0 : 2u;

    if (tracing) {
        trace(what, (int)(m - models), p);
    }
    if (alone || (kind != 0 && together && (kinds | kind) == 3)) {
        settle();
        if (!compare()) {
            return false;
        }
        together = false;
        kinds = 0;
    }
    kinds |= kind;
    switch (what) {
    case 0:
    case 1:
        if (!m->loaded) {
            random_load((int)(m - models));
        }
        break;
    case 2:
        hear();
        break;
    case 3:
        path_exists[p] = !path_exists[p];
        tell(p, WATCH_EXISTS, path_exists[p]);
        break;
    case 4:
        path_full[p] = !path_full[p];
        tell(p, WATCH_NOT_EMPTY, path_full[p]);
        break;
    case 5:
        tell(p, WATCH_CHANGE, false);
        for (int i = 0; i < JOBS; i++) {
            models[i].path_hit |= models[i].heard && models[i].watch == p;
        }
        break;
    case 6:
        fake_mount(&f);
        /* The kernel is asked only while a job wants it. */
        for (int i = 0; i < JOBS; i++) {
            mounted |= models[i].loaded && models[i].mount;
        }
        break;
    case 7:
        if (below(2) == 0) {
            uint64_t ms = (1 + below(200)) * 500;

            fake_sleep(&f, below(4) == 0 ? ms * 100 : ms);
            for (int i = 0; i < JOBS; i++) {
                /* A firing in sleep is missed. */
                while (models[i].interval_s != 0 && models[i].firing_ms < continuous()) {
                    models[i].firing_ms += models[i].interval_s * 1000u;
                }
            }
        }
        break;
    case 8:
        set_wall(((int64_t)below(20000) - 10000) * 500);
        break;
    case 9:
        if (calendars() != 0) {
            static const char *const zones[] = {"0", "1800", "-3600", "bad"};
            static const int offsets[] = {0, 1800, -3600, 0};
            unsigned which = below(4);

            (void)say_zone(zones[which]);
            for (int i = 0; i < JOBS && zone_heard; i++) {
                int64_t now = wall();

                models[i].seen = now > models[i].done ? now : models[i].done;
            }
            zone_offset_now = offsets[which];
            zone_heard = true;
        }
        break;
    case 10:
        if (m->loaded && !m->removing) {
            event(m->svc, m->disabled ? EV_JOB_ENABLE : EV_JOB_DISABLE);
            m->disabled = !m->disabled;
            if (!m->running) {
                m->pending = false;
            }
        }
        break;
    case 11:
        if (m->loaded && !m->removing) {
            event(m->svc, EV_REMOVE);
            if (m->running) {
                m->removing = true;
            }
            else {
                memset(m, 0, sizeof(*m));
            }
        }
        break;
    case 12:
        spawns_fail = !spawns_fail;
        f.spawn_error = spawns_fail ? ENOENT : 0;
        break;
    default:
        if (m->loaded && m->running) {
            fake_exit_child(&f, m->svc->pid, 0);
            model_end(m);
        }
        break;
    }
    /* Some steps come together, before launchd's next turn. */
    if (!alone && below(3) == 0) {
        together = true;
        return true;
    }
    settle();
    if (!compare()) {
        return false;
    }
    together = false;
    kinds = 0;
    return advance(below(4) == 0 ? below(400) * 500 : below(8) * 500);
}

static bool model_run(unsigned run, uint64_t *starts)
{
    int step = 0;

    random_state = run + 1;
    memset(models, 0, sizeof(models));
    memset(path_exists, 0, sizeof(path_exists));
    memset(path_full, 0, sizeof(path_full));
    zone_heard = false;
    zone_offset_now = 0;
    spawns_fail = false;
    together = false;
    kinds = 0;
    mounted = false;
    open_world();
    while (step < STEPS && random_step()) {
        step++;
    }
    if (step != STEPS) {
        printf("demand: the model does not agree in run %u, step %d\n", run, step);
    }
    for (int i = 0; i < JOBS; i++) {
        *starts += models[i].starts;
    }
    close_world();
    return step == STEPS;
}

static void test_model(void)
{
    uint64_t starts = 0;
    unsigned run = 0;

    while (run < RUNS && model_run(run, &starts)) {
        run++;
    }
    printf("demand: the model agrees in %u of %u runs of %u steps; %llu starts\n", run, RUNS, STEPS,
           (unsigned long long)starts);
}

int main(int argc, char **argv)
{
    if (argc > 1) {
        uint64_t starts = 0;

        tracing = true;
        return model_run((unsigned)atoi(argv[1]), &starts) ? 0 : 1;
    }
    test_parse();
    test_parse_limits();
    test_parse_fuzz();
    test_load_is_whole();
    test_cycles();
    test_user_domain();
    test_interval();
    test_interval_at_exit();
    test_calendar();
    test_calendar_clock();
    test_zone();
    test_watch_paths();
    test_mounts();
    test_queue();
    test_queue_after_the_end();
    test_waiting();
    test_ready();
    test_failed_start();
    test_failed_set_up();
    test_enable_while_held();
    test_path_state();
    test_other_jobs();
    test_after_initial_demand();
    test_together();
    test_many();
    test_model();
    printf("demand: %d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
