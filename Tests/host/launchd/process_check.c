/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The domains of client processes and the XPC services in them
 * (Services/launchd/src/process.c) with the whole runtime around them.
 */

#include "activity.h"
#include "check.h"
#include "endpoint.h"
#include "fake_platform.h"
#include "launchd.h"
#include "process.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define EXITED(code) (((code) & 0xff) << 8)
#define APP "/Applications/App.app/Contents/XPCServices/"

struct world {
    struct fake_platform f;
    struct runtime rt;
    size_t ports; /* what launchd has without any client */
    long live;
};

/* Who sends a request. */
struct who {
    pid_t pid;
    uint32_t version;
    uid_t uid;
};

static struct world w;

static const struct who alice = {200, 7, 501};
static const struct who bob = {201, 8, 501};

static void open_world(size_t ports)
{
    fake_platform_init(&w.f);
    if (ports != 0) {
        fake_more_ports(&w.f, ports);
    }
    w.f.now_ms = 1000;
    CHECK_INT(runtime_init(&w.rt, &w.f.p, NULL, 0), 0);
    w.ports = fake_live_ports(&w.f);
    w.live = fake_live(&w.f, &w.rt);
}

static void close_world(void)
{
    runtime_free(&w.rt);
    CHECK_INT(fake_live(&w.f, &w.rt), 0);
    CHECK_INT(w.f.nwatches, 0);
    CHECK_INT(fake_live_ports(&w.f), 0);
    CHECK_INT(fake_bad_releases(&w.f), 0);
    fake_platform_free(&w.f);
}

/* Nothing of any client is left. */
static void check_clean(void)
{
    CHECK_INT(w.rt.clients.count, 0);
    CHECK_INT(w.rt.usages.count, 0);
    CHECK_INT(w.rt.services_by_id.count, 0);
    CHECK_INT(w.rt.services_by_pid.count, 0);
    CHECK_INT(endpoint_count(w.rt.endpoints), 1);
    CHECK_INT(fake_live_ports(&w.f), w.ports);
    CHECK_INT(w.f.nwatches, 0);
}

static struct endpoint_request request_from(struct who who, enum endpoint_routine routine,
                                            const char *name)
{
    struct endpoint_request req;

    memset(&req, 0, sizeof(req));
    req.routine = routine;
    req.pid = who.pid;
    req.euid = who.uid;
    req.token[0] = who.uid;
    req.token[1] = who.uid;
    req.token[2] = who.uid == 0 ? 0 : 20;
    req.token[3] = who.uid;
    req.token[4] = 20;
    req.token[5] = (uint32_t)who.pid;
    req.token[6] = 100;
    req.token[7] = who.version;
    req.name = name;
    return req;
}

/* Sends the request and lets go of the right in the reply. */
static int ask(const struct endpoint_request *req)
{
    struct endpoint_reply rep;
    int r = endpoint_request(w.rt.endpoints, req, &rep);

    if (r == 0) {
        CHECK_INT(rep.kind, ENDPOINT_REPLY_SEND);
        fake_release_send(&w.f, rep.port);
    }
    else {
        CHECK_INT(rep.kind, ENDPOINT_REPLY_NONE);
    }
    return r;
}

static int ask_path(struct who who, const char *name, const char *path)
{
    struct endpoint_request req = request_from(who, ENDPOINT_ROUTINE_LOOK_UP_BUNDLE, name);

    req.path = path;
    return ask(&req);
}

static int ask_bundle(struct who who, const char *name)
{
    char path[BUNDLE_PATH_MAX];

    snprintf(path, sizeof(path), APP "%s.xpc", name);
    return ask_path(who, name, path);
}

static int look_up(struct who who, const char *name, uint64_t flags)
{
    struct endpoint_request req = request_from(who, ENDPOINT_ROUTINE_LOOK_UP, name);

    req.flags = flags;
    return ask(&req);
}

static int check_in(pid_t pid, const char *name)
{
    struct endpoint_request req =
        request_from((struct who){pid, 1, 501}, ENDPOINT_ROUTINE_CHECK_IN, name);
    struct endpoint_reply rep;
    int r = endpoint_request(w.rt.endpoints, &req, &rep);

    if (r == 0) {
        CHECK_INT(fake_deliver_reply(&w.f, w.rt.endpoints, &rep, pid, true), 0);
    }
    return r;
}

static struct domain *domain_for(pid_t pid)
{
    return MAP_ENTRY(map_first(&w.rt.clients, (uint64_t)pid), struct domain, by_client);
}

static struct service *service_of(pid_t pid, const char *name)
{
    struct domain *domain = domain_for(pid);

    return domain != NULL ? domain_find(domain, name) : NULL;
}

/* A message arrives for the client's service, and launchd takes note. */
static void send_to(pid_t pid, const char *name)
{
    struct domain *domain = domain_for(pid);
    struct endpoint *ep =
        domain != NULL ? endpoint_find_in(w.rt.endpoints, domain->scope, name) : NULL;

    CHECK(ep != NULL);
    if (ep != NULL) {
        fake_send_message(&w.f, ep->port);
    }
}

static void turn(void)
{
    runtime_turn(&w.rt, 0);
}

static void child_exits(pid_t pid, int status)
{
    fake_exit_child(&w.f, pid, status);
    fake_kill_process(&w.f, pid);
}

/* Creates the client's service and starts it; its pid. */
static pid_t start_service(struct who who, const char *name)
{
    struct service *svc;

    CHECK_INT(ask_bundle(who, name), 0);
    send_to(who.pid, name);
    turn();
    svc = service_of(who.pid, name);
    CHECK(svc != NULL && svc->state == STATE_RUNNING && svc->pid > 0);
    return svc != NULL ? svc->pid : 0;
}

static void test_look_up_and_start(void)
{
    struct service *svc;
    struct endpoint_request req = request_from(alice, ENDPOINT_ROUTINE_LOOK_UP_BUNDLE, "com.a.one");
    pid_t pid;

    open_world(0);
    fake_client_start(&w.f, alice.pid, alice.version);
    fake_client_start(&w.f, bob.pid, bob.version);
    w.f.clients[alice.pid].ngroups = 3;
    w.f.clients[alice.pid].groups[1] = 80;
    w.f.clients[alice.pid].groups[2] = 12;
    w.f.env_base[0] = "XPC_SERVICE_NAME=wrong";

    CHECK_INT(look_up(alice, "com.a.one", 0), BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK_INT(w.rt.clients.count, 0);
    CHECK_INT(ask_bundle(alice, "com.a.one"), 0);
    CHECK_INT(ask_bundle(alice, "com.a.one"), 0);
    CHECK_INT(w.rt.services_by_id.count, 1);
    CHECK_INT(w.f.nwatches, 1);
    CHECK_INT(ask_path(alice, "com.a.one", "/Other/com.a.one.xpc"), BOOTSTRAP_NOT_PRIVILEGED);

    /* The rows of the table in "The per-process domain". */
    CHECK_INT(look_up(alice, "com.a.one", 0), 0);
    CHECK_INT(look_up(alice, "com.a.one", BOOTSTRAP_PER_PID_SERVICE), 0);
    CHECK_INT(look_up(alice, "com.a.one", BOOTSTRAP_PRIVILEGED_SERVER), BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK_INT(look_up(bob, "com.a.one", 0), BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK_INT(look_up((struct who){300, 1, 0}, "com.a.one", 0), BOOTSTRAP_UNKNOWN_SERVICE);

    svc = service_of(alice.pid, "com.a.one");
    CHECK(svc != NULL && svc->state == STATE_LOADED);
    turn();
    CHECK_INT(w.f.spawn_calls, 0);
    send_to(alice.pid, "com.a.one");
    turn();
    CHECK_INT(w.f.spawn_calls, 1);
    CHECK(svc != NULL && svc->state == STATE_RUNNING);
    pid = fake_last_child(&w.f);

    CHECK_INT(strcmp(w.f.last_bundle_path, APP "com.a.one.xpc"), 0);
    CHECK_INT(strcmp(w.f.last_service_name, "com.a.one"), 0);
    CHECK_INT(memcmp(w.f.last_client_token, req.token, sizeof(req.token)), 0);
    CHECK_INT(w.f.last_program[0], 0);
    CHECK_INT(w.f.last_argc, 0);
    CHECK(w.f.last_user_set && w.f.last_uid == 501 && w.f.last_gid == 20);
    CHECK(!w.f.last_init_groups && w.f.last_groups_set && w.f.last_new_session);
    CHECK_INT(w.f.last_ngroups, 3);
    CHECK(w.f.last_groups[0] == 20 && w.f.last_groups[1] == 80 && w.f.last_groups[2] == 12);
    CHECK_INT(strcmp(w.f.last_env[0], "XPC_SERVICE_NAME=com.a.one"), 0);
    CHECK_INT(w.f.last_envc, 2);

    CHECK_INT(check_in(bob.pid, "com.a.one"), BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK_INT(check_in(alice.pid, "com.a.one"), BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK_INT(check_in(pid, "com.a.one"), 0);
    CHECK_INT(check_in(pid, "com.a.one"), BOOTSTRAP_SERVICE_ACTIVE);

    /* It ends by itself, and its next message starts it again. */
    child_exits(pid, EXITED(0));
    fake_take_messages(&w.f, fake_port_find(&w.f, "com.a.one"), 1);
    turn();
    CHECK(svc != NULL && svc->state == STATE_LOADED);
    send_to(alice.pid, "com.a.one");
    turn();
    CHECK_INT(w.f.spawn_calls, 2);
    CHECK_INT(fake_log_count_with(&w.f, "cannot"), 0);
    close_world();
}

static void test_bad_requests(void)
{
    static const char *const paths[] = {
        "",         "/",        "x.xpc",     "relative/x.xpc", "/x",          "/.xpc",
        "/x.xpc/",  "//x.xpc",  "/a//x.xpc", "/a/./x.xpc",     "/a/../x.xpc", "/../x.xpc",
        "/x.xpc/y", "/x.xpc/.", "/x.xpc/..", "/x.XPC",         "/xxpc",
    };
    static const char *const good[] = {"/x.xpc", "/a/...xpc", "/a/.b/..c/x.xpc", "/ä ö/x.xpc"};
    static const char *const names[] = {"a b", "a\nb", "\033[2J", "n\x9b", "\x7f"};
    char path[BUNDLE_PATH_MAX + 1];
    char name[16];

    open_world(0);
    fake_client_start(&w.f, alice.pid, alice.version);
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        CHECK_INT(ask_path(alice, "com.a", paths[i]), ENDPOINT_KERN_INVALID_ARGUMENT);
    }
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        CHECK_INT(ask_path(alice, names[i], "/x.xpc"), ENDPOINT_KERN_INVALID_ARGUMENT);
    }
    memset(path, 'a', sizeof(path));
    path[0] = '/';
    memcpy(path + sizeof(path) - 5, ".xpc", 5);
    CHECK_INT(ask_path(alice, "com.a", path), ENDPOINT_KERN_INVALID_ARGUMENT);
    CHECK_INT(ask_path(alice, "", "/x.xpc"), ENDPOINT_KERN_INVALID_ARGUMENT);
    check_clean();

    memcpy(path + sizeof(path) - 6, ".xpc", 5);
    CHECK_INT(ask_path(alice, "com.long", path), 0);
    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        snprintf(name, sizeof(name), "com.%zu", i);
        CHECK_INT(ask_path(alice, name, good[i]), 0);
    }
    close_world();
}

static void test_two_clients(void)
{
    pid_t a;
    pid_t b;

    open_world(0);
    fake_client_start(&w.f, alice.pid, alice.version);
    fake_client_start(&w.f, bob.pid, bob.version);
    a = start_service(alice, "com.a.one");
    CHECK_INT(memcmp(&w.f.last_client_token[5], &alice.pid, sizeof(pid_t)), 0);
    b = start_service(bob, "com.a.one");
    CHECK_INT(memcmp(&w.f.last_client_token[5], &bob.pid, sizeof(pid_t)), 0);
    CHECK(a != b);
    CHECK(service_of(alice.pid, "com.a.one") != service_of(bob.pid, "com.a.one"));
    CHECK_INT(check_in(a, "com.a.one"), 0);
    CHECK_INT(check_in(b, "com.a.one"), 0);

    fake_client_exit(&w.f, alice.pid);
    turn();
    CHECK(fake_child_of(&w.f, a)->terminated);
    CHECK(!fake_child_of(&w.f, b)->terminated);
    CHECK_INT(look_up(bob, "com.a.one", 0), 0);
    child_exits(a, EXITED(0));
    turn();
    CHECK_INT(w.rt.services_by_id.count, 1);
    CHECK_INT(w.rt.clients.count, 1);
    close_world();
}

/* The client ends while its services are in every state. */
static void test_client_exit(void)
{
    pid_t running;
    pid_t checked_in;
    pid_t crashing = 0;

    open_world(0);
    fake_client_start(&w.f, alice.pid, alice.version);
    running = start_service(alice, "com.running");
    checked_in = start_service(alice, "com.checked");
    CHECK_INT(check_in(checked_in, "com.checked"), 0);
    CHECK_INT(ask_bundle(alice, "com.loaded"), 0);
    CHECK_INT(ask_bundle(alice, "com.message"), 0);
    (void)start_service(alice, "com.refused");
    fake_fail_child(&w.f, fake_last_child(&w.f), "bundle", EPERM);
    turn();
    for (unsigned i = 0; i < XPC_SERVICE_START_BURST; i++) {
        crashing = i == 0 ? start_service(alice, "com.throttled") : fake_last_child(&w.f);
        child_exits(crashing, EXITED(1));
        turn();
    }
    CHECK_INT(service_of(alice.pid, "com.throttled")->state, STATE_THROTTLED);

    send_to(alice.pid, "com.message");
    fake_client_exit(&w.f, alice.pid);
    w.f.spawn_calls = 0;
    turn();
    CHECK(domain_for(alice.pid) == NULL);
    CHECK_INT(w.f.nwatches, 0);
    CHECK_INT(endpoint_count(w.rt.endpoints), 1);
    CHECK_INT(w.rt.services_by_id.count, 2);
    CHECK_INT(w.rt.usages.count, 1);
    CHECK_INT(w.f.spawn_calls, 0);
    CHECK(fake_child_of(&w.f, running)->terminated && !fake_child_of(&w.f, running)->killed);
    CHECK(fake_child_of(&w.f, checked_in)->terminated);

    /* What is left can neither check in nor be asked for. */
    CHECK_INT(check_in(running, "com.running"), BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK_INT(look_up(alice, "com.running", 0), BOOTSTRAP_UNKNOWN_SERVICE);

    child_exits(running, EXITED(0));
    turn();
    CHECK_INT(w.rt.services_by_id.count, 1);
    w.f.now_ms += DEFAULT_EXIT_TIMEOUT_MS;
    turn();
    CHECK(fake_child_of(&w.f, checked_in)->killed);
    child_exits(checked_in, SIGKILL);
    turn();
    check_clean();
    CHECK_INT(w.f.spawn_calls, 0);
    close_world();
}

/* exec and a pid that is used again: the old domain never meets the new process. */
static void test_new_version(void)
{
    const struct who after_exec = {alice.pid, 9, 501};
    const struct who reused = {alice.pid, 10, 502};
    uint64_t scope;
    pid_t old;

    open_world(0);
    fake_client_start(&w.f, alice.pid, alice.version);
    old = start_service(alice, "com.a.one");
    scope = domain_for(alice.pid)->scope;

    /* The request of the new program comes before the event. */
    fake_client_exec(&w.f, alice.pid, after_exec.version);
    CHECK_INT(look_up(after_exec, "com.a.one", 0), BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK(domain_for(alice.pid) == NULL);
    CHECK_INT(w.f.nwatches, 0);
    CHECK_INT(w.f.nclient_ends, 0);
    CHECK(fake_child_of(&w.f, old)->terminated);
    CHECK_INT(ask_bundle(after_exec, "com.a.one"), 0);
    CHECK(domain_for(alice.pid) != NULL && domain_for(alice.pid)->scope != scope);
    turn();
    CHECK(domain_for(alice.pid) != NULL);

    /* A message left behind from the program before gets nothing. */
    fake_client_exit(&w.f, alice.pid);
    fake_client_start(&w.f, reused.pid, reused.version);
    CHECK_INT(ask_bundle(reused, "com.a.one"), 0);
    turn();
    CHECK(domain_for(reused.pid) != NULL);
    CHECK_INT(domain_for(reused.pid)->client.pid_version, reused.version);
    CHECK_INT(domain_for(reused.pid)->client.uid, 502);

    /* The new watch is a real one. */
    fake_client_exit(&w.f, reused.pid);
    child_exits(old, EXITED(0));
    turn();
    turn();
    check_clean();

    /* The client was gone before its request was read. */
    CHECK_INT(ask_bundle(alice, "com.a.one"), BOOTSTRAP_NOT_PRIVILEGED);
    check_clean();
    close_world();
}

/* The client ended, and its next request, sent before that, finds it out. */
static void test_end_seen_by_watch(void)
{
    open_world(0);
    fake_client_start(&w.f, alice.pid, alice.version);
    CHECK_INT(ask_bundle(alice, "com.a.one"), 0);
    fake_client_exit(&w.f, alice.pid);
    CHECK_INT(ask_bundle(alice, "com.a.two"), BOOTSTRAP_NOT_PRIVILEGED);
    CHECK(domain_for(alice.pid) == NULL);
    turn();
    check_clean();
    CHECK_INT(fake_live(&w.f, &w.rt), w.live);
    close_world();
}

static void test_refusal(void)
{
    static const char *const steps[] = {"request", "groups", "user", "bundle", "session", "exec"};
    /* EPIPE: something killed xpcproxy before it read the request. */
    static const int shortages[] = {ENOMEM, EAGAIN, EMFILE, ENFILE, EPIPE};
    struct service *svc;
    bootstrap_port_t port;
    char name[32];
    char line[128];

    open_world(0);
    fake_client_start(&w.f, alice.pid, alice.version);
    fake_client_start(&w.f, bob.pid, bob.version);
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        snprintf(name, sizeof(name), "com.refused.%zu", i);
        (void)start_service(alice, name);
        port = fake_port_find(&w.f, name);
        send_to(alice.pid, name);
        fake_fail_child(&w.f, fake_last_child(&w.f), steps[i], i == 0 ? EPROTO : EPERM);
        snprintf(w.f.setup_reason, sizeof(w.f.setup_reason), "%s", i % 2 == 0 ? "" : "a reason");
        w.f.spawn_calls = 0;
        turn();
        snprintf(line, sizeof(line), "%s: setup failed at %s: %d%s", name, steps[i],
                 i == 0 ? EPROTO : EPERM, i % 2 == 0 ? "" : " (a reason)");
        CHECK_INT(fake_log_count_with(&w.f, line), 1);
        svc = service_of(alice.pid, name);
        CHECK(svc != NULL && svc->refused && svc->pid == 0);
        CHECK_INT(fake_port_find(&w.f, name), 0);
        CHECK_INT(fake_send_message(&w.f, port), 0);
        CHECK_INT(ask_bundle(alice, name), BOOTSTRAP_UNKNOWN_SERVICE);
        CHECK_INT(ask_path(alice, name, "/other.xpc"), BOOTSTRAP_UNKNOWN_SERVICE);
        CHECK_INT(look_up(alice, name, 0), BOOTSTRAP_UNKNOWN_SERVICE);
        if (svc != NULL) {
            for (enum event event = EV_START; event < EV_COUNT; event++) {
                struct event_arg arg = {.now_ms = w.f.now_ms, .holds = true};

                if (event != EV_REMOVE) {
                    (void)runtime_event(&w.rt, svc, event, &arg);
                }
            }
        }
        w.f.now_ms += 60000;
        turn();
        CHECK_INT(w.f.spawn_calls, 0);
        CHECK_INT(ask_bundle(bob, name), 0);
    }

    /* A shortage is no answer: the message still waits, and the start is tried again. */
    for (size_t i = 0; i < sizeof(shortages) / sizeof(shortages[0]); i++) {
        uint64_t starts;

        snprintf(name, sizeof(name), "com.short.%zu", i);
        (void)start_service(alice, name);
        starts = service_of(alice.pid, name)->starts;
        for (int n = 0; n < 250; n++) {
            if (fake_child_of(&w.f, fake_last_child(&w.f)) != NULL) {
                fake_fail_child(&w.f, fake_last_child(&w.f),
                                shortages[i] == EPIPE ? "request" : "bundle", shortages[i]);
            }
            turn();
            w.f.now_ms += 100;
        }
        CHECK(!service_of(alice.pid, name)->refused);
        /* A whole interval lies between two, though a burst of starts is allowed. */
        CHECK_INT(service_of(alice.pid, name)->starts - starts, 2);
        CHECK_INT(ask_bundle(alice, name), 0);
    }

    /* The new process has the name again. */
    fake_client_exec(&w.f, alice.pid, 20);
    CHECK_INT(ask_bundle((struct who){alice.pid, 20, 501}, "com.refused.0"), 0);
    close_world();
}

static size_t logs_at(enum log_level level, const char *needle)
{
    size_t n = 0;

    for (size_t i = 0; i < w.f.nlogs; i++) {
        if (w.f.logs[i].level == level && strstr(w.f.logs[i].line, needle) != NULL) {
            n++;
        }
    }
    return n;
}

/* A client that ends while its service is set up is no error of the bundle. */
static void test_client_ends_in_setup(void)
{
    open_world(0);
    fake_client_start(&w.f, alice.pid, alice.version);
    (void)start_service(alice, "com.late");
    fake_fail_child(&w.f, fake_last_child(&w.f), "bundle", ESRCH);
    turn();
    CHECK_INT(logs_at(LOG_INFO, "com.late: setup failed at bundle"), 1);
    (void)start_service(alice, "com.later");
    fake_client_exit(&w.f, alice.pid);
    turn();
    fake_fail_child(&w.f, fake_last_child(&w.f), "bundle", EACCES);
    turn();
    CHECK_INT(logs_at(LOG_INFO, "com.later: setup failed at bundle"), 1);
    CHECK_INT(logs_at(LOG_ERROR, ""), 0);
    close_world();
}

/* launchd itself cannot start xpcproxy: the bundle is not to blame. */
static void test_spawn_error(void)
{
    static const int errors[] = {ENOMEM, EIO, EMFILE};

    open_world(0);
    fake_client_start(&w.f, alice.pid, alice.version);
    CHECK_INT(ask_bundle(alice, "com.a.one"), 0);
    send_to(alice.pid, "com.a.one");
    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
        w.f.spawn_error = errors[i];
        turn();
        w.f.now_ms += DEFAULT_THROTTLE_MS;
        turn();
        CHECK(!service_of(alice.pid, "com.a.one")->refused);
    }
    w.f.spawn_error = 0;
    w.f.now_ms += DEFAULT_THROTTLE_MS;
    turn();
    CHECK_INT(service_of(alice.pid, "com.a.one")->state, STATE_RUNNING);
    close_world();
}

static void test_start_burst(void)
{
    struct service *svc;

    open_world(0);
    fake_client_start(&w.f, alice.pid, alice.version);
    (void)start_service(alice, "com.crash");
    svc = service_of(alice.pid, "com.crash");
    /* It dies before it takes its message, 100 ms after each start. */
    for (int round = 0; round < 3; round++) {
        uint64_t first = svc->last_start_ms;

        for (unsigned i = 1; i < XPC_SERVICE_START_BURST; i++) {
            w.f.now_ms += 100;
            child_exits(svc->pid, SIGSEGV);
            turn();
            CHECK_INT(svc->state, STATE_RUNNING);
            CHECK_INT(svc->last_start_ms, w.f.now_ms);
        }
        w.f.now_ms += 100;
        child_exits(svc->pid, SIGSEGV);
        turn();
        CHECK_INT(svc->state, STATE_THROTTLED);
        CHECK_INT(svc->throttle_deadline_ms, first + DEFAULT_THROTTLE_MS);
        w.f.now_ms = first + DEFAULT_THROTTLE_MS - 1;
        turn();
        CHECK_INT(svc->state, STATE_THROTTLED);
        w.f.now_ms++;
        turn();
        CHECK_INT(svc->state, STATE_RUNNING);
    }
    CHECK_INT(w.f.spawn_calls, 3 * XPC_SERVICE_START_BURST + 1);
    close_world();
}

static void test_limits(void)
{
    const unsigned clients = USER_PRIVATE_SERVICES_MAX / CLIENT_SERVICES_MAX;
    char name[32];
    struct who who = {1000, 1, 501};
    pid_t child;

    open_world(40000);
    /* One client. The names it cannot have leave nothing behind. */
    fake_client_start(&w.f, who.pid, who.version);
    for (unsigned i = 0; i < CLIENT_SERVICES_MAX; i++) {
        snprintf(name, sizeof(name), "com.%u", i);
        CHECK_INT(ask_bundle(who, name), 0);
    }
    for (unsigned i = 0; i < 5000; i++) {
        long live = fake_live(&w.f, &w.rt);

        snprintf(name, sizeof(name), "com.more.%u", i);
        CHECK_INT(ask_bundle(who, name), BOOTSTRAP_NO_MEMORY);
        CHECK_INT(fake_live(&w.f, &w.rt), live);
    }
    CHECK_INT(ask_bundle(who, "com.3"), 0);
    CHECK_INT(fake_log_count_with(&w.f, "no more"), 1);

    /* One user with many clients. */
    for (unsigned c = 1; c < clients; c++) {
        who.pid = 1000 + (pid_t)c;
        fake_client_start(&w.f, who.pid, who.version);
        for (unsigned i = 0; i < CLIENT_SERVICES_MAX; i++) {
            snprintf(name, sizeof(name), "com.%u", i);
            CHECK_INT(ask_bundle(who, name), 0);
        }
    }
    who.pid = 1000 + (pid_t)clients;
    fake_client_start(&w.f, who.pid, who.version);
    for (int i = 0; i < 10; i++) {
        CHECK_INT(ask_bundle(who, "com.0"), BOOTSTRAP_NO_MEMORY);
    }
    CHECK(domain_for(who.pid) == NULL);
    CHECK_INT(w.f.nwatches, clients);
    CHECK_INT(fake_log_count_with(&w.f, "no more"), 2);
    /* Another user has a count of their own. */
    who.uid = 502;
    CHECK_INT(ask_bundle(who, "com.0"), 0);
    fake_client_exit(&w.f, who.pid);
    turn();

    /* A service that is still ending counts. */
    who.pid = 1000;
    who.uid = 501;
    send_to(who.pid, "com.0");
    turn();
    child = fake_last_child(&w.f);
    fake_client_exit(&w.f, who.pid);
    turn();
    who.pid = 1000 + (pid_t)clients;
    fake_client_start(&w.f, who.pid, who.version);
    for (unsigned i = 0; i < CLIENT_SERVICES_MAX; i++) {
        snprintf(name, sizeof(name), "com.%u", i);
        CHECK_INT(ask_bundle(who, name), i + 1 < CLIENT_SERVICES_MAX ? 0 : BOOTSTRAP_NO_MEMORY);
    }
    child_exits(child, EXITED(0));
    turn();
    CHECK_INT(ask_bundle(who, name), 0);

    /* root */
    who.uid = 0;
    for (unsigned n = 0; n <= ROOT_PRIVATE_SERVICES_MAX; n++) {
        who.pid = 2000 + (pid_t)(n / CLIENT_SERVICES_MAX);
        fake_client_start(&w.f, who.pid, who.version);
        snprintf(name, sizeof(name), "com.%u", n % CLIENT_SERVICES_MAX);
        CHECK_INT(ask_bundle(who, name), n < ROOT_PRIVATE_SERVICES_MAX ? 0 : BOOTSTRAP_NO_MEMORY);
    }
    close_world();
}

static int running_of(pid_t pid, int services)
{
    char name[32];
    int running = 0;

    for (int i = 0; i < services; i++) {
        const struct service *s;

        snprintf(name, sizeof(name), "com.%d", i);
        s = service_of(pid, name);
        running += s != NULL && s->pid > 0;
    }
    return running;
}

/* A user can stop xpcproxy as soon as it is theirs: that must cost only this user. */
static void test_held_set_ups(void)
{
    enum { CLIENTS = 4, EACH = 60, HELD = 16 };
    const struct who root = {300, 1, 0};
    const struct who other = {301, 1, 502};
    char name[32];
    int running = 0;

    open_world(0);
    w.f.hold_set_up = true;
    for (int c = 0; c < CLIENTS; c++) {
        struct who who = {1000 + c, 1, 501};

        fake_client_start(&w.f, who.pid, who.version);
        for (int i = 0; i < EACH; i++) {
            snprintf(name, sizeof(name), "com.%d", i);
            CHECK_INT(ask_bundle(who, name), 0);
            send_to(who.pid, name);
            turn();
        }
    }
    CHECK_INT(w.f.channels_open, HELD);
    fake_client_start(&w.f, root.pid, root.version);
    fake_client_start(&w.f, other.pid, other.version);
    (void)start_service(root, "com.0");
    (void)start_service(other, "com.0");
    CHECK_INT(running_of(root.pid, 1), 1);
    CHECK_INT(running_of(other.pid, 1), 1);

    /* One that is killed, and one whose client ends, each let the next one start. */
    child_exits(service_of(1000, "com.0")->pid, 9);
    turn();
    CHECK_INT(w.f.channels_open, HELD + 3);
    fake_client_exit(&w.f, 1003);
    turn();

    /* They all start once the user lets them. */
    w.f.hold_set_up = false;
    for (int i = 0; i < EACH * CLIENTS; i++) {
        turn();
    }
    for (int c = 0; c < CLIENTS - 1; c++) {
        running += running_of(1000 + c, EACH);
    }
    CHECK(running >= EACH * (CLIENTS - 1) - 1); /* the killed one is throttled */
    close_world();
}

/* When the system has no process left, root does not wait behind users. */
static void test_shortage_order(void)
{
    const struct who root = {300, 1, 0};
    const char *name = "com.0";

    open_world(0);
    fake_client_start(&w.f, alice.pid, alice.version);
    fake_client_start(&w.f, root.pid, root.version);
    CHECK_INT(ask_bundle(alice, name), 0);
    CHECK_INT(ask_bundle(root, name), 0);
    w.f.spawn_error = EAGAIN;
    send_to(alice.pid, name);
    turn();
    send_to(root.pid, name);
    turn();
    CHECK_INT(running_of(alice.pid, 1) + running_of(root.pid, 1), 0);
    w.f.spawn_error = 0;
    turn();
    CHECK_INT(running_of(alice.pid, 1) + running_of(root.pid, 1), 2);
    CHECK(service_of(root.pid, name)->pid < service_of(alice.pid, name)->pid);
    close_world();
}

/* A failure at any point changes nothing, and the same request works after it. */
static void test_failures(void)
{
    static const int watch_errors[] = {ENOMEM, EINVAL, ESRCH};
    bool first_done = false;
    bool next_done = false;

    open_world(0);
    fake_client_start(&w.f, alice.pid, alice.version);
    for (long n = 1; n < 50 && !(first_done && next_done); n++) {
        for (int existing = 0; existing < 2; existing++) {
            bool *done = existing != 0 ? &next_done : &first_done;
            size_t ports;
            size_t count;
            uint64_t id;
            int r;

            if (*done) {
                continue;
            }
            if (existing != 0) {
                CHECK_INT(ask_bundle(alice, "com.first"), 0);
            }
            ports = fake_live_ports(&w.f);
            count = w.rt.services_by_id.count;
            id = w.rt.next_service_id;
            w.f.failed_allocs = 0;
            w.f.fail_at = w.f.alloc_calls + n;
            r = ask_bundle(alice, "com.new");
            w.f.fail_at = 0;
            *done = w.f.failed_allocs == 0;
            if (r != 0) {
                CHECK_INT(r, BOOTSTRAP_NO_MEMORY);
                CHECK_INT(fake_live_ports(&w.f), ports);
                CHECK_INT(w.rt.services_by_id.count, count);
                CHECK_INT(w.rt.next_service_id, id);
                CHECK_INT(w.rt.clients.count, existing);
                CHECK_INT(w.rt.usages.count, existing);
                CHECK_INT(w.f.nwatches, existing);
                CHECK_INT(ask_bundle(alice, "com.new"), 0);
            }
            fake_client_exit(&w.f, alice.pid);
            turn();
            check_clean();
            fake_client_start(&w.f, alice.pid, alice.version);
        }
    }
    CHECK(first_done && next_done);

    for (int existing = 0; existing < 2; existing++) {
        if (existing != 0) {
            CHECK_INT(ask_bundle(alice, "com.first"), 0);
        }
        w.f.fail_port_at = 1;
        CHECK_INT(ask_bundle(alice, "com.new"), BOOTSTRAP_NO_MEMORY);
        CHECK_INT(w.rt.clients.count, existing);
        CHECK_INT(w.f.nwatches, existing);
    }
    for (size_t i = 0; i < 3; i++) {
        w.f.watch_error = watch_errors[i];
        CHECK(ask_bundle(alice, "com.new") != 0);
        /* Only an ended client loses its domain. */
        CHECK_INT(w.rt.clients.count, watch_errors[i] == ESRCH ? 0 : 1);
    }
    close_world();
}

/* No allocation of launchd ever succeeds again: ends and exits still work. */
static void test_end_without_memory(void)
{
    pid_t child;

    open_world(0);
    fake_client_start(&w.f, alice.pid, alice.version);
    child = start_service(alice, "com.a.one");
    CHECK_INT(ask_bundle(alice, "com.a.two"), 0);
    w.f.fail_at = w.f.alloc_calls + 1;
    w.f.fail_sticky = true;
    fake_client_exit(&w.f, alice.pid);
    turn();
    CHECK(fake_child_of(&w.f, child)->terminated);
    child_exits(child, EXITED(0));
    turn();
    check_clean();
    CHECK_INT(w.f.failed_allocs, 0);
    CHECK_INT(fake_live(&w.f, &w.rt), w.live);
    close_world();
}

/* What a process asks for after it gave up its privileges does not have them. */
static void test_dropped_privileges(void)
{
    struct who root = {200, 7, 0};
    struct who dropped = {200, 7, 501};

    open_world(0);
    fake_client_start(&w.f, root.pid, root.version);
    w.f.clients[root.pid].groups[0] = 0;
    (void)start_service(root, "com.root");
    CHECK(w.f.last_uid == 0 && w.f.last_gid == 0 && w.f.last_groups[0] == 0);
    w.f.clients[root.pid].groups[0] = 20;
    (void)start_service(dropped, "com.dropped");
    CHECK(w.f.last_uid == 501 && w.f.last_gid == 20 && w.f.last_groups[0] == 20);
    CHECK_INT(w.f.last_client_token[1], 501);
    CHECK_INT(w.rt.clients.count, 1);
    CHECK_INT(w.rt.usages.count, 2);
    close_world();
}

/*
 * Nor does it reach a service it has already: with the rights that it gave up,
 * that service would act for whoever took the process over. Root loses nothing.
 */
static void test_service_after_dropped_privileges(void)
{
    struct who root = {200, 7, 0};
    struct who dropped = {200, 7, 501};
    struct who other_group = {200, 7, 501};
    struct endpoint_request req;
    pid_t child;

    open_world(0);
    fake_client_start(&w.f, root.pid, root.version);
    child = start_service(root, "com.root");
    CHECK_INT(check_in(child, "com.root"), 0);
    CHECK_INT(ask_bundle(dropped, "com.root"), BOOTSTRAP_NOT_PRIVILEGED);
    CHECK_INT(look_up(dropped, "com.root", 0), BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK_INT(look_up(dropped, "com.root", BOOTSTRAP_PER_PID_SERVICE), BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK_INT(ask_bundle(root, "com.root"), 0);
    CHECK_INT(look_up(root, "com.root", 0), 0);

    CHECK_INT(ask_bundle(dropped, "com.user"), 0);
    CHECK_INT(look_up(dropped, "com.user", 0), 0);
    CHECK_INT(look_up(root, "com.user", 0), 0);
    req = request_from(other_group, ENDPOINT_ROUTINE_LOOK_UP, "com.user");
    req.token[2] = 21;
    CHECK_INT(ask(&req), BOOTSTRAP_UNKNOWN_SERVICE);
    close_world();
}

/* launchd leaves the system room for its own processes. */
static void test_process_limit(void)
{
    struct who who = {1000, 1, 501};
    struct who root = {2000, 1, 0};
    char name[ENDPOINT_NAME_MAX];

    open_world(0);
    w.f.process_limit = 40;
    fake_client_start(&w.f, who.pid, who.version);
    fake_client_start(&w.f, root.pid, root.version);
    for (int i = 0; i < 12; i++) {
        snprintf(name, sizeof(name), "com.%d", i);
        CHECK_INT(ask_bundle(who, name), i < 10 ? 0 : BOOTSTRAP_NO_MEMORY);
        CHECK_INT(ask_bundle(root, name), 0);
    }
    close_world();
}

/* xpcproxy hears that the client's program tells nothing about its user. */
static void test_changed_ids(void)
{
    open_world(0);
    fake_client_start(&w.f, alice.pid, alice.version);
    (void)start_service(alice, "com.plain");
    CHECK(!w.f.last_client_changed_ids);
    w.f.client_changed_ids = true;
    (void)start_service(alice, "com.changed");
    CHECK(w.f.last_client_changed_ids);
    close_world();
}

/* A service has services: they end with it, and it ends with its client. */
static void test_service_is_a_client(void)
{
    struct who inner = {0, 30, 501};
    pid_t innermost;

    open_world(0);
    fake_client_start(&w.f, alice.pid, alice.version);
    inner.pid = start_service(alice, "com.outer");
    fake_client_start(&w.f, inner.pid, inner.version);
    CHECK_INT(check_in(inner.pid, "com.outer"), 0);
    innermost = start_service(inner, "com.inner");
    CHECK_INT(look_up(alice, "com.inner", 0), BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK_INT(look_up(inner, "com.outer", 0), BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK_INT(w.rt.clients.count, 2);

    fake_client_exit(&w.f, alice.pid);
    turn();
    CHECK(fake_child_of(&w.f, inner.pid)->terminated);
    CHECK(!fake_child_of(&w.f, innermost)->terminated);
    CHECK_INT(look_up(inner, "com.inner", 0), 0);

    fake_client_exit(&w.f, inner.pid);
    child_exits(inner.pid, SIGTERM);
    turn();
    CHECK(fake_child_of(&w.f, innermost)->terminated);
    child_exits(innermost, SIGTERM);
    turn();
    check_clean();
    CHECK_INT(fake_live(&w.f, &w.rt), w.live);
    close_world();
}

static void test_shutdown(void)
{
    struct who late = {202, 9, 501};
    pid_t child;
    pid_t ending;

    open_world(0);
    fake_client_start(&w.f, alice.pid, alice.version);
    fake_client_start(&w.f, bob.pid, bob.version);
    fake_client_start(&w.f, late.pid, late.version);
    child = start_service(alice, "com.a.one");
    CHECK_INT(ask_bundle(alice, "com.a.two"), 0);
    ending = start_service(bob, "com.b.one");
    fake_client_exit(&w.f, bob.pid);
    turn();

    fake_add_signal(&w.f, SIGTERM);
    w.f.wake_mask = WAKE_SIGNAL;
    turn();
    CHECK(w.rt.shutting_down);
    CHECK(fake_child_of(&w.f, child)->terminated);
    CHECK_INT(w.rt.clients.count, 0);
    CHECK_INT(w.f.nwatches, 0);
    CHECK_INT(ask_bundle(late, "com.c.one"), BOOTSTRAP_UNKNOWN_SERVICE);

    /* launchd waits for the service of the client that ended before, too. */
    child_exits(child, EXITED(0));
    turn();
    CHECK_INT(w.rt.services_by_pid.count, 1);
    for (int i = 0; i < 4 && !fake_child_of(&w.f, ending)->killed; i++) {
        runtime_run(&w.rt, w.rt.loop_turns + 1);
    }
    CHECK(fake_child_of(&w.f, ending)->killed);
    child_exits(ending, SIGKILL);
    runtime_run(&w.rt, 0);
    check_clean();
    CHECK_INT(fake_live(&w.f, &w.rt), w.live);
    close_world();
}

/* Many clients end at once: a bounded number is closed in a turn, and none is lost. */
static void test_many_ends(void)
{
    const int count = 500;
    int turns = 0;

    open_world(0);
    for (int i = 0; i < count; i++) {
        struct who who = {1000 + i, 1, 501};

        fake_client_start(&w.f, who.pid, who.version);
        CHECK_INT(ask_bundle(who, "com.a.one"), 0);
    }
    for (int i = 0; i < count; i++) {
        fake_client_exit(&w.f, 1000 + i);
    }
    while (w.rt.clients.count != 0 && turns < count) {
        size_t before = w.rt.clients.count;

        runtime_turn(&w.rt, -1);
        CHECK(before - w.rt.clients.count <= 64);
        CHECK(w.rt.clients.count == 0 || w.f.last_wait_ms == 0);
        turns++;
    }
    CHECK(turns >= count / 64 && turns < count);
    check_clean();

    /* Ends that come while launchd sleeps are seen when it wakes, before any request. */
    for (int i = 0; i < 40; i++) {
        struct who who = {1000 + i, 2, 501};

        fake_client_start(&w.f, who.pid, who.version);
        CHECK_INT(ask_bundle(who, "com.a.one"), 0);
        fake_client_exit(&w.f, who.pid);
    }
    turn();
    check_clean();
    close_world();
}

static int activity(struct who who, bool keep)
{
    const struct activity_criteria once = {3600000, 0, 0, false};
    const struct activity_caller caller = {who.pid, who.version, who.uid};

    return keep ? activity_set(&w.rt, &caller, "a", &once) : activity_unset(&w.rt, &caller, "a");
}

/* A private domain and activities need the same watch, and none takes it from the other. */
static void test_watch_for_activities(void)
{
    struct who next = {alice.pid, 9, 501};

    /* Activities alone. */
    open_world(0);
    fake_client_start(&w.f, alice.pid, alice.version);
    CHECK_INT(activity(alice, true), 0);
    turn();
    CHECK_INT(w.f.nwatches, 1);
    fake_client_exit(&w.f, alice.pid);
    turn();
    CHECK(w.rt.activities == NULL);
    check_clean();

    /* What is left still hears of the end. */
    fake_client_start(&w.f, alice.pid, alice.version);
    CHECK_INT(activity(alice, true), 0);
    CHECK_INT(ask_bundle(alice, "com.a.one"), 0);
    CHECK_INT(activity(alice, false), 0);
    CHECK_INT(w.f.nwatches, 1);
    CHECK_INT(activity(alice, true), 0);
    fake_client_exit(&w.f, alice.pid);
    turn();
    CHECK(w.rt.activities == NULL);
    CHECK(domain_for(alice.pid) == NULL);
    check_clean();

    /* Both are of the old program, whichever of them the new one asks about first. */
    for (int first = 0; first < 2; first++) {
        next.version = 9 + (uint32_t)first;
        fake_client_start(&w.f, alice.pid, alice.version);
        CHECK_INT(activity(alice, true), 0);
        CHECK_INT(ask_bundle(alice, "com.a.one"), 0);
        fake_client_exec(&w.f, alice.pid, next.version);
        if (first == 0) {
            CHECK_INT(look_up(next, "com.a.one", 0), BOOTSTRAP_UNKNOWN_SERVICE);
        }
        else {
            CHECK_INT(activity(next, false), ENOENT);
        }
        CHECK(w.rt.activities == NULL);
        CHECK(domain_for(alice.pid) == NULL);
        CHECK_INT(w.f.nwatches, 0);
        CHECK_INT(w.f.nclient_ends, 0);
        /* The end of the old one does not touch what the new one makes. */
        CHECK_INT(activity(next, true), 0);
        CHECK_INT(ask_bundle(next, "com.a.one"), 0);
        turn();
        CHECK(w.rt.activities != NULL);
        CHECK(domain_for(alice.pid) != NULL);
        fake_client_exit(&w.f, alice.pid);
        turn();
        CHECK(w.rt.activities == NULL);
        check_clean();
    }

    /* The process is found to be gone when it is watched for the other. */
    fake_client_start(&w.f, alice.pid, alice.version);
    CHECK_INT(ask_bundle(alice, "com.a.one"), 0);
    w.f.watch_error = ESRCH;
    CHECK_INT(activity(alice, true), ESRCH);
    CHECK(domain_for(alice.pid) == NULL);
    check_clean();
    CHECK_INT(activity(alice, true), 0);
    w.f.watch_error = ESRCH;
    CHECK(ask_bundle(alice, "com.a.one") != 0);
    CHECK(w.rt.activities == NULL);
    check_clean();
    close_world();
}

static void test_cycles(void)
{
    long live = 0;

    open_world(0);
    for (uint32_t i = 1; i <= 10000; i++) {
        struct who who = {200 + (pid_t)(i % 3), i, 501};
        pid_t child;

        fake_client_start(&w.f, who.pid, who.version);
        child = start_service(who, "com.cycle");
        CHECK_INT(check_in(child, "com.cycle"), 0);
        fake_client_exit(&w.f, who.pid);
        if (i % 2 == 0) {
            turn();
        }
        child_exits(child, EXITED(0));
        turn();
        turn();
        check_clean();
        if (i == 100) {
            live = fake_live(&w.f, &w.rt);
        }
        w.f.nkills = 0;
        w.f.now_ms += 10;
    }
    CHECK_INT(fake_live(&w.f, &w.rt), live);
    CHECK_INT(w.rt.timers.first != NULL, 0);
    CHECK_INT(w.f.nclient_ends, 0);
    close_world();
}

static double now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

struct cost {
    double look_up;
    double life; /* a client appears, asks for a service and ends */
};

static struct cost cost_among(int count)
{
    struct cost best = {1e18, 1e18};
    const int n = 500;

    open_world(8192);
    for (int i = 0; i < count; i++) {
        struct who who = {1000 + i, 1, 501 + (uid_t)i / 500};

        fake_client_start(&w.f, who.pid, who.version);
        CHECK_INT(ask_bundle(who, "com.a.one"), 0);
    }
    for (int round = 0; round < 9; round++) {
        double start = now_ns();
        double spent;

        for (int i = 0; i < n; i++) {
            struct who who = {1000 + i * 7919 % count, 1, 501 + (uid_t)(i * 7919 % count) / 500};

            CHECK_INT(ask_bundle(who, "com.a.one"), 0);
            CHECK_INT(look_up(who, "com.a.one", 0), 0);
        }
        spent = (now_ns() - start) / n;
        best.look_up = spent < best.look_up ? spent : best.look_up;

        start = now_ns();
        for (int i = 0; i < n; i++) {
            struct who who = {900, (uint32_t)i, 400};

            fake_client_start(&w.f, who.pid, who.version);
            CHECK_INT(ask_bundle(who, "com.a.one"), 0);
            fake_client_exit(&w.f, who.pid);
            turn();
        }
        spent = (now_ns() - start) / n;
        best.life = spent < best.life ? spent : best.life;
    }
    close_world();
    return best;
}

static void test_cost_does_not_grow(void)
{
    struct cost few = cost_among(20);
    struct cost many = cost_among(1000);

    printf("client cost: look-ups %.0f ns among 20 clients, %.0f ns among 1000; "
           "a client's life %.0f ns, %.0f ns\n",
           few.look_up, many.look_up, few.life, many.life);
    CHECK(many.look_up < few.look_up * 10);
    CHECK(many.life < few.life * 10);
}

/* ---- any order of everything ---- */

#define FUZZ_CLIENTS 6
#define FUZZ_NAMES 5

static uint64_t rng_state;

static uint32_t rng(uint32_t below)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return (uint32_t)(rng_state >> 32) % below;
}

/* Everything launchd keeps about clients agrees with everything else. */
static bool check_world(void)
{
    int before = failures;
    size_t domains = 0;
    size_t names = 0;
    size_t running = 0;
    size_t counted = 0;

    for (size_t i = 0; i < process_map_buckets(&w.rt.clients); i++) {
        for (struct map_node *n = process_map_bucket(&w.rt.clients, i); n != NULL; n = n->next) {
            const struct domain *domain = MAP_ENTRY(n, struct domain, by_client);
            const struct fake_client *c = &w.f.clients[domain->client.pid % FAKE_MAX_CLIENTS];

            domains++;
            CHECK(!domain->ended && domain->count > 0 && domain->count <= CLIENT_SERVICES_MAX);
            CHECK(c->watched && c->watched_version == domain->client.pid_version);
            for (const struct service *s = domain->services; s != NULL; s = s->next) {
                const struct endpoint *ep =
                    endpoint_find_in(w.rt.endpoints, domain->scope, s->def.label);

                CHECK(s->domain == domain && !s->remove_requested);
                CHECK((ep != NULL) == !s->refused);
                CHECK(ep == NULL || ep->owner->id == s->id);
                names += ep != NULL;
            }
        }
    }
    for (size_t i = 0; i < process_map_buckets(&w.rt.services_by_id); i++) {
        for (struct map_node *n = process_map_bucket(&w.rt.services_by_id, i); n != NULL;
             n = n->next) {
            const struct service *s = MAP_ENTRY(n, struct service, by_id);
            const struct fake_child *c = s->pid > 0 ? fake_child_of(&w.f, s->pid) : NULL;

            CHECK((s->pid > 0) == (c != NULL));
            running += c != NULL;
            CHECK(!s->refused || s->pid == 0);
            if (s->domain->ended) {
                CHECK(s->state == STATE_EXITING && s->remove_requested);
                CHECK(c != NULL && c->terminated);
            }
        }
    }
    for (size_t i = 0; i < process_map_buckets(&w.rt.usages); i++) {
        for (struct map_node *n = process_map_bucket(&w.rt.usages, i); n != NULL; n = n->next) {
            counted++;
        }
    }
    CHECK_INT(domains, w.rt.clients.count);
    CHECK_INT(domains, w.f.nwatches);
    CHECK_INT(running, w.rt.services_by_pid.count);
    CHECK((counted == 0) == (w.rt.services_by_id.count == 0));
    CHECK_INT(endpoint_count(w.rt.endpoints), names + 1);
    CHECK_INT(fake_live_ports(&w.f), w.ports + 2 * names);
    CHECK_INT(fake_bad_releases(&w.f), 0);
    return failures == before;
}

static void fuzz_step(struct who *clients, uint32_t *version)
{
    static const char *const names[FUZZ_NAMES] = {"com.a", "com.b", "com.c", "com.d",
                                                  "com.apple.xpc.launchd.domain.system"};
    static const int errors[] = {EPERM, ENOENT, ENOMEM, EAGAIN, EINVAL, EMFILE};
    struct who *client = &clients[rng(FUZZ_CLIENTS)];
    const char *name = names[rng(FUZZ_NAMES)];
    const struct fake_client *process = &w.f.clients[client->pid];
    struct fake_child *child =
        w.f.nchildren > 0 ? &w.f.children[rng((uint32_t)w.f.nchildren)] : NULL;
    struct domain *domain = domain_for(client->pid);
    int r;

    if (child != NULL && (child->reaped || child->exited)) {
        child = NULL;
    }
    switch (rng(16)) {
    case 0:
    case 1:
    case 2:
        r = rng(8) == 0 ? ask_path(*client, name, "/else/where.xpc") : ask_bundle(*client, name);
        /* A process that is gone or has another program now gets nothing. */
        CHECK(r != 0 || (process->pid == client->pid && process->version == client->version) ||
              domain != NULL);
        break;
    case 3:
        (void)look_up(*client, name, rng(2) != 0 ? BOOTSTRAP_PER_PID_SERVICE : 0);
        break;
    case 4:
    case 5:
        if (domain != NULL) {
            struct endpoint *ep = endpoint_find_in(w.rt.endpoints, domain->scope, name);

            if (ep != NULL) {
                fake_send_message(&w.f, ep->port);
            }
        }
        break;
    case 6:
    case 7:
        if (child != NULL) {
            (void)check_in(child->pid, name);
        }
        break;
    case 8:
        if (child != NULL) {
            child_exits(child->pid, rng(2) != 0 ? EXITED((int)rng(3)) : SIGSEGV);
        }
        break;
    case 9:
        if (child != NULL) {
            fake_kill_process(&w.f, child->pid);
            fake_fail_child(&w.f, child->pid, "bundle", errors[rng(6)]);
        }
        break;
    case 10:
        if (process->pid == client->pid) {
            fake_client_exit(&w.f, client->pid);
        }
        break;
    case 11:
        /* The pid is used again, or the client calls exec. */
        if (process->pid == client->pid) {
            fake_client_exec(&w.f, client->pid, ++*version);
        }
        else {
            fake_client_start(&w.f, client->pid, ++*version);
        }
        client->version = *version;
        client->uid = 501 + rng(2);
        break;
    case 12:
        w.f.now_ms += rng(4) == 0 ? 20000 : rng(500);
        break;
    case 13:
        w.f.spawn_error = rng(3) == 0 ? errors[2 + rng(4)] : 0;
        break;
    case 14:
        if (rng(2) == 0) {
            w.f.fail_at = w.f.alloc_calls + 1 + rng(12);
        }
        else {
            w.f.fail_port_at = 1 + rng(3);
        }
        break;
    default:
        break;
    }
    if (rng(3) == 0) {
        turn();
    }
}

static void fuzz_run(uint64_t seed, int steps)
{
    struct who clients[FUZZ_CLIENTS];
    uint32_t version = 0;

    rng_state = seed * 0x9e3779b97f4a7c15ull | 1;
    open_world(0);
    for (int i = 0; i < FUZZ_CLIENTS; i++) {
        clients[i] = (struct who){3000 + i, ++version, 501};
        fake_client_start(&w.f, clients[i].pid, clients[i].version);
    }
    for (int i = 0; i < steps; i++) {
        fuzz_step(clients, &version);
        if (!check_world()) {
            printf("seed %llu, step %d\n", (unsigned long long)seed, i);
            break;
        }
    }
    if (seed % 2 == 0) {
        /* Everyone leaves: nothing may stay. */
        w.f.spawn_error = 0;
        w.f.fail_at = 0;
        for (int i = 0; i < FUZZ_CLIENTS; i++) {
            if (w.f.clients[clients[i].pid].pid != 0) {
                fake_client_exit(&w.f, clients[i].pid);
            }
        }
        turn();
        for (size_t i = 0; i < w.f.nchildren; i++) {
            if (!w.f.children[i].reaped) {
                child_exits(w.f.children[i].pid, SIGTERM);
            }
        }
        turn();
        turn();
        check_clean();
    }
    close_world();
}

static void test_fuzz(void)
{
    const char *seconds = getenv("LAUNCHD_DOMAIN_FUZZ_SECONDS");
    double end = now_ns() + (seconds != NULL ? atof(seconds) : 0) * 1e9;
    uint64_t seed = 1;

    for (; seed <= 300 || now_ns() < end; seed++) {
        int before = failures;

        fuzz_run(seed, 1000);
        if (failures != before) {
            printf("client fuzzer: failed with seed %llu\n", (unsigned long long)seed);
            return;
        }
    }
    printf("client fuzzer: %llu runs\n", (unsigned long long)(seed - 1));
}

void run_process_tests(void)
{
    test_look_up_and_start();
    test_bad_requests();
    test_two_clients();
    test_client_exit();
    test_new_version();
    test_end_seen_by_watch();
    test_watch_for_activities();
    test_refusal();
    test_client_ends_in_setup();
    test_spawn_error();
    test_start_burst();
    test_limits();
    test_held_set_ups();
    test_shortage_order();
    test_failures();
    test_end_without_memory();
    test_dropped_privileges();
    test_service_after_dropped_privileges();
    test_process_limit();
    test_changed_ids();
    test_service_is_a_client();
    test_shutdown();
    test_many_ends();
    test_cycles();
    test_cost_does_not_grow();
    test_fuzz();
}
