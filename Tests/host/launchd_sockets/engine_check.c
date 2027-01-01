/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The sockets of loaded jobs (sockets.c) in the whole runtime, over the fake platform: the
 * tests are launchd_sockets and the clock.
 */

#include "check.h"
#include "fake_platform.h"
#include "manage.h"
#include "sockets_wire.h"
#include "usage.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>

#define EXITED(code) (((code) & 0xff) << 8)

static struct fake_platform f;
static struct runtime rt;
static struct sockets_request request;

/* The rights that stand for descriptors. */
#define FILEPORT 0x70000000u
static long fileports;
static long fail_fileport_at; /* counted down */
static void (*real_release)(void *ctx, bootstrap_port_t send);

static int make_fileport(void *ctx, int descriptor, bootstrap_port_t *port)
{
    (void)ctx;
    if (fail_fileport_at > 0 && --fail_fileport_at == 0) {
        return ENOMEM;
    }
    fileports++;
    *port = FILEPORT + (bootstrap_port_t)descriptor;
    return 0;
}

static void release_send(void *ctx, bootstrap_port_t send)
{
    if (send >= FILEPORT) {
        fileports--;
    }
    else {
        real_release(ctx, send);
    }
}

static void answered(struct service_waiter *waiter, int error, pid_t pid)
{
    (void)waiter;
    (void)error;
    (void)pid;
}

static void turn(void)
{
    runtime_turn(&rt, 0);
}

static void turns(int count)
{
    while (count-- > 0) {
        turn();
    }
}

static void pass(uint64_t ms)
{
    f.now_ms += ms;
    turns(3);
}

static void open_world(void)
{
    fake_platform_init(&f);
    f.now_ms = 1000;
    CHECK_INT(runtime_init(&rt, &f.p, NULL, 0), 0);
    CHECK_INT(runtime_load(&rt), 0);
    real_release = f.p.bootstrap_port_release_send;
    f.p.bootstrap_port_release_send = release_send;
    f.p.socket_port = make_fileport;
}

static void close_world(void)
{
    runtime_free(&rt);
    CHECK_INT(f.live, 0);
    CHECK_INT(f.ndescriptors, 0);
    CHECK_INT(fake_live_ports(&f), 0);
    CHECK_INT(fileports, 0);
    CHECK_INT(fake_bad_releases(&f), 0);
    for (size_t i = 0; i < f.nhelpers; i++) {
        CHECK(!f.helpers[i].open);
    }
    fake_platform_free(&f);
}

static struct domain *domain_of(uid_t uid)
{
    static struct service_waiter waiters[64];
    static size_t next;
    struct service_waiter *waiter = &waiters[next++ % 64];
    struct target target;
    char text[32];

    if (uid == 0) {
        return &rt.system;
    }
    snprintf(text, sizeof(text), "user/%u", (unsigned)uid);
    CHECK_INT(target_parse(text, &target), 0);
    if (manage_find_domain(&rt, &target) == NULL) {
        memset(waiter, 0, sizeof(*waiter));
        waiter->done = answered;
        CHECK_INT(manage_create_domain(&rt, &target, waiter), 0);
        turn();
        fake_state_end(&f, ENOENT, NULL);
        turn();
    }
    return manage_find_domain(&rt, &target);
}

static int try_load(uid_t uid, const char *label, const char *keys, const char *sockets,
                    struct service **svc)
{
    static char text[16384];
    const char *why = NULL;

    *svc = NULL;
    snprintf(text, sizeof(text),
             "<plist><dict><key>ProgramArguments</key><array><string>/bin/job</string></array>"
             "<key>Label</key><string>%s</string><key>LimitLoadToSessionType</key><array>"
             "<string>System</string><string>Aqua</string><string>Background</string></array>"
             "%s<key>Sockets</key><dict>%s</dict></dict></plist>",
             label, keys, sockets);
    return manage_load(&rt, domain_of(uid), (const unsigned char *)text, strlen(text), false, svc,
                       &why);
}

static struct service *load(uid_t uid, const char *label, const char *keys, const char *sockets)
{
    struct service *svc;

    CHECK_INT(try_load(uid, label, keys, sockets, &svc), 0);
    return svc;
}

static void unload(struct service *svc)
{
    (void)runtime_event(&rt, svc, EV_REMOVE, NULL);
}

#define NOW "<key>RunAtLoad</key><true/>"
#define PORT(name, port)                                                                           \
    "<key>" name "</key><dict><key>SockFamily</key><string>IPv4</string>"                          \
    "<key>SockServiceName</key><integer>" port "</integer></dict>"
#define HOST(name, host)                                                                           \
    "<key>" name "</key><dict><key>SockFamily</key><string>IPv4</string>"                          \
    "<key>SockNodeName</key><string>" host "</string></dict>"
#define PATH(name, path)                                                                           \
    "<key>" name "</key><dict><key>SockPathName</key><string>" path "</string></dict>"
#define BOTH(name) "<key>" name "</key><dict/>"

/* The program that was started last, with its request read. */
static struct fake_helper *program(void)
{
    struct fake_helper *h = f.nhelpers != 0 ? &f.helpers[f.nhelpers - 1] : NULL;

    memset(&request, 0, sizeof(request));
    CHECK(h != NULL && strcmp(h->name, SOCKETS_PROGRAM) == 0);
    if (h != NULL) {
        CHECK(sockets_request_decode(h->sent, h->nsent, &request));
    }
    return h;
}

static void say(struct fake_helper *h, uint32_t id, int error, size_t descriptors)
{
    const struct socket_answer answer = {id, error, 5, 1000 + id};
    unsigned char bytes[SOCKETS_ANSWER_BYTES];

    /* The fake does not know which bytes a descriptor came with. */
    if (h->nsaid != 0) {
        turn();
    }
    if (!h->open) {
        return; /* Nobody hears it. */
    }
    socket_answer_encode(&answer, bytes);
    fake_helper_says(&f, h, bytes, sizeof(bytes), descriptors);
}

/* The program makes everything and ends. */
static void make_all(struct fake_helper *h)
{
    struct sockets_request r;

    CHECK(sockets_request_decode(h->sent, h->nsent, &r));
    if (r.kind == SOCKETS_MAKE) {
        for (size_t i = 0; i < r.count; i++) {
            say(h, r.entries[i].id, 0, 1);
            turn();
        }
    }
    fake_helper_ends(&f, h, EXITED(0));
    turns(2);
}

/* A job with everything made. */
static struct service *serve(uid_t uid, const char *label, const char *keys, const char *sockets)
{
    struct service *svc = load(uid, label, keys, sockets);

    turn();
    make_all(program());
    return svc;
}

static size_t made(const struct service *svc, size_t index, int *error)
{
    const char *name;
    size_t count = 0;
    int ignored;

    return sockets_describe(svc, index, &name, &count, error != NULL ? error : &ignored) ? count
                                                                                         : 999;
}

static size_t watched(void)
{
    size_t count = 0;

    for (size_t i = 0; i < FAKE_MAX_DESCRIPTORS; i++) {
        count += f.socket_watches[i] != 0;
    }
    return count;
}

/* The nth descriptor that is open. */
static int nth_descriptor(size_t n)
{
    for (size_t i = 0; i < FAKE_MAX_DESCRIPTORS; i++) {
        if (f.descriptors[i] && n-- == 0) {
            return FAKE_FIRST_DESCRIPTOR + (int)i;
        }
    }
    return -1;
}

static int activate(pid_t pid, const char *name, size_t *count)
{
    uint64_t got[JOB_SOCKETS_MAX];
    int error = sockets_activate(&rt, pid, name, got, count);

    for (size_t i = 0; i < *count; i++) {
        f.p.bootstrap_port_release_send(f.p.ctx, got[i]);
    }
    return error;
}

/* ---- the first attempt ---- */

static void test_first_start(void)
{
    struct fake_helper *h;
    struct service *svc;

    open_world();
    svc = load(0, "job", NOW, PORT("web", "80") PATH("path", "/var/run/a"));
    /* Nothing within the load, and the job waits. */
    CHECK_INT(f.nhelpers, 0);
    CHECK(svc->state == STATE_WAITING && !sockets_ready(svc));
    turn();
    CHECK_INT(f.nhelpers, 1);
    h = program();
    CHECK_INT(h->uid, 0);
    CHECK(request.kind == SOCKETS_MAKE && request.count == 2);
    CHECK(strcmp(request.entries[0].service, "80") == 0 &&
          strcmp(request.entries[1].path, "/var/run/a") == 0);
    CHECK_INT(f.spawn_calls, 0);
    say(h, request.entries[1].id, 0, 1);
    pass(1000);
    CHECK(f.spawn_calls == 0 && !sockets_ready(svc));
    say(h, request.entries[0].id, 0, 1);
    turns(2);
    CHECK(sockets_ready(svc) && svc->state == STATE_RUNNING);
    CHECK_INT(f.spawn_calls, 1);
    CHECK_INT(f.ndescriptors, 2);
    CHECK(made(svc, 0, NULL) == 1 && made(svc, 1, NULL) == 1 && made(svc, 2, NULL) == 999);
    fake_helper_ends(&f, h, EXITED(0));
    pass(200000);
    CHECK_INT(f.nhelpers, 1);
    CHECK_INT(fake_kill_count(&f, SIGKILL, false), 0);
    CHECK_INT(f.dropped_logs + fake_log_count_with(&f, "no job"), 0);
    /* One without the key has nothing to wait for. */
    CHECK(sockets_ready(load(0, "other", "", "")));
    close_world();
}

/* An account of a user has its own program. */
static void test_user(void)
{
    struct service *svc;

    open_world();
    svc = load(501, "job", "", PORT("a", "8080"));
    turn();
    CHECK_INT(program()->uid, 501);
    make_all(program());
    CHECK_INT(made(svc, 0, NULL), 1);
    CHECK_INT(usage_find(&rt, 501)->descriptors, 1);
    unload(svc);
    CHECK_INT(f.ndescriptors, 0);
    close_world();
}

static void test_disabled(void)
{
    struct service *svc;

    open_world();
    svc = load(0, "job", NOW "<key>Disabled</key><true/>", PORT("a", "80"));
    pass(100000);
    CHECK_INT(f.nhelpers, 0);
    (void)runtime_event(&rt, svc, EV_JOB_ENABLE, NULL);
    turns(2);
    CHECK_INT(f.nhelpers, 1);
    CHECK_INT(f.spawn_calls, 0);
    make_all(program());
    CHECK_INT(f.spawn_calls, 1);
    close_world();

    /* Disabled between the load and the program, and between two attempts. */
    open_world();
    svc = load(0, "job", "", PORT("a", "80"));
    (void)runtime_event(&rt, svc, EV_JOB_DISABLE, NULL);
    pass(100000);
    CHECK_INT(f.nhelpers, 0);
    (void)runtime_event(&rt, svc, EV_JOB_ENABLE, NULL);
    turns(2);
    CHECK_INT(f.nhelpers, 1);
    say(program(), 0, EADDRINUSE, 0);
    turns(2);
    fake_helper_ends(&f, program(), EXITED(0));
    turns(2);
    (void)runtime_event(&rt, svc, EV_JOB_DISABLE, NULL);
    pass(100000);
    fake_mount(&f);
    turns(3);
    CHECK_INT(f.nhelpers, 1);
    (void)runtime_event(&rt, svc, EV_JOB_ENABLE, NULL);
    turns(2);
    CHECK_INT(f.nhelpers, 2);
    make_all(program());
    CHECK_INT(made(svc, 0, NULL), 1);
    close_world();
}

/* ---- families ---- */

static void test_families(void)
{
    struct fake_helper *h;
    struct service *svc;
    int error;

    open_world();
    svc = load(0, "job", NOW, BOTH("a"));
    turn();
    h = program();
    CHECK(request.count == 2 && request.entries[0].family == SOCKET_IPV4 &&
          request.entries[1].family == SOCKET_IPV6);
    say(h, 1, EAFNOSUPPORT, 0);
    say(h, 0, 0, 1);
    turns(2);
    fake_helper_ends(&f, h, EXITED(0));
    /* The machine has no IPv6: nothing to try again, and no word in the log. */
    pass(200000);
    CHECK_INT(f.nhelpers, 1);
    CHECK(made(svc, 0, &error) == 1 && error == 0);
    CHECK_INT(fake_log_count_with(&f, "cannot make"), 0);

    /* With neither there is no socket. */
    svc = load(0, "none", NOW, BOTH("a"));
    turn();
    h = program();
    say(h, 0, EAFNOSUPPORT, 0);
    say(h, 1, EAFNOSUPPORT, 0);
    fake_helper_ends(&f, h, EXITED(0));
    turns(2);
    CHECK(svc->state == STATE_RUNNING && made(svc, 0, &error) == 0 && error == EAFNOSUPPORT);
    pass(1000);
    CHECK_INT(f.nhelpers, 3);
    close_world();
}

/* ---- trying again ---- */

static void test_again(void)
{
    static const unsigned pauses[] = {1, 2, 4, 8, 16, 32, 60, 60, 60};
    struct service *svc;
    struct fake_helper *h;
    size_t count;
    int error;

    open_world();
    svc = load(0, "job", NOW, PORT("good", "1") PORT("bad", "2"));
    turn();
    h = program();
    say(h, 0, 0, 1);
    say(h, 1, EADDRINUSE, 0);
    fake_helper_ends(&f, h, EXITED(0));
    turns(2);
    /* The job starts without it. */
    CHECK_INT(svc->state, STATE_RUNNING);
    CHECK_INT(activate(svc->pid, "bad", &count), ENOENT);
    for (size_t i = 0; i < sizeof(pauses) / sizeof(pauses[0]); i++) {
        size_t before = f.nhelpers;

        pass(pauses[i] * 1000u - 1);
        CHECK_INT(f.nhelpers, before);
        pass(1);
        CHECK_INT(f.nhelpers, before + 1);
        h = program();
        CHECK(request.count == 1 && request.entries[0].id == 1);
        say(h, 1, i == 3 ? EACCES : EADDRINUSE, 0);
        fake_helper_ends(&f, h, EXITED(0));
        turns(2);
        CHECK(made(svc, 1, &error) == 0 && error == (i == 3 ? EACCES : EADDRINUSE));
    }
    /* Each error is logged when it is a new one. */
    CHECK_INT(fake_log_count_with(&f, "cannot make"), 3);
    pass(60000);
    make_all(program());
    /* The running process gets what came late. */
    CHECK(activate(svc->pid, "bad", &count) == 0 && count == 1);
    count = f.nhelpers;
    pass(300000);
    CHECK_INT(f.nhelpers, count);
    close_world();
}

static void test_mounted(void)
{
    struct service *good;
    struct service *bad;
    struct fake_helper *h;

    open_world();
    good = serve(0, "good", "", PATH("a", "/a"));
    CHECK(!f.mounts_watched);
    bad = load(0, "bad", "", PATH("a", "/Volumes/x/a"));
    turn();
    h = program();
    say(h, 0, ENOENT, 0);
    fake_helper_ends(&f, h, EXITED(0));
    turns(2);
    CHECK(f.mounts_watched);
    fake_mount(&f);
    turns(3);
    CHECK_INT(f.nhelpers, 3);
    h = program();
    CHECK(strcmp(request.entries[0].path, "/Volumes/x/a") == 0);
    /* One that comes meanwhile counts, too: the pause begins again. */
    fake_mount(&f);
    turns(2);
    say(h, 0, ENOENT, 0);
    fake_helper_ends(&f, h, EXITED(0));
    turns(2);
    pass(1000);
    CHECK_INT(f.nhelpers, 4);
    make_all(program());
    CHECK(made(good, 0, NULL) == 1 && made(bad, 0, NULL) == 1);
    CHECK(!f.mounts_watched);
    fake_mount(&f);
    turns(3);
    CHECK_INT(f.nhelpers, 4);
    close_world();
}

static void test_shortage(void)
{
    struct service *svc;

    open_world();
    /* No process: the start waits, as it would without sockets. */
    svc = load(0, "job", NOW, PORT("a", "1"));
    f.helper_error = EAGAIN;
    turns(3);
    CHECK(f.nhelpers == 0 && !sockets_ready(svc));
    pass(999);
    CHECK_INT(f.nhelpers, 0);
    pass(1);
    CHECK_INT(f.nhelpers, 1);
    make_all(program());
    CHECK_INT(svc->state, STATE_RUNNING);
    /* No program: there is nothing to wait for. */
    svc = load(0, "other", NOW, PORT("a", "1"));
    f.helper_error = ENOENT;
    turns(3);
    CHECK_INT(svc->state, STATE_RUNNING);
    pass(1000);
    CHECK_INT(f.nhelpers, 2);
    close_world();
}

static int start_nothing(void *ctx, const char *name, uid_t uid, int *channel, pid_t *pid)
{
    (void)ctx;
    (void)name;
    (void)uid;
    (void)channel;
    (void)pid;
    return ENOENT;
}

/* Many jobs without a program do not hold up the loop. */
static void test_no_program(void)
{
    struct service *svc[40];
    char label[16];
    size_t ready = 0;

    open_world();
    for (int i = 0; i < 40; i++) {
        snprintf(label, sizeof(label), "job%d", i);
        svc[i] = load(0, label, "", PORT("a", "1"));
    }
    f.p.helper_start = start_nothing;
    for (int round = 0; round < 6 && ready < 40; round++) {
        size_t before = ready;

        turn();
        f.now_ms++;
        ready = 0;
        for (int i = 0; i < 40; i++) {
            ready += sockets_ready(svc[i]);
        }
        CHECK(ready > before && ready - before <= 16);
        CHECK_INT(f.nhelpers, 0);
    }
    CHECK_INT(ready, 40);
    close_world();
}

/* ---- a program that is slow or dies ---- */

static void test_slow(void)
{
    struct fake_helper *h;
    struct service *svc;
    int error;

    open_world();
    svc = load(0, "job", NOW, HOST("a", "slow") HOST("b", "good") PORT("c", "1"));
    turn();
    h = program();
    /* What waits for nothing goes first. */
    CHECK(request.entries[0].id == 2 && request.entries[1].id == 0 && request.entries[2].id == 1);
    say(h, 2, 0, 1);
    pass(29999);
    CHECK(!sockets_ready(svc) && fake_kill_count(&f, SIGKILL, false) == 0);
    pass(1);
    CHECK_INT(fake_kill_count(&f, SIGKILL, false), 1);
    CHECK_INT(svc->state, STATE_RUNNING);
    CHECK(made(svc, 0, &error) == 0 && error == ETIMEDOUT);
    CHECK_INT(made(svc, 2, NULL), 1);
    /* Not before its end was seen. */
    pass(1500);
    CHECK_INT(f.nhelpers, 1);
    fake_helper_ends(&f, h, SIGKILL);
    turns(3);
    CHECK_INT(f.nhelpers, 2);
    /* The slow one does not hold up the other one again. */
    (void)program();
    CHECK(request.count == 2 && request.entries[0].id == 1 && request.entries[1].id == 0);
    close_world();
}

/* What is there already counts when the time is over. */
static void test_last_moment(void)
{
    struct service *svc;

    open_world();
    svc = load(0, "job", "", PORT("a", "1"));
    turn();
    say(program(), 0, 0, 1);
    f.now_ms += 30000;
    turn();
    CHECK_INT(made(svc, 0, NULL), 1);
    close_world();
}

/* A process that cannot be killed waits for a dead disk. The jobs of its user do not. */
static void test_stuck(void)
{
    struct service *first;
    struct service *second;
    struct service *third;
    struct fake_helper *h;

    open_world();
    first = load(501, "first", NOW, PATH("a", "/dead/a"));
    second = load(501, "second", NOW, PORT("a", "1"));
    turn();
    h = program();
    pass(30000);
    CHECK(sockets_ready(first) && !sockets_ready(second));
    pass(5000);
    CHECK_INT(second->state, STATE_RUNNING);
    CHECK_INT(f.nhelpers, 1);
    third = load(501, "third", NOW, PORT("a", "1"));
    turns(2);
    CHECK_INT(third->state, STATE_RUNNING);
    unload(third);
    /* It takes no place of the others. */
    for (uid_t uid = 600; uid < 607; uid++) {
        (void)load(uid, "job", "", PORT("a", "1"));
    }
    turn();
    CHECK_INT(f.nhelpers, 8);
    /* When it is gone after all, everything is made. */
    fake_helper_ends(&f, h, SIGKILL);
    for (int i = 0; i < 12; i++) {
        pass(60000);
        for (size_t k = 0; k < f.nhelpers; k++) {
            if (f.helpers[k].open && !f.helpers[k].ended) {
                make_all(&f.helpers[k]);
            }
        }
    }
    CHECK(made(first, 0, NULL) == 1 && made(second, 0, NULL) == 1);
    close_world();
}

/* It ends after any number of bytes, reaped before or after its last words are read. */
static void test_dies(void)
{
    for (size_t bytes = 0; bytes <= 3 * SOCKETS_ANSWER_BYTES; bytes++) {
        for (int at_once = 0; at_once < 2; at_once++) {
            struct service *svc;
            struct fake_helper *h;
            unsigned char text[3 * SOCKETS_ANSWER_BYTES];
            size_t whole = bytes / SOCKETS_ANSWER_BYTES;

            open_world();
            svc = load(0, "job", NOW, PORT("a", "1") PATH("b", "/b") PORT("c", "3"));
            turn();
            h = program();
            for (uint32_t i = 0; i < 3; i++) {
                const struct socket_answer answer = {request.entries[i].id, 0, 5, 1000};

                socket_answer_encode(&answer, text + i * SOCKETS_ANSWER_BYTES);
            }
            for (size_t i = 0; i < 3 && i * SOCKETS_ANSWER_BYTES < bytes; i++) {
                size_t left = bytes - i * SOCKETS_ANSWER_BYTES;

                fake_helper_says(&f, h, text + i * SOCKETS_ANSWER_BYTES,
                                 left < SOCKETS_ANSWER_BYTES ? left : SOCKETS_ANSWER_BYTES, 1);
                if (!at_once || left > SOCKETS_ANSWER_BYTES) {
                    turn();
                }
            }
            fake_helper_ends(&f, h, SIGKILL);
            turns(3);
            CHECK_INT(svc->state, STATE_RUNNING);
            CHECK_INT(f.ndescriptors, whole);
            CHECK_INT(made(svc, 0, NULL) + made(svc, 1, NULL) + made(svc, 2, NULL), whole);
            CHECK(!h->open);
            pass(1000);
            CHECK_INT(f.nhelpers, whole == 3 ? 1 : 2);
            if (whole < 3) {
                (void)program();
                CHECK_INT(request.count, 3 - whole);
                CHECK(bytes < SOCKETS_ANSWER_BYTES || request.entries[0].id != 0);
            }
            close_world();
        }
    }
}

/* ---- what a program may not say ---- */

static void expect_nonsense(struct service *svc, struct fake_helper *h, size_t kept)
{
    turns(2);
    CHECK(!h->open);
    CHECK_INT(fake_kill_count(&f, SIGKILL, false), 1);
    CHECK_INT(f.ndescriptors, kept);
    CHECK(sockets_ready(svc));
    fake_helper_ends(&f, h, SIGKILL);
    turns(2);
    close_world();
}

static void test_nonsense(void)
{
    struct service *svc;
    struct fake_helper *h;

#define BEGIN()                                                                                    \
    open_world();                                                                                  \
    svc = load(0, "job", "", PORT("a", "1") PORT("b", "2"));                                       \
    turn();                                                                                        \
    h = program()

    BEGIN();
    say(h, 2, 0, 1); /* not asked for */
    expect_nonsense(svc, h, 0);
    BEGIN();
    say(h, UINT32_MAX, 0, 1);
    expect_nonsense(svc, h, 0);
    BEGIN();
    say(h, 0, 0, 1); /* twice */
    turn();
    say(h, 0, 0, 1);
    expect_nonsense(svc, h, 1);
    BEGIN();
    fake_helper_says(&f, h, "no answer of any kind, longer than one", 38, 2);
    expect_nonsense(svc, h, 0);
    BEGIN();
    say(h, 0, 0, 1); /* too many descriptors */
    say(h, 1, 0, 2);
    expect_nonsense(svc, h, 1);
    BEGIN();
    say(h, 0, EACCES, 1); /* one for a failure */
    expect_nonsense(svc, h, 0);
    BEGIN();
    fake_helper_says(&f, h, "s", 1, 1); /* two in the parts of one answer */
    turn();
    fake_helper_says(&f, h, "s", 1, 1);
    expect_nonsense(svc, h, 0);
    BEGIN();
    fake_helper_says(&f, h, "s", 1, 64);
    expect_nonsense(svc, h, 0);

    /* One without its descriptor: launchd had no room for it. */
    BEGIN();
    say(h, 0, 0, 0);
    say(h, 1, 0, 1);
    turns(2);
    {
        int error;

        CHECK(made(svc, 0, &error) == 0 && error == EMFILE);
        CHECK_INT(made(svc, 1, NULL), 1);
    }
    CHECK_INT(f.ndescriptors, 1);
    close_world();

    /* After the end of the talk nothing arrives, and the program is ended if need be. */
    BEGIN();
    say(h, 0, 0, 1);
    say(h, 1, 0, 1);
    turns(2);
    CHECK(!h->open);
    pass(30000);
    CHECK_INT(fake_kill_count(&f, SIGKILL, false), 1);
    CHECK_INT(f.ndescriptors, 2);
    close_world();
#undef BEGIN
}

/* A channel that takes the request in parts. */
static size_t takes;
static int (*real_start)(void *ctx, const char *name, uid_t uid, int *channel, pid_t *pid);

static int start_narrow(void *ctx, const char *name, uid_t uid, int *channel, pid_t *pid)
{
    int error = real_start(ctx, name, uid, channel, pid);

    if (error == 0) {
        f.helpers[*channel - 1].takes = takes;
    }
    return error;
}

static void test_narrow(void)
{
    for (takes = 0; takes < 100; takes += 7) {
        struct service *svc;
        struct fake_helper *h;

        open_world();
        real_start = f.p.helper_start;
        f.p.helper_start = start_narrow;
        svc = load(0, "job", "", PORT("a", "1") PORT("b", "2"));
        turn();
        h = &f.helpers[0];
        for (int i = 0; i < 200 && h->nsent < 8 + 2 * SOCKETS_ENTRY_BYTES + 2; i++) {
            h->takes = 1;
            CHECK(sockets_helper_ready(&rt, 1, f.now_ms));
        }
        make_all(program());
        CHECK_INT(made(svc, 1, NULL), 1);
        CHECK(!sockets_helper_ready(&rt, 1, f.now_ms) && !sockets_helper_ready(&rt, 9, f.now_ms));
        close_world();
    }
}

/* ---- turns and limits ---- */

static void test_turns(void)
{
    char label[16];
    size_t root = 0;

    open_world();
    for (uid_t uid = 501; uid <= 510; uid++) {
        for (int i = 0; i < 3; i++) {
            snprintf(label, sizeof(label), "job%d", i);
            (void)load(uid, label, "", PORT("a", "1"));
        }
    }
    turns(3);
    /* One for each user, and the last place is not for them. */
    CHECK_INT(f.nhelpers, 7);
    for (size_t i = 0; i < 7; i++) {
        CHECK_INT(f.helpers[i].uid, 501 + i);
    }
    (void)load(0, "job", "", PORT("a", "1"));
    (void)load(0, "job2", "", PORT("a", "1"));
    turns(3);
    CHECK_INT(f.nhelpers, 8);
    CHECK_INT(f.helpers[7].uid, 0);
    /* The three that wait come before the second job of anybody. */
    for (size_t i = 0; i < 32; i++) {
        size_t running = 0;

        CHECK(i < f.nhelpers);
        for (size_t k = i; k < f.nhelpers; k++) {
            running += f.helpers[k].uid != 0;
            for (size_t m = k + 1; m < f.nhelpers; m++) {
                CHECK(f.helpers[k].uid != f.helpers[m].uid);
            }
        }
        CHECK(running <= 7 && f.nhelpers - i <= 8);
        root += f.helpers[i].uid == 0;
        make_all(&f.helpers[i]);
    }
    CHECK_INT(root, 2);
    CHECK_INT(f.nhelpers, 32);
    CHECK(f.helpers[8].uid == 508 && f.helpers[9].uid == 509 && f.helpers[10].uid == 510);
    CHECK_INT(f.ndescriptors, 32);
    close_world();
}

static const char *many_sockets(size_t count, const char *each)
{
    static char text[12000];
    size_t at = (size_t)snprintf(text, sizeof(text), "<key>m</key><array>");

    while (count-- > 0) {
        at += (size_t)snprintf(text + at, sizeof(text) - at, "%s", each);
    }
    snprintf(text + at, sizeof(text) - at, "</array>");
    return text;
}

#define ONE_PORT "<dict><key>SockFamily</key><string>IPv4</string></dict>"

static void test_limits(void)
{
    struct service *svc[5];
    char label[16];
    int error;

    /* A job. */
    open_world();
    svc[0] = load(0, "job", "", many_sockets(40, "<dict/>"));
    turn();
    make_all(program());
    CHECK_INT(request.count, 64);
    CHECK_INT(made(svc[0], 0, &error), 64);
    CHECK_INT(error, EMFILE);
    pass(1000);
    /* Nothing is asked for that has no room. */
    CHECK_INT(f.nhelpers, 1);
    close_world();

    /* A user. */
    open_world();
    for (int i = 0; i < 5; i++) {
        snprintf(label, sizeof(label), "job%d", i);
        svc[i] = load(501, label, "", many_sockets(60, ONE_PORT));
        turn();
        make_all(program());
        CHECK_INT(made(svc[i], 0, NULL), i < 4 ? 60 : 16);
    }
    CHECK_INT(usage_find(&rt, 501)->descriptors, USER_SOCKETS_MAX);
    CHECK_INT(made(serve(502, "job", "", PORT("a", "1")), 0, NULL), 1);
    CHECK_INT(made(serve(0, "job", "", PORT("a", "1")), 0, NULL), 1);
    /* There is room again. */
    unload(svc[0]);
    pass(1000);
    make_all(program());
    CHECK_INT(made(svc[4], 0, NULL), 60);
    close_world();

    /* All of them together. */
    open_world();
    for (int i = 0; i < 64; i++) {
        snprintf(label, sizeof(label), "job%d", i);
        svc[i % 5] = serve(0, label, "", many_sockets(64, ONE_PORT));
    }
    CHECK_INT(f.ndescriptors, SOCKETS_MAX);
    svc[1] = load(0, "one more", NOW, PORT("a", "1"));
    turns(3);
    CHECK(made(svc[1], 0, &error) == 0 && error == EMFILE && svc[1]->state == STATE_RUNNING);
    CHECK_INT(f.nhelpers, 64);
    close_world();
}

/* ---- the end of a job ---- */

static void test_unload(void)
{
    struct service *svc;
    struct fake_helper *h;

    /* Only a path needs the program again. */
    open_world();
    svc = serve(0, "job", "", PORT("a", "1") PATH("b", "/x/b") PATH("c", "/x/c"));
    unload(svc);
    CHECK_INT(f.ndescriptors, 0);
    turn();
    CHECK_INT(f.nhelpers, 2);
    h = program();
    CHECK(request.kind == SOCKETS_REMOVE && request.count == 2);
    CHECK(strcmp(request.entries[0].path, "/x/b") == 0 && request.entries[0].device == 5 &&
          request.entries[0].inode == 1001);
    fake_helper_ends(&f, h, EXITED(0));
    pass(100000);
    CHECK_INT(f.nhelpers, 2);
    unload(serve(0, "job", "", PORT("a", "1")));
    turns(3);
    CHECK_INT(f.nhelpers, 3);

    /* One that is connected to somebody's path leaves it alone. */
    unload(serve(0, "job", "",
                 "<key>a</key><dict><key>SockPathName</key><string>/x</string>"
                 "<key>SockPassive</key><false/></dict>"));
    turns(3);
    CHECK_INT(f.nhelpers, 4);

    /* It is loaded again at once: first the old path goes, then the new one is made. */
    svc = serve(0, "job", "", PATH("b", "/x/b"));
    unload(svc);
    svc = load(0, "job", NOW, PATH("b", "/x/b"));
    turn();
    h = program();
    CHECK_INT(request.kind, SOCKETS_REMOVE);
    fake_helper_says(&f, h, "?", 1, 1); /* there is nothing to answer */
    turns(2);
    CHECK_INT(f.ndescriptors, 0);
    fake_helper_ends(&f, h, SIGKILL);
    turns(3);
    h = program();
    CHECK_INT(request.kind, SOCKETS_MAKE);
    make_all(h);
    CHECK_INT(svc->state, STATE_RUNNING);
    close_world();
}

static void test_unload_early(void)
{
    struct service *svc;
    struct fake_helper *h;

    /* Before the program is started. */
    open_world();
    unload(load(0, "job", NOW, PATH("a", "/a")));
    turns(3);
    CHECK_INT(f.nhelpers, 0);

    /* While it runs: what it made is closed, and its path removed. */
    svc = load(0, "job", NOW, PATH("a", "/a") PATH("b", "/b") PORT("c", "1"));
    turn();
    h = program();
    say(h, 0, 0, 1);
    turn();
    unload(svc);
    CHECK_INT(f.ndescriptors, 0);
    svc = load(0, "job", NOW, PATH("a", "/a"));
    say(h, 2, 0, 1);
    turn();
    CHECK_INT(f.ndescriptors, 0);
    say(h, 1, EACCES, 0);
    turn();
    fake_helper_ends(&f, h, EXITED(0));
    turns(3);
    CHECK_INT(f.nhelpers, 2);
    h = program();
    CHECK(request.kind == SOCKETS_REMOVE && request.count == 1 &&
          strcmp(request.entries[0].path, "/a") == 0);
    fake_helper_ends(&f, h, EXITED(0));
    turns(3);
    (void)program();
    CHECK_INT(request.kind, SOCKETS_MAKE);
    make_all(program());
    CHECK_INT(svc->state, STATE_RUNNING);

    /* Without a path nobody waits for the rest. */
    svc = load(0, "slow", "", HOST("a", "slow"));
    turn();
    h = program();
    unload(svc);
    CHECK_INT(fake_kill_count(&f, SIGKILL, false), 1);
    CHECK(!h->open);
    fake_helper_ends(&f, h, SIGKILL);
    turns(2);
    close_world();
}

static void test_stop(void)
{
    struct service *svc;
    struct fake_helper *h;

    for (int step = 0; step < 4; step++) {
        open_world();
        svc = serve(0, "made", "", PORT("a", "1") PATH("b", "/b"));
        CHECK_INT(watched(), 2);
        if (step == 1) {
            unload(svc); /* its path waits for the program */
        }
        if (step >= 2) {
            (void)load(0, "job", NOW, PATH("a", "/a"));
            (void)load(0, "job2", NOW, PATH("a", "/a2"));
        }
        if (step == 3) {
            turn();
        }
        h = &f.helpers[f.nhelpers - 1];
        fake_add_signal(&f, SIGTERM);
        turns(3);
        CHECK_INT(watched(), 0);
        CHECK_INT(fake_kill_count(&f, SIGKILL, false), step == 3 ? 1 : 0);
        if (step == 3) {
            CHECK(!h->open);
            fake_helper_ends(&f, h, SIGKILL);
        }
        pass(100000);
        CHECK_INT(f.nhelpers, step == 3 ? 2 : 1);
        CHECK_INT(f.spawn_calls, 0);
        CHECK_INT(fake_log_count_with(&f, "no job"), 0);
        close_world();
    }
}

/* launchd ends in the middle of it. */
static void test_free(void)
{
    for (int step = 0; step < 5; step++) {
        struct service *svc;

        open_world();
        svc = load(501, "job", "", PATH("a", "/a") PORT("b", "1"));
        (void)load(501, "next", "", PATH("a", "/a"));
        if (step > 0) {
            turn();
            say(program(), 0, 0, 1);
        }
        if (step > 1) {
            turn();
        }
        if (step > 2) {
            unload(svc);
        }
        if (step > 3) {
            say(&f.helpers[0], 1, 0, 1);
            turn();
        }
        close_world();
    }
}

/* ---- what starts a job ---- */

static void test_connection(void)
{
    struct service *svc;
    int fd;
    size_t count;

    open_world();
    svc = serve(0, "job", "", PORT("a", "1") PORT("b", "2"));
    CHECK_INT(watched(), 2);
    fd = nth_descriptor(1);
    CHECK_INT(f.socket_watches[1], svc->id);
    fake_socket_readable(&f, fd, true);
    turns(2);
    CHECK_INT(f.spawn_calls, 1);
    CHECK_INT(svc->state, STATE_RUNNING);
    /* Nobody looks while it runs. */
    CHECK_INT(watched(), 0);
    CHECK(activate(svc->pid, "b", &count) == 0 && count == 1);

    /* It ends without a look at it: one start for each throttle, and no loop between. */
    for (int i = 0; i < 5; i++) {
        int before = f.spawn_calls;

        fake_exit_child(&f, svc->pid, EXITED(0));
        turns(20);
        CHECK_INT(f.spawn_calls, before);
        CHECK_INT(svc->state, STATE_THROTTLED);
        CHECK_INT(watched(), 0);
        pass(10000);
        CHECK_INT(f.spawn_calls, before + 1);
    }
    /* It took the connection. */
    fake_socket_readable(&f, fd, false);
    fake_exit_child(&f, svc->pid, EXITED(0));
    pass(20000);
    CHECK_INT(svc->state, STATE_LOADED);
    CHECK_INT(watched(), 2);
    close_world();
}

static void test_when_watched(void)
{
    struct service *svc;
    int before;

    open_world();
    svc = serve(0, "job", "", PORT("a", "1"));
    CHECK_INT(watched(), 1);
    (void)runtime_event(&rt, svc, EV_JOB_DISABLE, NULL);
    CHECK_INT(watched(), 0);
    fake_socket_readable(&f, nth_descriptor(0), true);
    turns(5);
    CHECK_INT(f.spawn_calls, 0);
    /* It waits no longer than until then. */
    (void)runtime_event(&rt, svc, EV_JOB_ENABLE, NULL);
    CHECK_INT(watched(), 1);
    turns(3);
    CHECK_INT(f.spawn_calls, 1);
    fake_exit_child(&f, svc->pid, EXITED(0));
    turns(3);

    /* A program that cannot be started is tried again under the throttle. */
    f.spawn_error = ENOENT;
    before = f.spawn_calls;
    for (int i = 0; i < 100; i++) {
        pass(1000);
    }
    CHECK(f.spawn_calls - before >= 5 && f.spawn_calls - before <= 12);
    close_world();

    /* One that may run only once is not looked after any more. */
    open_world();
    svc = serve(0, "job", "<key>LaunchOnlyOnce</key><true/>", PORT("a", "1"));
    fake_socket_readable(&f, nth_descriptor(0), true);
    turns(3);
    fake_exit_child(&f, svc->pid, EXITED(0));
    turns(50);
    CHECK(f.spawn_calls == 1 && watched() == 0);
    close_world();
}

static int watch_failures;
static int (*real_watch)(void *ctx, int descriptor, uint64_t id);

static int watch_badly(void *ctx, int descriptor, uint64_t id)
{
    return watch_failures-- > 0 ? ENOMEM : real_watch(ctx, descriptor, id);
}

static void test_watch_fails(void)
{
    open_world();
    real_watch = f.p.socket_watch;
    f.p.socket_watch = watch_badly;
    watch_failures = 2;
    (void)serve(0, "job", "", PORT("a", "1") PORT("b", "2"));
    CHECK_INT(watched(), 0);
    pass(1000);
    CHECK_INT(watched(), 2);
    CHECK_INT(f.nhelpers, 1);
    close_world();
}

/* The end of a connection stays to be read for ever. The job that had it knows. */
static void test_connected(void)
{
    struct service *svc;
    size_t count;

    open_world();
    svc = serve(0, "job", "",
                "<key>a</key><dict><key>SockPathName</key><string>/x</string>"
                "<key>SockPassive</key><false/></dict>");
    fake_socket_readable(&f, nth_descriptor(0), true);
    turns(2);
    CHECK_INT(f.spawn_calls, 1);
    CHECK_INT(activate(svc->pid, "a", &count), 0);
    fake_exit_child(&f, svc->pid, EXITED(0));
    for (int i = 0; i < 10; i++) {
        pass(10000);
    }
    CHECK_INT(f.spawn_calls, 1);
    close_world();
}

/* ---- launch_activate_socket ---- */

static void test_activate(void)
{
    struct service *svc;
    struct service *other;
    uint64_t got[JOB_SOCKETS_MAX];
    size_t count;
    pid_t pid;

    open_world();
    svc = serve(0, "job", NOW, BOTH("a") PORT("b", "1"));
    other = serve(0, "other", NOW, PORT("c", "1"));
    CHECK_INT(activate(9999, "a", &count), ESRCH);
    CHECK_INT(activate(0, "a", &count), ESRCH);
    CHECK_INT(activate(svc->pid, "c", &count), ENOENT);
    CHECK_INT(activate(svc->pid, "", &count), ENOENT);
    CHECK_INT(activate(other->pid, "a", &count), ENOENT);
    /* No port for the second one: nothing was given. */
    for (long at = 1; at <= 2; at++) {
        fail_fileport_at = at;
        CHECK_INT(sockets_activate(&rt, svc->pid, "a", got, &count), ENOMEM);
        CHECK_INT(count, 0);
        CHECK_INT(fileports, 0);
    }
    CHECK_INT(sockets_activate(&rt, svc->pid, "a", got, &count), 0);
    CHECK_INT(count, 2);
    CHECK_INT(fileports, 2);
    f.p.bootstrap_port_release_send(f.p.ctx, got[0]);
    f.p.bootstrap_port_release_send(f.p.ctx, got[1]);
    CHECK_INT(activate(svc->pid, "a", &count), EALREADY);
    CHECK(activate(svc->pid, "b", &count) == 0 && count == 1);
    CHECK_INT(activate(svc->pid, "b", &count), EALREADY);
    /* The next process begins again, and the old pid is nobody. */
    pid = svc->pid;
    fake_exit_child(&f, pid, EXITED(0));
    turns(2);
    CHECK_INT(activate(pid, "a", &count), ESRCH);
    (void)runtime_event(&rt, svc, EV_START, NULL);
    CHECK(svc->pid != pid && activate(svc->pid, "a", &count) == 0 && count == 2);
    CHECK_INT(f.ndescriptors, 4);
    close_world();
}

/* A name with several sockets of which one failed. */
static void test_partial(void)
{
    struct service *svc;
    struct fake_helper *h;
    size_t count;
    int error;

    open_world();
    svc = load(0, "job", NOW, BOTH("a"));
    turn();
    h = program();
    say(h, 0, 0, 1);
    say(h, 1, EADDRINUSE, 0);
    fake_helper_ends(&f, h, EXITED(0));
    turns(2);
    CHECK(made(svc, 0, &error) == 1 && error == EADDRINUSE);
    CHECK(activate(svc->pid, "a", &count) == 0 && count == 1);
    CHECK_INT(activate(svc->pid, "a", &count), EALREADY);
    pass(1000);
    make_all(program());
    CHECK(made(svc, 0, &error) == 2 && error == 0);
    /* The new one is there to be asked for, the old one not again. */
    CHECK(activate(svc->pid, "a", &count) == 0 && count == 1);
    CHECK_INT(activate(svc->pid, "a", &count), EALREADY);
    close_world();
}

/* ---- memory, and everything at once ---- */

static bool memory_scenario(long at)
{
    struct service *svc;
    struct service *second;
    bool failed;
    int error;

    open_world();
    (void)domain_of(501);
    f.fail_at = f.alloc_calls + at;
    error = try_load(501, "job", NOW, PATH("a", "/a") PORT("b", "1"), &svc);
    CHECK(error == 0 || error == ENOMEM || svc == NULL);
    (void)try_load(501, "second", NOW, PORT("b", "1"), &second);
    for (int i = 0; i < 6; i++) {
        pass(1000);
        if (f.nhelpers != 0 && f.helpers[f.nhelpers - 1].open && !f.helpers[f.nhelpers - 1].ended) {
            make_all(&f.helpers[f.nhelpers - 1]);
        }
    }
    failed = f.failed_allocs != 0;
    /* A shortage that is over has done no lasting harm; a start that failed is over, too. */
    CHECK(svc == NULL ||
          (sockets_ready(svc) && made(svc, 0, NULL) == 1 && svc->state != STATE_WAITING));
    CHECK(second == NULL || made(second, 0, NULL) == 1);
    if (svc != NULL) {
        unload(svc);
        fake_exit_child(&f, fake_last_child(&f), EXITED(0));
    }
    pass(1000);
    f.fail_at = 0;
    close_world();
    return failed;
}

static void test_no_memory(void)
{
    long at = 1;

    while (memory_scenario(at)) {
        at++;
    }
    CHECK(at > 15);
}

static void test_cycles(void)
{
    long live = 0;
    size_t idle_ports = 0;

    open_world();
    (void)domain_of(501);
    for (int i = 0; i < 30; i++) {
        struct service *svc = serve(501, "job", "", PATH("a", "/a") PORT("b", "1") BOTH("c"));

        unload(svc);
        turn();
        fake_helper_ends(&f, program(), EXITED(0));
        turns(2);
        if (i == 0) {
            live = f.live;
            idle_ports = fake_live_ports(&f);
        }
        CHECK_INT(f.live, live);
        CHECK_INT(fake_live_ports(&f), idle_ports);
        CHECK_INT(f.ndescriptors, 0);
        CHECK(rt.sockets != NULL && usage_find(&rt, 501) == NULL);
    }
    close_world();
}

static bool runs(const struct fake_helper *h)
{
    return h->open && !h->ended;
}

/*
 * Jobs of three users come and go while their programs answer, talk nonsense, hang and die,
 * and the clock runs. What must hold in between is checked after each step.
 */
static void random_run(uint64_t seed)
{
    static const char *const kinds[] = {PORT("a", "1"), PATH("a", "/a") PATH("b", "/b"),
                                        BOTH("a") HOST("b", "h"), PATH("a", "/a") BOTH("b")};
    struct service *jobs[9] = {NULL};
    uint64_t ids[9] = {0};

    open_world();
    for (int step = 0; step < 150; step++) {
        size_t j = next_random(&seed) % 9;
        uid_t uid = j < 3 ? 0 : 500 + (uid_t)(j / 3);
        struct service *svc = jobs[j];
        struct fake_helper *h =
            f.nhelpers != 0 ? &f.helpers[next_random(&seed) % f.nhelpers] : NULL;
        struct sockets_request r;
        size_t count = 0;
        size_t held = 0;
        char label[8];

        switch (next_random(&seed) % 12) {
        case 0:
        case 1:
            if (svc == NULL && f.nchildren < 400) {
                snprintf(label, sizeof(label), "j%zu", j);
                jobs[j] = load(uid, label, j % 2 == 0 ? NOW : "", kinds[next_random(&seed) % 4]);
                ids[j] = jobs[j]->id;
            }
            break;
        case 2:
            if (svc != NULL) {
                if (svc->pid > 0) {
                    fake_exit_child(&f, svc->pid, SIGKILL);
                    turn();
                    f.now_ms += 5; /* a start that waited may happen now */
                }
                if (svc->pid > 0) {
                    break;
                }
                unload(svc);
                jobs[j] = NULL;
            }
            break;
        case 3:
        case 4:
        case 5:
            if (h != NULL && runs(h) && sockets_request_decode(h->sent, h->nsent, &r)) {
                uint32_t n = next_random(&seed) % (uint32_t)(r.count + 1);

                for (uint32_t i = 0; r.kind == SOCKETS_MAKE && i < n; i++) {
                    bool good = next_random(&seed) % 4 != 0;

                    say(h, r.entries[i].id, good ? 0 : EADDRINUSE, good ? 1 : 0);
                }
            }
            break;
        case 6:
            if (h != NULL && runs(h) && next_random(&seed) % 4 == 0) {
                unsigned char noise[40];

                for (size_t i = 0; i < sizeof(noise); i++) {
                    noise[i] = (unsigned char)next_random(&seed);
                }
                fake_helper_says(&f, h, noise, 1 + next_random(&seed) % sizeof(noise),
                                 next_random(&seed) % 4);
            }
            break;
        case 7:
            if (h != NULL && !h->ended) {
                fake_helper_ends(&f, h, SIGKILL);
            }
            break;
        case 8:
            f.now_ms += next_random(&seed) % 40000;
            break;
        case 9:
            if (svc != NULL && svc->pid > 0) {
                int error = activate(svc->pid, "a", &count);

                CHECK(error == 0 ? count != 0 : count == 0);
                CHECK(error == 0 || error == ENOENT || error == EALREADY);
                CHECK(error != 0 || activate(svc->pid, "a", &count) == EALREADY);
                if (next_random(&seed) % 2 == 0) {
                    fake_exit_child(&f, svc->pid, EXITED(0));
                }
            }
            break;
        case 10:
            if (f.ndescriptors != 0) {
                int fd = nth_descriptor(next_random(&seed) % f.ndescriptors);

                fake_socket_readable(&f, fd, next_random(&seed) % 2 == 0);
            }
            fake_mount(&f);
            break;
        default:
            if (svc != NULL) {
                (void)runtime_event(
                    &rt, svc, next_random(&seed) % 2 == 0 ? EV_JOB_DISABLE : EV_JOB_ENABLE, NULL);
            }
            break;
        }
        if (next_random(&seed) % 3 != 0) {
            turn();
        }
        for (size_t i = 0; i < 9; i++) {
            const struct service *s = jobs[i];
            size_t names = 0;

            for (; s != NULL; names++) {
                size_t some = made(s, names, NULL);

                if (some == 999) {
                    break;
                }
                held += some;
            }
            for (size_t k = 0; s != NULL && k < 256; k++) {
                if (f.socket_watches[k] == ids[i]) {
                    CHECK(s->state == STATE_LOADED && s->pid == 0 && !service_disabled(s));
                }
            }
        }
        {
            size_t waiting = 0;

            /* Those that no answer has come for yet. */
            for (size_t i = 0; i < f.nhelpers; i++) {
                waiting += f.helpers[i].open ? 200 : 0;
            }
            CHECK(f.ndescriptors >= held && f.ndescriptors <= held + waiting);
        }
    }
    /* Everybody behaves from now on: every job gets what it may have. */
    for (int i = 0; i < 40; i++) {
        pass(60000);
        for (size_t k = 0; k < f.nhelpers; k++) {
            if (!f.helpers[k].ended && f.helpers[k].open) {
                make_all(&f.helpers[k]);
            }
            else if (!f.helpers[k].ended) {
                fake_helper_ends(&f, &f.helpers[k], EXITED(0));
            }
        }
    }
    if (f.nhelpers < FAKE_MAX_HELPERS && f.nchildren < FAKE_MAX_CHILDREN) {
        for (size_t i = 0; i < 9; i++) {
            int error;

            if (jobs[i] != NULL && !service_disabled(jobs[i])) {
                CHECK(sockets_ready(jobs[i]));
                CHECK(made(jobs[i], 0, &error) != 0 && error == 0);
            }
        }
    }
    close_world();
}

static void test_random(void)
{
    for (uint64_t seed = 1; seed <= 400; seed++) {
        int before = failures;

        random_run(seed);
        if (failures != before) {
            printf("random run %llu failed\n", (unsigned long long)seed);
            return;
        }
    }
}

void run_engine_tests(void)
{
    test_first_start();
    test_user();
    test_disabled();
    test_families();
    test_again();
    test_mounted();
    test_shortage();
    test_no_program();
    test_slow();
    test_last_moment();
    test_stuck();
    test_dies();
    test_nonsense();
    test_narrow();
    test_turns();
    test_limits();
    test_unload();
    test_unload_early();
    test_stop();
    test_free();
    test_connection();
    test_when_watched();
    test_watch_fails();
    test_connected();
    test_activate();
    test_partial();
    test_no_memory();
    test_cycles();
    test_random();
}
