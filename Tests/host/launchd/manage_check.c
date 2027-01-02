/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The domains of users, what requests do to services, and the files with what is
 * enabled (Services/launchd/src/manage.c, store.c) with the whole runtime around them.
 */

#include "check.h"
#include "endpoint.h"
#include "fake_platform.h"
#include "manage.h"
#include "store.h"
#include "usage.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>

#define EXITED(code) (((code) & 0xff) << 8)
#define USER 501
#define OTHER_USER 502

struct answer {
    struct service_waiter waiter;
    int calls;
    int error;
    pid_t pid;
    struct exit_record exit;
};

struct saved {
    struct override_waiter waiter;
    int calls;
    int error;
};

static struct fake_platform f;
static struct runtime rt;
static size_t ports; /* what launchd has without any user */
static long live;

static void answered(struct service_waiter *waiter, int error, pid_t pid)
{
    struct answer *a = (struct answer *)waiter;

    a->calls++;
    a->error = error;
    a->pid = pid;
    a->exit = (struct exit_record){0};
    if (waiter->condition == SERVICE_ENDS && waiter->exit != NULL) {
        a->exit = *waiter->exit;
    }
}

static void saved_answered(struct override_waiter *waiter, int error)
{
    struct saved *s = (struct saved *)waiter;

    s->calls++;
    s->error = error;
}

static struct service_waiter *ask(struct answer *a)
{
    memset(a, 0, sizeof(*a));
    /* What a caller left there must not matter. */
    a->waiter.after = 12345;
    a->waiter.done = answered;
    return &a->waiter;
}

static struct override_waiter *ask_saved(struct saved *s)
{
    memset(s, 0, sizeof(*s));
    s->waiter.done = saved_answered;
    return &s->waiter;
}

static void turn(void)
{
    runtime_turn(&rt, 0);
}

static void open_world(void)
{
    fake_platform_init(&f);
    f.now_ms = 1000;
    CHECK_INT(runtime_init(&rt, &f.p, NULL, 0), 0);
    CHECK_INT(runtime_load(&rt), 0);
    ports = fake_live_ports(&f);
    live = fake_live(&f, &rt);
}

static void close_world(void)
{
    runtime_free(&rt);
    CHECK_INT(f.live, 0);
    CHECK_INT(fake_live_ports(&f), 0);
    CHECK_INT(fake_bad_releases(&f), 0);
    fake_platform_free(&f);
}

static struct target target_of(const char *text)
{
    struct target target;

    CHECK_INT(target_parse(text, &target), 0);
    return target;
}

static struct domain *domain(const char *text)
{
    struct target target = target_of(text);

    return manage_find_domain(&rt, &target);
}

static struct service *service(const char *text)
{
    struct target target = target_of(text);

    return manage_find_service(&rt, &target);
}

static int create(const char *text, struct answer *a)
{
    struct target target = target_of(text);

    return manage_create_domain(&rt, &target, ask(a));
}

/* The domain, ready for services. */
static struct domain *make(const char *text)
{
    struct answer a;

    CHECK_INT(create(text, &a), 0);
    turn();
    if (f.state_running) {
        fake_state_end(&f, ENOENT, NULL);
        turn();
    }
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, 0);
    return domain(text);
}

static int load_text(struct domain *d, const char *keys, struct service **out)
{
    char text[2048];
    const char *why = NULL;
    struct service *svc = NULL;
    int error;

    snprintf(text, sizeof(text),
             "<plist><dict><key>ProgramArguments</key><array><string>/bin/job</string></array>"
             "%s</dict></plist>",
             keys);
    error = manage_load(&rt, d, (const unsigned char *)text, strlen(text), false, &svc, &why);
    CHECK((error == 0) == (svc != NULL));
    CHECK(error == 0 || why != NULL);
    if (out != NULL) {
        *out = svc;
    }
    return error;
}

#define LABEL(name) "<key>Label</key><string>" name "</string>"
#define ANY_SESSION                                                                                \
    "<key>LimitLoadToSessionType</key><array><string>Aqua</string><string>Background</string>"     \
    "</array>"
#define NAMES(name) "<key>MachServices</key><dict><key>" name "</key><true/></dict>"

static struct service *load(struct domain *d, const char *keys)
{
    struct service *svc = NULL;

    CHECK_INT(load_text(d, keys, &svc), 0);
    return svc;
}

static struct endpoint_request request_from(uid_t uid, uint64_t scope,
                                            enum endpoint_routine routine, const char *name)
{
    struct endpoint_request req;

    memset(&req, 0, sizeof(req));
    req.routine = routine;
    req.pid = 4000;
    req.euid = uid;
    req.token[0] = uid;
    req.token[1] = uid;
    req.token[2] = 20;
    req.token[3] = uid;
    req.token[5] = 4000;
    req.token[7] = 9;
    req.domain = scope;
    req.name = name;
    return req;
}

/* Which port a look-up gives: the token's root, or 0 with *error. */
static bootstrap_port_t look_up(uid_t uid, uint64_t scope, const char *name, uint64_t flags,
                                int *error)
{
    struct endpoint_request req = request_from(uid, scope, ENDPOINT_ROUTINE_LOOK_UP, name);
    struct endpoint_reply rep;

    req.flags = flags;
    *error = endpoint_request(rt.endpoints, &req, &rep);
    return *error == 0 ? rep.port : 0;
}

static bool finds(uid_t uid, uint64_t scope, const char *name, uint64_t owner_scope)
{
    const struct endpoint *ep = endpoint_find_in(rt.endpoints, owner_scope, name);
    uint32_t before = ep != NULL ? fake_port_ext_sends(&f, ep->port) : 0;
    int error;
    bootstrap_port_t port = look_up(uid, scope, name, 0, &error);
    bool found = ep != NULL && error == 0 && fake_port_ext_sends(&f, ep->port) == before + 1;

    if (error == 0) {
        fake_release_send(&f, port);
    }
    return found;
}

static bool has_env(const char *entry)
{
    for (int i = 0; i < f.last_envc; i++) {
        if (strcmp(f.last_env[i], entry) == 0) {
            return true;
        }
    }
    return false;
}

static int domain_port(uid_t uid, uid_t audit, uint64_t scope, enum endpoint_routine routine,
                       bootstrap_port_t want)
{
    struct endpoint_request req = request_from(uid, scope, routine, "Background");
    struct endpoint_reply rep;
    uint32_t before = want != 0 ? fake_port_ext_sends(&f, want) : 0;
    int error;

    req.token[0] = audit;
    error = endpoint_request(rt.endpoints, &req, &rep);
    if (error == 0) {
        if (want != 0) {
            CHECK_INT(fake_port_ext_sends(&f, want), before + 1);
        }
        fake_release_send(&f, rep.port);
    }
    return error;
}

/* ---- domains ---- */

static void test_create(void)
{
    struct answer a;
    struct answer b;
    struct domain *user;
    struct domain *gui;
    struct target system = target_of("system");
    struct target process = target_of("pid/77");

    open_world();
    CHECK_INT(manage_create_domain(&rt, &system, ask(&a)), EALREADY);
    CHECK_INT(manage_create_domain(&rt, &process, ask(&a)), ENOTSUP);
    CHECK_INT(a.calls, 0);

    /* It takes services once the saved state of its user is known. */
    CHECK_INT(create("user/501", &a), 0);
    CHECK_INT(a.calls, 0);
    turn();
    CHECK(f.state_running && !f.state_write);
    CHECK_INT(strcmp(f.state_name, "disabled.501.plist"), 0);
    user = domain("user/501");
    CHECK(user != NULL && user->scope != 0 && user->port != 0);
    CHECK_INT(load_text(user, LABEL("x") ANY_SESSION, NULL), EAGAIN);
    CHECK_INT(create("user/501", &b), EALREADY);
    CHECK_INT(b.calls, 0);
    fake_state_end(&f, ENOENT, NULL);
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, 0);

    /* gui shares the state, and has user as its parent. */
    CHECK_INT(create("gui/501", &a), 0);
    CHECK_INT(a.calls, 1);
    CHECK_INT(f.state_runs, 1);
    gui = domain("gui/501");
    CHECK(gui != NULL && gui != user && gui->scope != user->scope);
    CHECK(manage_parent(&rt, gui) == user);
    CHECK(manage_parent(&rt, user) == &rt.system);
    CHECK(manage_overrides(&rt, gui) == manage_overrides(&rt, user));
    CHECK(manage_domain_of_scope(&rt, gui->scope) == gui);
    CHECK(manage_domain_of_scope(&rt, 0) == &rt.system);
    CHECK(manage_domain_of_scope(&rt, 999) == NULL);
    manage_target_of(gui, &process);
    CHECK(process.kind == DOMAIN_GUI && process.uid == USER && process.pid == 0);

    /* gui makes the user domain that is missing. */
    gui = make("gui/502");
    CHECK(gui != NULL && manage_parent(&rt, gui) == domain("user/502"));
    CHECK_INT(rt.domains_by_scope.count, 4);

    /* No port is left, for the first domain or for the second one. */
    for (long at = 1; at <= 2; at++) {
        f.fail_port_at = at;
        CHECK_INT(create("gui/503", &a), ENOMEM);
        CHECK(domain("user/503") == NULL && domain("gui/503") == NULL);
    }
    CHECK_INT(a.calls, 0);
    f.fail_port_at = 1;
    CHECK_INT(domain_port(0, 504, 0, ENDPOINT_ROUTINE_SWITCH_SESSION, 0), BOOTSTRAP_NO_MEMORY);
    CHECK_INT(rt.domains_by_scope.count, 4);
    close_world();
}

static void test_no_more_domains(void)
{
    struct answer a;
    char text[32];

    open_world();
    for (unsigned i = 0; i < DOMAINS_MAX - 1; i++) {
        snprintf(text, sizeof(text), "user/%u", 1000 + i);
        CHECK(make(text) != NULL);
    }
    /* Room for one and not for two: nothing is left of the first. */
    CHECK_INT(create("gui/9999", &a), ENOSPC);
    CHECK(domain("user/9999") == NULL);
    CHECK_INT(rt.domains_by_scope.count, DOMAINS_MAX - 1);
    CHECK(make("user/9999") != NULL);
    CHECK_INT(create("user/10000", &a), ENOSPC);
    CHECK_INT(a.calls, 0);
    close_world();
}

static void test_end(void)
{
    struct answer created;
    struct answer ended;
    struct answer again;
    struct domain *user;
    struct service *idle;
    struct service *job;
    uint64_t scope;
    pid_t pid;
    int error;

    open_world();
    user = make("user/501");
    CHECK(make("gui/501") != NULL);
    CHECK_INT(manage_end_domain(&rt, &rt.system, ask(&ended)), ENOTSUP);
    CHECK_INT(manage_end_domain(&rt, user, ask(&ended)), EBUSY);
    /* Without services it ends at once. */
    CHECK_INT(manage_end_domain(&rt, domain("gui/501"), ask(&ended)), 0);
    CHECK_INT(ended.calls, 1);
    CHECK_INT(ended.error, 0);
    CHECK(domain("gui/501") == NULL);

    idle = load(user, LABEL("idle") ANY_SESSION NAMES("svc.idle"));
    job = load(user, LABEL("job") ANY_SESSION NAMES("svc.job") "<key>RunAtLoad</key><true/>");
    CHECK(idle != NULL && job != NULL && job->pid > 0);
    pid = job->pid;
    scope = user->scope;
    CHECK(finds(USER, scope, "svc.job", scope));
    CHECK_INT(manage_end_domain(&rt, user, ask(&ended)), 0);
    /* No name of it is found, no request reaches it, and it cannot be made yet. */
    CHECK_INT(ended.calls, 0);
    CHECK(domain("user/501") == NULL);
    CHECK(manage_domain_of_scope(&rt, scope)->ended);
    look_up(USER, scope, "svc.idle", 0, &error);
    CHECK_INT(error, BOOTSTRAP_UNKNOWN_SERVICE);
    look_up(USER, scope, "svc.job", 0, &error);
    CHECK_INT(error, BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK_INT(create("user/501", &created), EBUSY);
    CHECK_INT(create("gui/501", &created), EBUSY);
    /* What the system has is found still, for the jobs that end. */
    (void)load(&rt.system, LABEL("sys") NAMES("svc.sys"));
    CHECK(finds(USER, scope, "svc.sys", 0));
    CHECK_INT(manage_remove(&rt, service("system/sys"), ask(&again)), 0);
    CHECK_INT(again.calls, 1);
    CHECK(fake_child_of(&f, pid)->terminated);
    fake_exit_child(&f, pid, 0);
    turn();
    CHECK_INT(ended.calls, 1);
    CHECK_INT(ended.error, 0);
    CHECK_INT(fake_live_ports(&f), ports);
    CHECK_INT(fake_live(&f, &rt), live);
    CHECK_INT(rt.services_by_id.count, 0);

    /* One that ends before it is ready: who made it hears so. */
    CHECK_INT(create("user/501", &again), 0);
    CHECK_INT(manage_end_domain(&rt, domain("user/501"), ask(&ended)), 0);
    CHECK_INT(again.calls, 1);
    CHECK_INT(again.error, ECANCELED);
    CHECK_INT(ended.calls, 1);
    turn();
    CHECK(!f.state_running); /* nobody needs the file */
    CHECK_INT(fake_live(&f, &rt), live);
    close_world();
}

/* The file is being read when the last domain goes, and when a new one comes. */
static void test_end_while_reading(void)
{
    struct answer a;
    struct answer b;

    open_world();
    CHECK_INT(create("user/501", &a), 0);
    turn();
    CHECK(f.state_running);
    CHECK_INT(manage_end_domain(&rt, domain("user/501"), ask(&b)), 0);
    CHECK_INT(b.calls, 1);
    CHECK_INT(create("user/501", &a), 0);
    fake_state_end(&f, 0, "<plist><dict><key>j</key><true/></dict></plist>");
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(overrides_get(manage_overrides(&rt, domain("user/501")), "j"), OVERRIDE_DISABLED);
    CHECK_INT(manage_end_domain(&rt, domain("user/501"), ask(&b)), 0);
    CHECK_INT(create("user/501", &a), 0);
    turn();
    CHECK(f.state_running);
    CHECK_INT(manage_end_domain(&rt, domain("user/501"), ask(&b)), 0);
    fake_state_end(&f, ENOENT, NULL);
    turn();
    CHECK_INT(fake_live(&f, &rt), live);
    close_world();
}

/* ---- names ---- */

static void test_look_up(void)
{
    struct domain *user;
    struct domain *gui;
    struct service *system_job;
    bootstrap_port_t port;
    int error;

    open_world();
    system_job = load(&rt.system, LABEL("sys") NAMES("svc.both"));
    CHECK(system_job != NULL);
    user = make("user/501");
    gui = make("gui/501");
    (void)load(user, LABEL("u") ANY_SESSION NAMES("svc.both"));
    (void)load(user, LABEL("u2") ANY_SESSION NAMES("svc.user"));
    (void)load(gui, LABEL("g") NAMES("svc.gui"));

    /* From inside to outside. */
    CHECK(finds(USER, gui->scope, "svc.gui", gui->scope));
    CHECK(finds(USER, gui->scope, "svc.user", user->scope));
    CHECK(finds(USER, gui->scope, "svc.both", user->scope));
    CHECK(finds(USER, user->scope, "svc.both", user->scope));
    CHECK(finds(USER, 0, "svc.both", 0));
    CHECK(finds(0, gui->scope, "svc.gui", gui->scope));
    /* Not from outside to inside. */
    look_up(USER, user->scope, "svc.gui", 0, &error);
    CHECK_INT(error, BOOTSTRAP_UNKNOWN_SERVICE);
    look_up(USER, 0, "svc.user", 0, &error);
    CHECK_INT(error, BOOTSTRAP_UNKNOWN_SERVICE);
    /* A stranger with the port sees what the system has. */
    look_up(OTHER_USER, gui->scope, "svc.gui", 0, &error);
    CHECK_INT(error, BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK(finds(OTHER_USER, gui->scope, "svc.both", 0));
    /* A privileged look-up is never given a user's name. */
    port = look_up(USER, gui->scope, "svc.both", BOOTSTRAP_PRIVILEGED_SERVER, &error);
    CHECK_INT(error, 0);
    fake_release_send(&f, port);
    look_up(0, gui->scope, "svc.gui", BOOTSTRAP_PRIVILEGED_SERVER, &error);
    CHECK_INT(error, BOOTSTRAP_UNKNOWN_SERVICE);
    close_world();
}

static void test_domain_ports(void)
{
    struct domain *user;
    struct domain *gui;
    const struct endpoint *system;

    open_world();
    user = make("user/501");
    gui = make("gui/501");
    system = endpoint_find(rt.endpoints, SYSTEM_DOMAIN_NAME);
    CHECK_INT(domain_port(0, 0, gui->scope, ENDPOINT_ROUTINE_PARENT, user->port), 0);
    CHECK_INT(domain_port(0, 0, user->scope, ENDPOINT_ROUTINE_PARENT, system->port), 0);
    CHECK_INT(domain_port(0, 0, 0, ENDPOINT_ROUTINE_PARENT, system->port), 0);
    CHECK_INT(domain_port(USER, USER, gui->scope, ENDPOINT_ROUTINE_PARENT, 0),
              BOOTSTRAP_NOT_PRIVILEGED);
    /* The audit user says whose session it is, and its domain is made. */
    CHECK_INT(domain_port(0, USER, 0, ENDPOINT_ROUTINE_SWITCH_SESSION, user->port), 0);
    CHECK_INT(domain_port(0, 777, 0, ENDPOINT_ROUTINE_SWITCH_SESSION, 0), 0);
    CHECK(domain("user/777") != NULL);
    CHECK_INT(domain_port(0, (uid_t)-1, 0, ENDPOINT_ROUTINE_SWITCH_SESSION, 0), 0);
    CHECK(domain("user/0") != NULL && domain("user/4294967294") == NULL);
    CHECK_INT(domain_port(USER, USER, 0, ENDPOINT_ROUTINE_SWITCH_SESSION, 0),
              BOOTSTRAP_NOT_PRIVILEGED);
    close_world();
}

/* An XPC service sees the names that its client sees. */
static void test_private_service_port(void)
{
    struct domain *gui;
    struct endpoint_request req;
    struct endpoint_reply rep;
    bootstrap_port_t port;

    open_world();
    gui = make("gui/501");
    port = gui->port;
    for (int stranger = 0; stranger < 2; stranger++) {
        req = request_from(stranger ? OTHER_USER : USER, gui->scope,
                           ENDPOINT_ROUTINE_LOOK_UP_BUNDLE, "com.example.w");
        req.pid = 4000 + stranger;
        req.path = "/Applications/App.app/Contents/XPCServices/com.example.w.xpc";
        fake_client_start(&f, req.pid, req.token[7]);
        CHECK_INT(endpoint_request(rt.endpoints, &req, &rep), 0);
        (void)fake_send_message(
            &f, endpoint_find_in(rt.endpoints, rt.next_scope, "com.example.w")->port);
        turn();
        turn();
        CHECK_INT(f.spawn_calls, stranger + 1);
        CHECK_INT(f.last_bootstrap_port, stranger ? 0 : port);
        CHECK(!f.last_for_user && f.last_groups_set);
        fake_release_send(&f, rep.port);
        fake_client_exit(&f, req.pid);
        fake_exit_child(&f, f.last_pid, 0);
        turn();
    }
    CHECK_INT(rt.clients.count, 0);
    close_world();
}

/* ---- loading ---- */

static void test_load(void)
{
    static const char *const env[] = {"HOME=/var/root", "USER=root", "BASE=1"};
    struct domain *user;
    struct domain *gui;
    struct service *svc;
    const char *why;

    open_world();
    for (size_t i = 0; i < 3; i++) {
        f.env_base[i] = env[i];
    }
    user = make("user/501");
    gui = make("gui/501");
    /* Without the key a job is for Aqua. */
    CHECK_INT(load_text(user, LABEL("a"), NULL), MANAGE_WRONG_SESSION);
    CHECK_INT(load_text(gui, LABEL("a"), NULL), 0);
    CHECK_INT(load_text(gui, LABEL("a"), NULL), EALREADY);
    CHECK_INT(load_text(gui, "", NULL), EINVAL);
    CHECK_INT(load_text(gui, LABEL("a/b"), NULL), EINVAL);
    CHECK_INT(load_text(gui, LABEL("b") "<key>LimitLoadToSessionType</key><true/>", NULL), EINVAL);
    CHECK_INT(manage_load(&rt, gui, (const unsigned char *)"junk", 4, false, &svc, &why), EINVAL);
    CHECK_INT(gui->count, 1);
    /* system does not look at the key. */
    CHECK_INT(load_text(&rt.system, LABEL("s") "<key>LimitLoadToSessionType</key><true/>", NULL),
              0);

    /* What only root may ask for is not taken over. The unknown user is no error here. */
    CHECK_INT(environment_set(&gui->environment, &rt.mem, "FROM", "domain"), 0);
    CHECK_INT(environment_set(&gui->environment, &rt.mem, "OWN", "domain"), 0);
    CHECK_INT(environment_set(&gui->environment, &rt.mem, "XPC_SERVICE_NAME", "false"), 0);
    CHECK_INT(environment_set(&user->environment, &rt.mem, "PARENT", "1"), 0);
    svc = load(gui, LABEL("root-keys") "<key>RunAtLoad</key><true/>"
                                       "<key>UserName</key><string>nobody-here</string>"
                                       "<key>GroupName</key><string>wheel</string>"
                                       "<key>RootDirectory</key><string>/tmp</string>"
                                       "<key>Nice</key><integer>-5</integer>"
                                       "<key>HardResourceLimits</key><dict>"
                                       "<key>NumberOfFiles</key><integer>9</integer></dict>"
                                       "<key>EnvironmentVariables</key><dict><key>OWN</key>"
                                       "<string>job</string></dict>");
    CHECK(svc != NULL && svc->state == STATE_RUNNING);
    CHECK(f.last_for_user && f.last_user_set);
    CHECK_INT(f.last_uid, USER);
    CHECK_INT(f.last_bootstrap_port, gui->port);
    CHECK(!f.last_init_groups && !f.last_nice_set);
    CHECK(!f.last_limits[LIMIT_NOFILE].have_hard);
    CHECK(has_env("FROM=domain") && has_env("OWN=job") && has_env("BASE=1"));
    CHECK(has_env("XPC_SERVICE_NAME=root-keys") && has_env("PATH=" DEFAULT_PATH));
    CHECK_INT(f.last_envc, 5); /* not root's HOME and USER, and nothing of the parent */
    CHECK_INT(strcmp(manage_because(svc), "speculative"), 0);

    svc = load(&rt.system, LABEL("sys") "<key>KeepAlive</key><true/>");
    CHECK(!f.last_for_user && !f.last_user_set && f.last_bootstrap_port == 0);
    CHECK(has_env("HOME=/var/root") && !has_env("FROM=domain"));
    CHECK_INT(strcmp(manage_because(svc), "inefficient"), 0);
    close_world();
}

static void test_too_many_services(void)
{
    struct domain *gui;
    char keys[64];

    open_world();
    gui = make("gui/501");
    for (unsigned i = 0; i < DOMAIN_SERVICES_MAX; i++) {
        snprintf(keys, sizeof(keys), LABEL("job.%u"), i);
        CHECK_INT(load_text(gui, keys, NULL), 0);
    }
    CHECK_INT(load_text(gui, LABEL("more"), NULL), ENOSPC);
    CHECK_INT(gui->count, DOMAIN_SERVICES_MAX);
    CHECK_INT(load_text(&rt.system, LABEL("more"), NULL), 0);
    close_world();
}

static void test_limits(void)
{
    struct limit limit = {true, 10, true, 20, false};
    struct service *svc;

    open_world();
    f.launchd_limit = (struct limit){true, 256, true, -1, false};
    CHECK_INT(manage_limit_get(&rt, LIMIT_NOFILE, &limit), 0);
    CHECK(limit.soft == 256 && limit.hard == -1);
    limit = (struct limit){true, 30, true, 20, false};
    CHECK_INT(manage_limit_set(&rt, LIMIT_NOFILE, &limit), EINVAL);
    limit = (struct limit){true, -1, true, 20, false};
    CHECK_INT(manage_limit_set(&rt, LIMIT_NOFILE, &limit), EINVAL);
    limit = (struct limit){true, 10, false, 0, false};
    CHECK_INT(manage_limit_set(&rt, LIMIT_NOFILE, &limit), EINVAL);
    limit = (struct limit){true, 10, true, 20, false};
    CHECK_INT(manage_limit_set(&rt, LIMIT_COUNT, &limit), EINVAL);
    CHECK_INT(manage_limit_get(&rt, LIMIT_COUNT, &limit), EINVAL);
    CHECK_INT(manage_limit_set(&rt, LIMIT_NOFILE, &limit), 0);
    memset(&limit, 0, sizeof(limit));
    CHECK_INT(manage_limit_get(&rt, LIMIT_NOFILE, &limit), 0);
    CHECK(limit.soft == 10 && limit.hard == 20);
    /* The job's own word comes first. */
    svc = load(&rt.system, LABEL("l") "<key>RunAtLoad</key><true/><key>SoftResourceLimits</key>"
                                      "<dict><key>NumberOfFiles</key><integer>7</integer></dict>");
    CHECK(svc != NULL && f.last_limits[LIMIT_NOFILE].soft == 7);
    CHECK_INT(f.last_limits[LIMIT_NOFILE].hard, 20);
    (void)load(&rt.system, LABEL("n") "<key>RunAtLoad</key><true/>");
    CHECK(f.last_limits[LIMIT_NOFILE].have_soft && f.last_limits[LIMIT_NOFILE].soft == 10);
    CHECK(!f.last_limits[LIMIT_CORE].have_soft && !f.last_limits[LIMIT_CORE].have_hard);
    close_world();
}

/* ---- starting, stopping, removing ---- */

static void test_start(void)
{
    struct answer a;
    struct answer b;
    struct service *svc;
    pid_t first;

    open_world();
    f.hold_set_up = true;
    svc = load(&rt.system, LABEL("j"));
    CHECK_INT(manage_start(&rt, svc, false, ask(&a)), 0);
    first = svc->pid;
    CHECK(first > 0);
    turn();
    CHECK_INT(a.calls, 0); /* xpcproxy still works */
    CHECK_INT(manage_start(&rt, svc, false, ask(&b)), 0);
    CHECK_INT(f.spawn_calls, 1);
    CHECK_INT(a.calls + b.calls, 0);
    f.hold_set_up = false;
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, 0);
    CHECK_INT(a.pid, first);
    CHECK_INT(b.calls, 1);
    CHECK_INT(strcmp(manage_because(svc), "non-ipc demand"), 0);
    /* One that runs is left alone, and does not start again when it ends. */
    CHECK_INT(manage_start(&rt, svc, false, ask(&a)), 0);
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.pid, first);
    CHECK_INT(manage_start(&rt, svc, false, NULL), 0);

    /* kill_first: the answer is about the next process, though the first runs still. */
    CHECK_INT(manage_start(&rt, svc, true, ask(&a)), 0);
    CHECK(fake_child_of(&f, first)->terminated);
    f.now_ms += 32000; /* longer than a start may take, but it may need its time to end */
    turn();
    CHECK_INT(a.calls, 0);
    f.hold_set_up = true;
    fake_exit_child(&f, first, 0);
    turn();
    CHECK(svc->pid > 0 && svc->pid != first);
    CHECK_INT(a.calls, 0);
    f.hold_set_up = false;
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, 0);
    CHECK_INT(a.pid, svc->pid);
    fake_exit_child(&f, svc->pid, 0);
    turn();
    CHECK_INT(svc->state, STATE_LOADED);
    CHECK_INT(f.spawn_calls, 2);

    /* A program that ends at once did run. */
    f.hold_set_up = true;
    CHECK_INT(manage_start(&rt, svc, false, ask(&a)), 0);
    first = svc->pid;
    fake_exit_child(&f, first, 3);
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, 0);
    CHECK_INT(a.pid, first);
    f.hold_set_up = false;
    close_world();
}

static void test_start_fails(void)
{
    struct answer a;
    struct answer second;
    struct service *svc;
    pid_t first;

    open_world();
    svc = load(&rt.system, LABEL("j"));
    /* No process at all. */
    f.spawn_error = EACCES;
    CHECK_INT(manage_start(&rt, svc, false, ask(&a)), 0);
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, EACCES);
    f.spawn_error = 0;
    /* xpcproxy cannot start it. */
    CHECK_INT(manage_start(&rt, svc, false, ask(&a)), 0);
    fake_fail_child(&f, svc->pid, "exec", ENOENT);
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, ENOENT);
    CHECK_INT(a.pid, 0);
    /* The failure of the process that is to be replaced is no answer. */
    CHECK_INT(manage_start(&rt, svc, false, NULL), 0);
    first = svc->pid;
    CHECK(first > 0);
    CHECK_INT(manage_start(&rt, svc, true, ask(&a)), 0);
    fake_fail_child(&f, first, "exec", ENOENT);
    f.hold_set_up = true;
    turn();
    CHECK(svc->pid > 0 && svc->pid != first);
    CHECK_INT(a.calls, 0);
    f.hold_set_up = false;
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, 0);
    CHECK_INT(a.pid, svc->pid);
    fake_exit_child(&f, svc->pid, 0);
    turn();
    /* Too many processes: it waits, and then somebody stops it. */
    f.spawn_error = EAGAIN;
    CHECK_INT(manage_start(&rt, svc, false, ask(&a)), 0);
    CHECK_INT(a.calls, 0);
    CHECK_INT(manage_stop(&rt, svc), 0);
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, ECANCELED);
    CHECK_INT(manage_stop(&rt, svc), ESRCH);
    /* Or it takes too long. */
    CHECK_INT(manage_start(&rt, svc, false, ask(&a)), 0);
    f.now_ms += 30000;
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, EINPROGRESS);
    f.spawn_error = 0;
    turn();
    CHECK(svc->pid > 0);
    CHECK_INT(a.calls, 1);
    CHECK_INT(manage_signal(&rt, svc, 0), EINVAL);
    CHECK_INT(manage_signal(&rt, svc, 32), EINVAL);
    CHECK_INT(manage_signal(&rt, svc, SIGUSR1), 0);
    CHECK_INT(f.kills[f.nkills - 1].sig, SIGUSR1);
    CHECK(!f.kills[f.nkills - 1].group);
    CHECK_INT(f.kills[f.nkills - 1].id, svc->pid);
    fake_exit_child(&f, svc->pid, 0);
    turn();
    CHECK_INT(manage_signal(&rt, svc, SIGUSR1), ESRCH);
    /* A throttled job starts now, and a disabled one does not. */
    svc = load(&rt.system, LABEL("k") "<key>KeepAlive</key><true/>");
    fake_exit_child(&f, svc->pid, 1);
    turn();
    CHECK_INT(svc->state, STATE_THROTTLED);
    CHECK_INT(manage_start(&rt, svc, false, NULL), 0);
    CHECK_INT(svc->state, STATE_RUNNING);
    /* Stopped by somebody else before it is replaced, it only runs again for KeepAlive. */
    first = svc->pid;
    f.hold_set_up = false;
    turn();
    CHECK_INT(manage_start(&rt, svc, true, ask(&a)), 0);
    CHECK_INT(a.calls, 0);
    CHECK_INT(manage_stop(&rt, svc), 0);
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, ECANCELED);
    fake_exit_child(&f, first, 0);
    turn();
    f.now_ms += 60000;
    turn();
    CHECK(svc->pid > 0 && svc->pid != first);
    CHECK_INT(a.calls, 1);
    /* Two that replace it get the same new process. */
    CHECK_INT(manage_start(&rt, svc, true, ask(&a)), 0);
    CHECK_INT(manage_start(&rt, svc, true, ask(&second)), 0);
    fake_exit_child(&f, svc->pid, 0);
    turn();
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, 0);
    CHECK_INT(second.calls, 1);
    CHECK_INT(second.pid, a.pid);
    /* What may run only once is not ended for a start that cannot come. */
    svc = load(&rt.system, LABEL("p") "<key>LaunchOnlyOnce</key><true/>"
                                      "<key>RunAtLoad</key><true/>");
    turn();
    /* Its own waiter: were the start taken, a waiter asked with twice would never end. */
    CHECK_INT(manage_start(&rt, svc, true, ask(&second)), EALREADY);
    CHECK_INT(second.calls, 0);
    CHECK_INT(svc->state, STATE_RUNNING);
    CHECK(!fake_child_of(&f, svc->pid)->terminated);
    CHECK_INT(manage_start(&rt, svc, false, ask(&a)), 0);
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, 0);
    CHECK_INT(manage_stop(&rt, svc), 0);
    CHECK_INT(manage_start(&rt, svc, false, ask(&a)), EALREADY);
    fake_exit_child(&f, svc->pid, 0);
    turn();
    svc = load(&rt.system, LABEL("d") "<key>Disabled</key><true/>");
    CHECK_INT(manage_start(&rt, svc, false, ask(&a)), MANAGE_DISABLED);
    CHECK_INT(a.calls, 0);
    svc = load(&rt.system, LABEL("o") "<key>LaunchOnlyOnce</key><true/>"
                                      "<key>RunAtLoad</key><true/>");
    fake_exit_child(&f, svc->pid, 0);
    turn();
    CHECK_INT(manage_start(&rt, svc, false, ask(&a)), EALREADY);
    close_world();
}

/* Who waits for the end of a job hears of it once, with the record. */
static void test_wait_exit(void)
{
    struct answer a;
    struct answer b;
    struct service *svc;
    pid_t pid;

    open_world();
    /* Asked before the start, as one does who must not miss the end. */
    svc = load(&rt.system, LABEL("x") "<key>RemoveAfterExit</key><true/>");
    manage_wait_exit(&rt, svc, ask(&a));
    CHECK_INT(manage_start(&rt, svc, false, ask(&b)), 0);
    turn();
    pid = svc->pid;
    CHECK(pid > 0);
    /* As long as it takes. */
    f.now_ms += 3600 * 1000;
    turn();
    CHECK_INT(a.calls, 0);
    fake_exit_child(&f, pid, EXITED(3));
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, 0);
    CHECK_INT(a.pid, pid);
    CHECK_INT(a.exit.pid, pid);
    CHECK_INT(a.exit.status, 3);
    CHECK_INT(a.exit.signal, 0);
    CHECK(a.exit.ran_ms >= 3600 * 1000);
    CHECK_INT(b.calls, 1);
    CHECK_INT(b.error, 0);
    CHECK(service("system/x") == NULL);
    turn();
    CHECK_INT(a.calls, 1);

    /* One so short that it ends before its start is reported did run. */
    f.hold_set_up = true;
    svc = load(&rt.system, LABEL("q") "<key>RemoveAfterExit</key><true/>");
    CHECK_INT(manage_start(&rt, svc, false, ask(&b)), 0);
    turn();
    pid = svc->pid;
    manage_wait_exit(&rt, svc, ask(&a));
    CHECK_INT(b.calls, 0);
    fake_exit_child(&f, pid, 0);
    turn();
    f.hold_set_up = false;
    turn();
    CHECK(service("system/q") == NULL);
    CHECK_INT(b.calls, 1);
    CHECK_INT(b.error, 0);
    CHECK_INT(b.pid, pid);
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.exit.pid, pid);

    /* One that stays tells each who waits of the next end only. */
    svc = load(&rt.system, LABEL("y"));
    manage_wait_exit(&rt, svc, ask(&a));
    manage_wait_exit(&rt, svc, ask(&b));
    CHECK_INT(manage_start(&rt, svc, false, NULL), 0);
    turn();
    fake_exit_child(&f, svc->pid, SIGKILL);
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(b.calls, 1);
    CHECK_INT(a.exit.signal, SIGKILL);
    CHECK_INT(a.exit.status, -1);
    CHECK(service("system/y") == svc);

    /* Removed without a process: there is no end to tell of. */
    manage_wait_exit(&rt, svc, ask(&a));
    CHECK_INT(manage_remove(&rt, svc, ask(&b)), 0);
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, MANAGE_NO_SERVICE);

    /* Removed while it runs: the end comes before the removal. */
    svc = load(&rt.system, LABEL("z") "<key>RunAtLoad</key><true/>");
    turn();
    pid = svc->pid;
    manage_wait_exit(&rt, svc, ask(&a));
    CHECK_INT(manage_remove(&rt, svc, ask(&b)), 0);
    fake_exit_child(&f, pid, 0);
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, 0);
    CHECK_INT(a.exit.pid, pid);
    CHECK(a.exit.by_launchd);
    CHECK_INT(b.calls, 1);

    /* launchd's own end. */
    svc = load(&rt.system, LABEL("w"));
    manage_wait_exit(&rt, svc, ask(&a));
    close_world();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, ECANCELED);
}

static void test_remove(void)
{
    struct answer a;
    struct answer b;
    struct answer c;
    struct service *svc;
    pid_t pid;
    int error;

    open_world();
    svc = load(&rt.system, LABEL("idle"));
    CHECK_INT(manage_remove(&rt, svc, ask(&a)), 0);
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, 0);
    CHECK(service("system/idle") == NULL);

    svc = load(&rt.system, LABEL("j") NAMES("svc.j") "<key>RunAtLoad</key><true/>"
                                                     "<key>ExitTimeOut</key><integer>2</integer>");
    pid = svc->pid;
    f.hold_set_up = true;
    CHECK_INT(manage_start(&rt, svc, true, ask(&c)), 0);
    CHECK_INT(manage_remove(&rt, svc, ask(&a)), 0);
    CHECK_INT(manage_remove(&rt, svc, ask(&b)), 0);
    CHECK_INT(a.calls + b.calls + c.calls, 0);
    look_up(USER, 0, "svc.j", 0, &error);
    CHECK_INT(error, BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK_INT(manage_start(&rt, svc, false, NULL), MANAGE_NO_SERVICE);
    CHECK_INT(load_text(&rt.system, LABEL("j"), NULL), EALREADY);
    /* It ignores SIGTERM. */
    f.now_ms += 2000;
    turn();
    CHECK(fake_child_of(&f, pid)->killed);
    CHECK_INT(a.calls, 0);
    f.now_ms += 5000;
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, EINPROGRESS);
    CHECK_INT(manage_remove(&rt, svc, ask(&a)), 0);
    fake_exit_child(&f, pid, 9);
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, 0);
    CHECK_INT(b.calls, 1);
    CHECK_INT(c.calls, 1);
    CHECK_INT(c.error, MANAGE_NO_SERVICE);
    CHECK(service("system/j") == NULL);
    CHECK_INT(fake_live(&f, &rt), live);
    CHECK_INT(fake_live_ports(&f), ports);
    CHECK(rt.timers.first == NULL);
    close_world();
}

/* ExitTimeOut 0: it may take for ever, and who waits does not. */
static void test_remove_without_timeout(void)
{
    struct answer a;
    struct service *svc;

    open_world();
    svc = load(&rt.system,
               LABEL("j") "<key>RunAtLoad</key><true/><key>ExitTimeOut</key><integer>0</integer>");
    CHECK_INT(manage_remove(&rt, svc, ask(&a)), 0);
    f.now_ms += 29000;
    turn();
    CHECK_INT(a.calls, 0);
    f.now_ms += 1000;
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, EINPROGRESS);
    CHECK(!fake_child_of(&f, svc->pid)->killed);
    close_world();
}

/* load -F: Disabled and the saved word do not count, until it is loaded again. */
static void test_force(void)
{
    static const char job[] =
        "<plist><dict><key>Label</key><string>j</string><key>Program</key>"
        "<string>/bin/j</string><key>RunAtLoad</key><true/><key>Disabled</key>"
        "<true/></dict></plist>";
    struct service *svc = NULL;
    struct answer a;
    const char *why;

    open_world();
    CHECK_INT(manage_set_enabled(&rt, &rt.system, "j", false, NULL), 0);
    CHECK_INT(
        manage_load(&rt, &rt.system, (const unsigned char *)job, sizeof(job) - 1, true, &svc, &why),
        0);
    CHECK(svc != NULL && svc->state == STATE_RUNNING && !service_disabled(svc));
    CHECK_INT(manage_remove(&rt, svc, ask(&a)), 0);
    fake_exit_child(&f, svc->pid, 0);
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(manage_load(&rt, &rt.system, (const unsigned char *)job, sizeof(job) - 1, false, &svc,
                          &why),
              0);
    CHECK_INT(svc->state, STATE_DISABLED);
    close_world();
}

/* ---- enabled and disabled ---- */

static void test_enable(void)
{
    struct domain *user;
    struct domain *gui;
    struct service *u;
    struct service *g;
    struct saved a;
    struct saved b;
    struct answer waiting;

    open_world();
    CHECK_INT(create("user/501", &waiting), 0);
    user = domain("user/501");
    CHECK_INT(manage_set_enabled(&rt, user, "j", false, ask_saved(&a)), EAGAIN);
    turn();
    fake_state_end(&f, 0, "<plist><dict><key>off</key><true/><key>on</key><false/></dict></plist>");
    turn();
    gui = make("gui/501");
    /* The saved word counts more than the property list's. */
    u = load(gui, LABEL("off") "<key>RunAtLoad</key><true/>");
    CHECK_INT(u->state, STATE_DISABLED);
    u = load(gui, LABEL("on") "<key>RunAtLoad</key><true/><key>Disabled</key><true/>");
    CHECK_INT(u->state, STATE_RUNNING);

    /* One set for both domains of the user. A job that runs goes on. */
    u = load(user, LABEL("j") ANY_SESSION);
    g = load(gui, LABEL("j") "<key>RunAtLoad</key><true/>");
    CHECK_INT(manage_set_enabled(&rt, user, "j", false, ask_saved(&a)), 0);
    CHECK_INT(u->state, STATE_DISABLED);
    CHECK_INT(g->state, STATE_RUNNING);
    CHECK_INT(a.calls, 0);
    turn();
    CHECK(f.state_running && f.state_write && !f.state_aside);
    CHECK(strstr(f.state_bytes, "<key>j</key>") != NULL);
    /* A change meanwhile goes into the next write. */
    CHECK_INT(manage_set_enabled(&rt, gui, "j", true, ask_saved(&b)), 0);
    CHECK_INT(u->state, STATE_LOADED);
    fake_state_end(&f, 0, NULL);
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, 0);
    CHECK_INT(b.calls, 0);
    CHECK(f.state_running);
    fake_state_end(&f, EROFS, NULL);
    turn();
    CHECK_INT(b.calls, 1);
    CHECK_INT(b.error, EROFS);
    CHECK(!f.state_running);

    /* The domains go while there is a change to write: it is written all the same. */
    CHECK_INT(manage_set_enabled(&rt, gui, "later", false, ask_saved(&a)), 0);
    fake_exit_child(&f, g->pid, 0);
    fake_exit_child(&f, service("gui/501/on")->pid, 0);
    CHECK_INT(manage_end_domain(&rt, gui, ask(&waiting)), 0);
    turn();
    CHECK_INT(waiting.calls, 1);
    CHECK_INT(manage_end_domain(&rt, user, ask(&waiting)), 0);
    CHECK_INT(waiting.calls, 1);
    CHECK(f.state_running && strstr(f.state_bytes, "later") != NULL);
    fake_state_end(&f, 0, NULL);
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, 0);
    CHECK_INT(rt.store.users.count, 0);

    /* A program that cannot be started. */
    f.state_error = ENOENT;
    CHECK_INT(manage_set_enabled(&rt, &rt.system, "s", false, ask_saved(&a)), 0);
    turn();
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, ENOENT);
    CHECK_INT(load_text(&rt.system, LABEL("s"), &u), 0);
    CHECK_INT(u->state, STATE_DISABLED);
    close_world();
}

/* The system's words act on the system's jobs, and what is said twice is written once. */
static void test_enable_system(void)
{
    struct service *svc;
    struct saved s;

    open_world();
    CHECK(make("user/0") != NULL);
    svc = load(&rt.system, LABEL("j"));
    CHECK_INT(manage_set_enabled(&rt, &rt.system, "j", false, ask_saved(&s)), 0);
    CHECK_INT(svc->state, STATE_DISABLED);
    turn();
    fake_state_end(&f, 0, NULL);
    turn();
    CHECK_INT(s.calls, 1);
    CHECK_INT(manage_set_enabled(&rt, &rt.system, "j", false, ask_saved(&s)), 0);
    turn();
    CHECK_INT(s.calls, 1);
    CHECK_INT(s.error, 0);
    CHECK(!f.state_running);
    CHECK_INT(manage_set_enabled(&rt, &rt.system, "j", true, NULL), 0);
    CHECK_INT(svc->state, STATE_LOADED);
    close_world();
}

/* Each set has its turn, also those that ask while another one is served. */
static void test_queue(void)
{
    static const char *const users[] = {"user/501", "user/502", "user/503", "user/504"};
    struct answer a[4];
    struct saved s;

    open_world();
    for (int i = 0; i < 3; i++) {
        CHECK_INT(create(users[i], &a[i]), 0);
    }
    turn(); /* 501 is read, 502 and 503 wait */
    CHECK_INT(create(users[3], &a[3]), 0);
    CHECK_INT(manage_set_enabled(&rt, &rt.system, "x", false, ask_saved(&s)), 0);
    for (int i = 0; i < 4; i++) {
        CHECK(f.state_running && !f.state_write);
        fake_state_end(&f, ENOENT, NULL);
        turn();
        CHECK_INT(a[i].calls, 1);
    }
    CHECK(f.state_running && f.state_write);
    fake_state_end(&f, 0, NULL);
    turn();
    CHECK_INT(s.calls, 1);
    CHECK(!store_busy(&rt));
    close_world();
}

static void test_system_file(void)
{
    static const char *const paths[] = {"/jobs"};
    static const char job[] =
        "<plist><dict><key>Label</key><string>j</string><key>Program</key><string>/bin/j</string>"
        "<key>RunAtLoad</key><true/></dict></plist>";

    fake_platform_init(&f);
    fake_add_root_entry(&f, "/jobs", "j.plist", ENTRY_FILE, 0644, sizeof(job) - 1);
    fake_add_file(&f, "/jobs/j.plist", job);
    fake_add_file(&f, "/private/var/db/com.apple.xpc.launchd/disabled.plist",
                  "<plist><dict><key>j</key><true/></dict></plist>");
    CHECK_INT(runtime_init(&rt, &f.p, paths, 1), 0);
    CHECK_INT(runtime_load(&rt), 1);
    CHECK_INT(service("system/j")->state, STATE_DISABLED);
    CHECK_INT(f.spawn_calls, 0);
    close_world();

    /* A damaged one is kept aside by the next write, and launchd starts all the same. */
    fake_platform_init(&f);
    fake_add_root_entry(&f, "/jobs", "j.plist", ENTRY_FILE, 0644, sizeof(job) - 1);
    fake_add_file(&f, "/jobs/j.plist", job);
    fake_add_file(&f, "/private/var/db/com.apple.xpc.launchd/disabled.plist", "<plist><di");
    CHECK_INT(runtime_init(&rt, &f.p, paths, 1), 0);
    CHECK_INT(runtime_load(&rt), 1);
    CHECK_INT(service("system/j")->state, STATE_RUNNING);
    CHECK_INT(manage_set_enabled(&rt, &rt.system, "j", false, NULL), 0);
    turn();
    CHECK(f.state_running && f.state_write && f.state_aside);
    CHECK_INT(strcmp(f.state_name, "disabled.plist"), 0);
    fake_state_end(&f, 0, NULL);
    close_world();
}

/* ---- the previous copy of a file ---- */

#define STATE_PATH "/private/var/db/com.apple.xpc.launchd/"
#define COPY "<plist><dict><key>off</key><true/></dict></plist>"

/* The file of user 501 is read and is no set, in one of these ways. */
static void read_unusable(struct answer *a, int way)
{
    static const int errors[] = {EPERM, EFBIG, 0, 0};
    static const char *const texts[] = {NULL, NULL, "<plist><di", "<plist><array/></plist>"};

    CHECK_INT(create("gui/501", a), 0);
    turn();
    CHECK(f.state_running && !f.state_write && !f.state_previous);
    CHECK_INT(strcmp(f.state_name, "disabled.501.plist"), 0);
    fake_state_end(&f, errors[way % 4], texts[way % 4]);
    turn();
}

/* A good previous copy is the set; the file that was not good is kept by the next write. */
static void test_previous_copy_used(void)
{
    for (int way = 0; way < 4; way++) {
        struct domain *gui;
        struct service *svc;
        struct answer a;
        struct saved s;
        int error = -1;

        open_world();
        read_unusable(&a, way);
        /* Nothing counts, and nobody is told, before the answer about the copy. */
        CHECK_INT(a.calls, 0);
        CHECK_INT(fake_log_count_with(&f, "disabled.501.plist"), 0);
        CHECK(f.state_running && !f.state_write && f.state_previous);
        CHECK_INT(strcmp(f.state_name, "disabled.501.plist"), 0);
        CHECK_INT(f.state_runs, 2);
        CHECK_INT(manage_set_enabled(&rt, domain("gui/501"), "j", false, ask_saved(&s)), EAGAIN);
        fake_state_end(&f, 0, COPY);
        turn();
        CHECK(a.calls == 1 && a.error == 0);
        CHECK(!f.state_running);
        CHECK_INT(f.state_runs, 2);
        gui = domain("gui/501");
        svc = load(gui, LABEL("off") "<key>RunAtLoad</key><true/>");
        CHECK_INT(svc->state, STATE_DISABLED);

        /* One line, under the user's name. */
        CHECK_INT(fake_log_count_with(&f, "disabled.501.plist"), 1);
        CHECK_INT(fake_log_count_with(&f, "disabled.501.plist: cannot be used: "), 1);
        CHECK_INT(fake_log_count_with(&f, "; disabled.501.plist.previous is used, the last change "
                                          "may be missing, and the next change keeps the file as "
                                          "disabled.501.plist.damaged"),
                  1);
        CHECK(strstr(overrides_problem(manage_overrides(&rt, gui), &error), "copy") != NULL);
        CHECK_INT(error, 0);

        /* No write before there is a change. Then one that keeps the file. */
        turn();
        CHECK(!f.state_running && !store_busy(&rt));
        CHECK_INT(manage_set_enabled(&rt, gui, "j", false, ask_saved(&s)), 0);
        turn();
        CHECK(f.state_running && f.state_write && f.state_aside && !f.state_previous);
        CHECK(strstr(f.state_bytes, "<key>off</key>") != NULL);
        CHECK(strstr(f.state_bytes, "<key>j</key>") != NULL);
        fake_state_end(&f, 0, NULL);
        turn();
        CHECK(s.calls == 1 && s.error == 0);
        CHECK_INT(manage_set_enabled(&rt, gui, "k", false, ask_saved(&s)), 0);
        turn();
        CHECK(f.state_running && f.state_write && !f.state_aside && !f.state_previous);
        fake_state_end(&f, 0, NULL);
        turn();
        CHECK(s.calls == 1 && s.error == 0);
        CHECK_INT(f.state_runs, 4);
        CHECK_INT(fake_log_count_with(&f, "disabled.501.plist"), 1);
        close_world();
    }
}

/* No previous copy, or one that is no set: an empty set, as without the second question. */
static void test_previous_copy_of_no_use(void)
{
    static const int errors[] = {ENOENT, EPERM, EFBIG, 0, 0};
    static const char *const texts[] = {NULL, NULL, NULL, "", "<plist><true/></plist>"};

    for (int way = 0; way < 4 * 5; way++) {
        struct domain *gui;
        struct service *svc;
        struct answer a;
        struct saved s;

        open_world();
        read_unusable(&a, way);
        CHECK_INT(a.calls, 0);
        CHECK(f.state_running && f.state_previous);
        fake_state_end(&f, errors[way / 4], texts[way / 4]);
        turn();
        CHECK(a.calls == 1 && a.error == 0);
        CHECK(!f.state_running && !store_busy(&rt));
        CHECK_INT(f.state_runs, 2);
        gui = domain("gui/501");
        svc = load(gui, LABEL("off") "<key>RunAtLoad</key><true/>");
        CHECK_INT(svc->state, STATE_RUNNING);
        CHECK_INT(fake_log_count_with(&f, "disabled.501.plist"), 1);
        CHECK_INT(fake_log_count_with(&f, "disabled.501.plist: cannot be used: "), 1);
        CHECK_INT(fake_log_count_with(&f, "; what it disables is not disabled, and the next change "
                                          "keeps it as disabled.501.plist.damaged"),
                  1);
        CHECK_INT(fake_log_count_with(&f, "previous"), 0);
        CHECK_INT(manage_set_enabled(&rt, gui, "j", false, ask_saved(&s)), 0);
        turn();
        CHECK(f.state_running && f.state_write && f.state_aside);
        CHECK(strstr(f.state_bytes, "<key>off</key>") == NULL);
        fake_state_end(&f, 0, NULL);
        turn();
        CHECK(s.calls == 1 && s.error == 0);
        CHECK_INT(f.state_runs, 3);
        close_world();
    }
}

/*
 * The previous copy could not be read: that says nothing about it. Nothing is written, and
 * the next change reads the file and then the copy again. Each one who waits hears once.
 */
static void test_previous_copy_not_read(void)
{
    enum { AN_ERROR, NO_START, TOO_LATE, WAYS };

    for (int way = 0; way < 4 * WAYS; way++) {
        struct domain *gui;
        struct answer a;
        struct saved s[3];
        int want = way / 4 == AN_ERROR ? EIO : way / 4 == NO_START ? EMFILE : ETIMEDOUT;
        char line[96];

        open_world();
        if (way / 4 == NO_START) {
            CHECK_INT(create("gui/501", &a), 0);
            turn();
            f.state_error = EMFILE;
            fake_state_end(&f, EPERM, NULL);
            turn();
            CHECK_INT(f.state_runs, 1);
        }
        else {
            read_unusable(&a, way);
            CHECK(f.state_running && f.state_previous);
            if (way / 4 == TOO_LATE) {
                f.now_ms += STORE_TIMEOUT_MS;
                turn();
                CHECK(f.state_killed);
                fake_state_end(&f, 0, COPY); /* the kernel lets it go; its result is nobody's */
            }
            else {
                fake_state_end(&f, EIO, NULL);
            }
            turn();
            CHECK_INT(f.state_runs, 2);
        }
        CHECK(a.calls == 1 && a.error == 0); /* it stops no log-in */
        turn();
        CHECK(!f.state_running && !store_busy(&rt));
        snprintf(line, sizeof(line), "disabled.501.plist.previous: cannot be read: error %d;",
                 want);
        CHECK_INT(fake_log_count_with(&f, line), 1);
        CHECK_INT(fake_log_count_with(&f, "cannot be used"), 0);
        CHECK_INT(fake_log_count_with(&f, "damaged"), 0);
        gui = domain("gui/501");
        f.state_runs = 0;

        /* The copy cannot be read a second time: who waits hears it, and nothing is written. */
        CHECK_INT(manage_set_enabled(&rt, gui, "one", false, ask_saved(&s[0])), 0);
        CHECK_INT(manage_set_enabled(&rt, gui, "two", true, ask_saved(&s[1])), 0);
        turn();
        CHECK(f.state_running && !f.state_write && !f.state_previous);
        fake_state_end(&f, EFBIG, NULL);
        turn();
        CHECK(f.state_running && !f.state_write && f.state_previous);
        CHECK(s[0].calls == 0 && s[1].calls == 0);
        fake_state_end(&f, EIO, NULL);
        turn();
        CHECK(s[0].calls == 1 && s[0].error == EIO);
        CHECK(s[1].calls == 1 && s[1].error == EIO);
        turn();
        CHECK(!f.state_running && !store_busy(&rt));
        CHECK_INT(f.state_runs, 2);

        /* Then it can: the file first, the copy, and one write with all of it. */
        CHECK_INT(manage_set_enabled(&rt, gui, "three", false, ask_saved(&s[2])), 0);
        turn();
        CHECK(f.state_running && !f.state_write && !f.state_previous);
        fake_state_end(&f, EPERM, NULL);
        turn();
        CHECK(f.state_running && !f.state_write && f.state_previous);
        CHECK_INT(manage_set_enabled(&rt, gui, "two", false, ask_saved(&s[1])), 0);
        fake_state_end(&f, 0, COPY);
        turn();
        CHECK(f.state_running && f.state_write && f.state_aside);
        CHECK(strstr(f.state_bytes, "<key>off</key>") != NULL);
        CHECK(strstr(f.state_bytes, "<key>one</key>") != NULL);
        CHECK(strstr(f.state_bytes, "<key>two</key>") != NULL);
        CHECK(strstr(f.state_bytes, "<key>three</key>") != NULL);
        CHECK(s[1].calls == 0 && s[2].calls == 0);
        fake_state_end(&f, 0, NULL);
        turn();
        CHECK(s[1].calls == 1 && s[1].error == 0);
        CHECK(s[2].calls == 1 && s[2].error == 0);
        CHECK_INT(s[0].calls, 1);
        turn();
        CHECK(!f.state_running && !store_busy(&rt));
        CHECK_INT(f.state_runs, 5);
        CHECK_INT(fake_log_count_with(&f, "disabled.501.plist.previous is used"), 1);
        CHECK_INT(load_text(gui, LABEL("off"), NULL), 0);
        CHECK_INT(service("gui/501/off")->state, STATE_DISABLED);
        close_world();
    }
}

/* A file that is missing, good or not read is the answer: nothing asks for a copy. */
static void test_no_previous_copy_wanted(void)
{
    static const int errors[] = {ENOENT, 0, EIO, ETIMEDOUT, ENOMEM};

    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
        struct answer a;

        open_world();
        CHECK_INT(create("gui/501", &a), 0);
        turn();
        CHECK(f.state_running && !f.state_previous);
        fake_state_end(&f, errors[i], errors[i] == 0 ? COPY : NULL);
        turn();
        CHECK(a.calls == 1 && a.error == 0);
        turn();
        CHECK(!f.state_running && !store_busy(&rt));
        CHECK_INT(f.state_runs, 1);
        CHECK_INT(fake_log_count_with(&f, "previous"), 0);
        close_world();
    }
}

/* The last domain goes while the copy is asked for, or before it is. */
static void test_end_while_previous_copy(void)
{
    for (int way = 0; way < 3; way++) {
        struct answer a;
        struct answer b;

        open_world();
        CHECK_INT(create("user/501", &a), 0);
        turn();
        CHECK(f.state_running && !f.state_previous);
        if (way == 0) {
            /* Before the program for the copy starts: it is not started for nobody. */
            CHECK_INT(manage_end_domain(&rt, domain("user/501"), ask(&b)), 0);
            fake_state_end(&f, EPERM, NULL);
            turn();
            CHECK(!f.state_running);
            CHECK_INT(f.state_runs, 1);
        }
        else {
            fake_state_end(&f, EPERM, NULL);
            turn();
            CHECK(f.state_running && f.state_previous);
            CHECK_INT(manage_end_domain(&rt, domain("user/501"), ask(&b)), 0);
            if (way == 2) {
                /* And a new one comes: the answer is for it. */
                CHECK_INT(create("user/501", &a), 0);
            }
            fake_state_end(&f, 0, COPY);
            turn();
            CHECK_INT(f.state_runs, 2);
            if (way == 2) {
                CHECK(a.calls == 1 && a.error == 0);
                CHECK_INT(overrides_get(manage_overrides(&rt, domain("user/501")), "off"),
                          OVERRIDE_DISABLED);
                CHECK_INT(manage_end_domain(&rt, domain("user/501"), ask(&b)), 0);
            }
        }
        CHECK_INT(b.calls, 1);
        turn();
        CHECK(!f.state_running && !store_busy(&rt));
        CHECK_INT(rt.store.users.count, 0);
        CHECK_INT(fake_live(&f, &rt), live);
        close_world();
    }
}

/* The system's file is read before the first job: so is its previous copy. */
static void test_system_previous_copy(void)
{
    static const char *const paths[] = {"/jobs"};
    static const char job[] =
        "<plist><dict><key>Label</key><string>j</string><key>Program</key><string>/bin/j</string>"
        "<key>RunAtLoad</key><true/></dict></plist>";
    enum { GOOD, MISSING, NO_SET, NOT_READ, ONLY_COPY, WAYS };

    for (int way = 0; way < WAYS; way++) {
        bool used = way == GOOD || way == ONLY_COPY;
        struct saved s;

        fake_platform_init(&f);
        fake_add_root_entry(&f, "/jobs", "j.plist", ENTRY_FILE, 0644, sizeof(job) - 1);
        fake_add_file(&f, "/jobs/j.plist", job);
        if (way != ONLY_COPY) {
            fake_add_file(&f, STATE_PATH "disabled.plist", "<plist><di");
        }
        if (way != MISSING) {
            fake_add_file(&f, STATE_PATH "disabled.plist.previous",
                          way == NO_SET ? "<plist><array/></plist>"
                                        : "<plist><dict><key>j</key><true/></dict></plist>");
            f.files[f.nfiles - 1].read_error = way == NOT_READ ? EIO : 0;
        }
        CHECK_INT(runtime_init(&rt, &f.p, paths, 1), 0);
        CHECK_INT(runtime_load(&rt), 1);
        CHECK_INT(service("system/j")->state, used ? STATE_DISABLED : STATE_RUNNING);
        CHECK_INT(f.spawn_calls, used ? 0 : 1);
        CHECK_INT(f.state_runs, 0);
        CHECK_INT(fake_log_count_with(&f, "disabled.plist.previous is used, the last change may "
                                          "be missing"),
                  way == GOOD);
        CHECK_INT(fake_log_count_with(&f, "keeps it as disabled.plist.damaged"),
                  way == MISSING || way == NO_SET);
        CHECK_INT(fake_log_count_with(&f, "disabled.plist.previous: cannot be read: error 5;"),
                  way == NOT_READ);
        CHECK_INT(fake_log_count_with(&f, "disabled.plist"), way != ONLY_COPY);

        CHECK_INT(manage_set_enabled(&rt, &rt.system, "other", false, ask_saved(&s)), 0);
        turn();
        if (way == NOT_READ) {
            /* Nothing is written over a file that may be good: both are read again. */
            CHECK(f.state_running && !f.state_write && !f.state_previous);
            fake_state_end(&f, EPERM, NULL);
            turn();
            CHECK(f.state_running && !f.state_write && f.state_previous);
            fake_state_end(&f, 0, "<plist><dict><key>j</key><true/></dict></plist>");
            turn();
        }
        CHECK(f.state_running && f.state_write);
        CHECK_INT(f.state_aside, way != ONLY_COPY);
        CHECK_INT(strcmp(f.state_name, "disabled.plist"), 0);
        CHECK_INT(strstr(f.state_bytes, "<key>j</key>") != NULL, used || way == NOT_READ);
        fake_state_end(&f, 0, NULL);
        turn();
        CHECK(s.calls == 1 && s.error == 0);
        close_world();
    }
}

/* A disk that does not answer holds up nobody but those who ask for it. */
static void test_slow_disk(void)
{
    struct answer a;
    struct answer b;
    struct answer c;
    struct saved s;

    open_world();
    CHECK_INT(create("user/501", &a), 0);
    CHECK_INT(create("user/502", &b), 0);
    turn();
    f.now_ms += STORE_TIMEOUT_MS;
    turn();
    CHECK(f.state_killed && f.state_running);
    CHECK_INT(a.calls, 1); /* with nothing saved */
    CHECK_INT(a.error, 0);
    turn();
    CHECK_INT(b.calls, 1);
    CHECK_INT(manage_set_enabled(&rt, domain("user/502"), "j", false, ask_saved(&s)), 0);
    turn();
    CHECK_INT(s.calls, 1);
    CHECK_INT(s.error, ETIMEDOUT);
    CHECK_INT(f.state_runs, 1);
    /* The kernel lets the process go at last; its result is nobody's. */
    fake_state_end(&f, 0, "<plist><dict><key>x</key><true/></dict></plist>");
    turn();
    CHECK_INT(create("user/503", &c), 0);
    turn();
    CHECK(f.state_running);
    CHECK_INT(strcmp(f.state_name, "disabled.503.plist"), 0);
    CHECK_INT(overrides_get(manage_overrides(&rt, domain("user/501")), "x"), OVERRIDE_NONE);
    close_world();
    /* Who still waits when launchd itself ends hears it. */
    CHECK_INT(c.calls, 1);
    CHECK_INT(c.error, ECANCELED);
}

/* A process that no job knows comes to launchd, and has ended. */
static void orphan(void)
{
    char *argv[] = {(char *)(uintptr_t) "/a", NULL};
    char *envp[] = {NULL};
    struct spawn_request req = {.program = "/a", .argv = argv, .envp = envp};
    pid_t pid = 0;

    CHECK_INT(f.p.spawn_job(&f.p, &req, &pid), 0);
    fake_exit_child(&f, pid, 0);
}

/* What users make launchd say takes nothing from what it says about the system. */
static void test_log_of_users(void)
{
    static const char bad[] = "<plist><dict><key>Label</key><string>%s</string>"
                              "<key>Program</key><string>/a</string>"
                              "<key>Nice</key><string>x</string></dict></plist>";
    struct service *svc;
    struct service *sys;
    struct domain *gui;
    char text[512];
    char label[32];
    const char *why;

    open_world();
    gui = make("gui/501");
    svc = load(gui, LABEL("noisy"));
    sys = load(&rt.system, LABEL("sys"));
    f.now_ms += 5000;
    f.nlogs = 0;
    for (int i = 0; i < 200; i++) {
        struct service *loaded = NULL;

        /* Its job starts and ends, and so do processes that it left behind. */
        CHECK_INT(manage_start(&rt, svc, false, NULL), 0);
        fake_exit_child(&f, svc->pid, 1);
        turn();
        orphan();
        turn();
        snprintf(label, sizeof(label), "bad%d", i);
        snprintf(text, sizeof(text), bad, label);
        CHECK_INT(
            manage_load(&rt, gui, (const unsigned char *)text, strlen(text), false, &loaded, &why),
            0);
    }
    CHECK(f.nlogs <= LOG_USER_LINES * 2 + LOG_SHARED_LINES);
    f.nlogs = 0;
    CHECK_INT(manage_start(&rt, sys, false, NULL), 0);
    CHECK_INT(fake_log_count_with(&f, "sys: started pid"), 1);
    f.now_ms += 1000;
    fake_exit_child(&f, sys->pid, 0);
    turn();
    CHECK_INT(fake_log_count_with(&f, "sys: exited with status 0"), 1);
    CHECK_INT(fake_log_count_with(&f, "user 501: "), 1);
    CHECK_INT(fake_log_count_with(&f, "other users: "), 1);
    CHECK_INT(rt.log.subject, 0);
    close_world();
}

/* A job that could not start with all the variables its domain can get is not taken. */
static void test_too_large(void)
{
    enum { ARGUMENTS = 20, LENGTH = 40000 };
    struct domain *gui;
    const char *why = NULL;
    struct service *svc = NULL;
    size_t size = ARGUMENTS * (LENGTH + 64) + 512;
    char *text = malloc(size);
    size_t at;

    if (text == NULL) {
        abort();
    }
    open_world();
    gui = make("gui/501");
    for (int n = 10; n <= ARGUMENTS; n += 10) {
        struct domain *domains[] = {&rt.system, gui};

        at = (size_t)snprintf(text, size,
                              "<plist><dict><key>Label</key><string>large%d</string>"
                              "<key>ProgramArguments</key><array><string>/a</string>",
                              n);
        for (int i = 0; i < n; i++) {
            at += (size_t)snprintf(text + at, size - at, "<string>%0*d</string>", LENGTH, i);
        }
        at += (size_t)snprintf(text + at, size - at, "</array></dict></plist>");
        for (int i = 0; i < 2; i++) {
            int error =
                manage_load(&rt, domains[i], (const unsigned char *)text, at, false, &svc, &why);

            CHECK_INT(error, n == ARGUMENTS ? ENOSPC : 0);
        }
    }
    CHECK(why != NULL && strcmp(why, "the job is too large to start") == 0);
    free(text);
    close_world();
}

/* A job without a limit that does not end keeps its domain, and can still be reached. */
static void test_job_without_limit(void)
{
    struct target target = target_of("gui/501/deaf");
    struct answer ended;
    struct answer again;
    struct service *job;
    struct domain *gui;
    pid_t pid;

    open_world();
    gui = make("gui/501");
    job = load(gui, LABEL("deaf") "<key>RunAtLoad</key><true/>"
                                  "<key>ExitTimeOut</key><integer>0</integer>");
    CHECK(job != NULL && job->pid > 0);
    pid = job->pid;
    CHECK_INT(manage_end_domain(&rt, gui, ask(&ended)), 0);
    CHECK(fake_child_of(&f, pid)->terminated);
    for (int minute = 0; minute < 120; minute++) {
        f.now_ms += 60000;
        turn();
    }
    CHECK(!fake_child_of(&f, pid)->killed);
    CHECK_INT(create("gui/501", &again), EBUSY);
    /* For every request but these two the domain is gone. */
    CHECK(manage_find_service(&rt, &target) == NULL);
    CHECK(manage_find_leaving(&rt, &target) == job);
    CHECK_INT(manage_signal(&rt, job, SIGKILL), 0);
    CHECK(fake_child_of(&f, pid)->killed);
    fake_exit_child(&f, pid, SIGKILL);
    turn();
    CHECK(manage_find_leaving(&rt, &target) == NULL);
    CHECK_INT(create("gui/501", &again), 0);
    close_world();
}

static void test_shutdown(void)
{
    struct domain *gui;
    struct service *svc;
    struct answer a;
    struct answer start;
    struct saved s;

    open_world();
    gui = make("gui/501");
    svc = load(gui, LABEL("j") "<key>KeepAlive</key><true/>");
    f.hold_set_up = true;
    CHECK_INT(manage_start(&rt, svc, true, ask(&start)), 0);
    CHECK_INT(manage_set_enabled(&rt, gui, "x", false, ask_saved(&s)), 0);
    fake_add_signal(&f, SIGTERM);
    turn();
    CHECK(rt.shutting_down);
    CHECK(fake_child_of(&f, svc->pid)->terminated);
    CHECK_INT(create("user/9", &a), ESHUTDOWN);
    CHECK_INT(load_text(gui, LABEL("k"), NULL), ESHUTDOWN);
    CHECK_INT(manage_start(&rt, svc, false, ask(&a)), ESHUTDOWN);
    fake_exit_child(&f, svc->pid, 0);
    turn();
    CHECK_INT(svc->pid, 0);
    CHECK_INT(start.calls, 1);
    CHECK_INT(start.error, ECANCELED);
    /* The setting is still written before launchd is done. */
    CHECK(f.state_running && store_busy(&rt));
    fake_state_end(&f, 0, NULL);
    turn();
    CHECK_INT(s.calls, 1);
    CHECK(!store_busy(&rt));
    close_world();
}

/* The domain of a client: it can be seen, and it is the client's own. */
static void test_client_domain(void)
{
    struct endpoint_request req =
        request_from(USER, 0, ENDPOINT_ROUTINE_LOOK_UP_BUNDLE, "com.example.w");
    struct endpoint_reply rep;
    struct domain *client;
    struct service *svc;
    struct target target;
    struct answer a;
    struct saved s;

    open_world();
    req.path = "/Applications/App.app/Contents/XPCServices/com.example.w.xpc";
    fake_client_start(&f, req.pid, req.token[7]);
    CHECK_INT(endpoint_request(rt.endpoints, &req, &rep), 0);
    client = domain("pid/4000");
    CHECK(client != NULL && domain("pid/4001") == NULL);
    manage_target_of(client, &target);
    CHECK(target.kind == DOMAIN_PID && target.pid == 4000);
    svc = service("pid/4000/com.example.w");
    CHECK(svc != NULL && manage_environment(client) == NULL);
    CHECK(manage_overrides(&rt, client) == NULL);
    CHECK_INT(load_text(client, LABEL("j"), NULL), ENOTSUP);
    CHECK_INT(manage_end_domain(&rt, client, ask(&a)), ENOTSUP);
    CHECK_INT(manage_remove(&rt, svc, ask(&a)), ENOTSUP);
    CHECK_INT(manage_set_enabled(&rt, client, "com.example.w", false, ask_saved(&s)), ENOTSUP);
    CHECK_INT(a.calls + s.calls, 0);
    CHECK_INT(strcmp(manage_because(svc), "(not started)"), 0);
    (void)fake_send_message(&f, rep.port);
    turn();
    CHECK(svc->pid > 0);
    CHECK_INT(strcmp(manage_because(svc), "ipc (mach)"), 0);
    fake_release_send(&f, rep.port);
    fake_client_exit(&f, req.pid);
    fake_exit_child(&f, f.last_pid, 0);
    turn();
    CHECK_INT(fake_live(&f, &rt), live);
    close_world();
}

/* ---- many times, and with every allocation refused ---- */

/* A user comes, works and goes. Every step may fail; nothing may be left. */
static bool visit_previous; /* the file is no set, and its previous copy is */

/* What the program gives for a read in a visit. */
static void visit_read(void)
{
    if (!visit_previous) {
        fake_state_end(&f, ENOENT, NULL);
    }
    else if (f.state_previous) {
        fake_state_end(&f, 0, "<plist><dict><key>before</key><true/></dict></plist>");
    }
    else {
        fake_state_end(&f, EFBIG, NULL);
    }
    turn();
}

static void visit(bool may_fail)
{
    struct answer made;
    struct answer started;
    struct answer ended;
    struct answer user_ended;
    struct saved saved;
    struct service *svc = NULL;
    struct domain *gui;
    const char *why;
    static const char text[] =
        "<plist><dict><key>Label</key><string>j</string><key>Program</key><string>/bin/j</string>"
        "<key>MachServices</key><dict><key>svc.j</key><true/></dict></dict></plist>";
    int error = create("gui/501", &made);

    CHECK(error == 0 || (may_fail && made.calls == 0));
    if (error != 0) {
        CHECK(domain("gui/501") == NULL && domain("user/501") == NULL);
        turn();
        return;
    }
    turn();
    while (f.state_running) {
        visit_read();
    }
    CHECK_INT(made.calls, 1);
    gui = domain("gui/501");
    error = manage_load(&rt, gui, (const unsigned char *)text, sizeof(text) - 1, false, &svc, &why);
    CHECK(error == 0 || may_fail);
    CHECK_INT(gui->count, error == 0);
    CHECK(endpoint_find(rt.endpoints, "svc.j") == NULL);
    CHECK_INT(endpoint_find_in(rt.endpoints, gui->scope, "svc.j") != NULL, error == 0);
    if (error == 0) {
        CHECK_INT(manage_start(&rt, svc, false, ask(&started)), 0);
        turn();
        CHECK_INT(started.calls, 1);
        CHECK(started.error == 0 || may_fail);
    }
    error = manage_set_enabled(&rt, gui, "other", false, ask_saved(&saved));
    CHECK(error == 0 || may_fail);
    turn();
    /* A file that no memory was there to take is read again before the write. */
    while (f.state_running && !f.state_write) {
        visit_read();
    }
    if (f.state_running) {
        CHECK_INT(f.state_aside, visit_previous);
        CHECK(!visit_previous || strstr(f.state_bytes, "<key>before</key>") != NULL);
        fake_state_end(&f, 0, NULL);
        turn();
    }
    CHECK_INT(saved.calls, error == 0);
    CHECK_INT(manage_end_domain(&rt, gui, ask(&ended)), 0);
    if (svc != NULL && f.last_pid != 0 && fake_child_of(&f, f.last_pid) != NULL &&
        !fake_child_of(&f, f.last_pid)->exited) {
        fake_exit_child(&f, f.last_pid, 0);
    }
    turn();
    CHECK_INT(ended.calls, 1);
    CHECK_INT(manage_end_domain(&rt, domain("user/501"), ask(&user_ended)), 0);
    CHECK_INT(user_ended.calls, 1);
    turn();
}

static void test_no_memory(void)
{
    /* The second time with a file whose previous copy is the set. */
    for (int pass = 0; pass < 2; pass++) {
        bool failed = true;

        visit_previous = pass != 0;
        for (long at = 1; failed; at++) {
            open_world();
            f.fail_at = f.alloc_calls + at;
            visit(true);
            failed = f.failed_allocs != 0;
            f.fail_at = 0;
            CHECK_INT(fake_live(&f, &rt), live);
            CHECK_INT(fake_live_ports(&f), ports);
            CHECK_INT(rt.services_by_id.count + rt.services_by_pid.count + rt.domains_by_uid.count,
                      0);
            visit(false);
            CHECK_INT(fake_live(&f, &rt), live);
            close_world();
        }
    }
    visit_previous = false;
}

static void test_many_visits(void)
{
    open_world();
    for (int i = 0; i < 10000; i++) {
        visit(false);
    }
    CHECK_INT(fake_live(&f, &rt), live);
    CHECK_INT(fake_live_ports(&f), ports);
    CHECK_INT(f.spawn_calls, 10000);
    CHECK(rt.timers.first == NULL);
    close_world();
}

/* ---- what one user can take ---- */

/* A job whose one argument is that long. */
static int load_long(struct domain *d, int number, size_t length)
{
    char *text = malloc(length + 256);
    struct service *svc = NULL;
    const char *why = NULL;
    int n;
    int error;

    if (text == NULL) {
        abort();
    }
    n = sprintf(text,
                "<plist><dict>" ANY_SESSION "<key>Label</key><string>long.%d</string>"
                "<key>ProgramArguments</key>"
                "<array><string>/",
                number);
    memset(text + n, 'x', length);
    strcpy(text + n + length, "</string></array></dict></plist>");
    error = manage_load(&rt, d, (const unsigned char *)text, strlen(text), false, &svc, &why);
    CHECK(error == 0 || (why != NULL && strstr(why, "memory") != NULL));
    free(text);
    return error;
}

static void test_user_memory(void)
{
    struct domain *gui;
    struct domain *user;
    struct answer a;
    int loaded = 0;

    open_world();
    gui = make("gui/501");
    user = domain("user/501");
    while (loaded < 1000 && load_long(gui, loaded, 60000) == 0) {
        loaded++;
    }
    CHECK(loaded > 130 && loaded < 142); /* 16 MB: it is the program and an argument */
    CHECK_INT(gui->count, loaded);
    /* Both domains of the user count together, and nobody else's. */
    CHECK_INT(load_long(user, 0, 60000), ENOSPC);
    CHECK_INT(load_long(make("gui/502"), 0, 60000), 0);
    CHECK_INT(load_long(make("user/0"), 0, 60000), 0);
    CHECK_INT(load_long(&rt.system, 0, 60000), 0);
    CHECK_INT(manage_remove(&rt, service("gui/501/long.0"), ask(&a)), 0);
    CHECK_INT(load_long(user, 0, 60000), 0);
    close_world();
}

/* That many names, called after the job. */
static int load_names(struct domain *d, int number, int names)
{
    char *text = malloc((size_t)names * 64 + 512);
    struct service *svc = NULL;
    const char *why = NULL;
    int n;
    int error;

    if (text == NULL) {
        abort();
    }
    n = sprintf(text,
                "<plist><dict><key>Label</key><string>names.%d</string><key>Program</key>"
                "<string>/bin/job</string><key>MachServices</key><dict>",
                number);
    for (int i = 0; i < names; i++) {
        n += sprintf(text + n, "<key>n%d.%d</key><true/>", number, i);
    }
    strcpy(text + n, "</dict></dict></plist>");
    error = manage_load(&rt, d, (const unsigned char *)text, strlen(text), false, &svc, &why);
    CHECK(error == 0 || (why != NULL && strstr(why, "Mach services") != NULL));
    free(text);
    return error;
}

static void test_user_names(void)
{
    struct domain *gui;
    struct answer a;
    size_t before;

    fake_platform_init(&f);
    fake_more_ports(&f, 1u << 16);
    f.now_ms = 1000;
    CHECK_INT(runtime_init(&rt, &f.p, NULL, 0), 0);
    gui = make("gui/501");
    before = fake_live_ports(&f);
    for (int i = 0; i < 4; i++) {
        CHECK_INT(load_names(gui, i, 1000), 0);
    }
    CHECK_INT(load_names(gui, 4, 97), ENOSPC);
    CHECK_INT(load_names(gui, 4, 96), 0);
    CHECK_INT(load_names(gui, 5, 1), ENOSPC);
    CHECK_INT(gui->count, 5);
    CHECK_INT(load_names(gui, 5, 0), 0);
    CHECK_INT(fake_live_ports(&f), before + 2 * USER_NAMES_MAX);
    CHECK_INT(load_names(&rt.system, 6, 1000), 0);
    CHECK_INT(manage_remove(&rt, service("gui/501/names.0"), ask(&a)), 0);
    CHECK_INT(load_names(gui, 7, 1000), 0);
    close_world();
}

static void load_running(struct domain *d, const char *name, int number)
{
    char keys[300];

    snprintf(keys, sizeof(keys),
             ANY_SESSION "<key>Label</key><string>%s.%d</string><key>RunAtLoad</key><true/>", name,
             number);
    (void)load(d, keys);
}

static size_t waiting_in(const struct domain *d)
{
    size_t n = 0;

    for (const struct service *svc = d->services; svc != NULL; svc = svc->next) {
        n += svc->state == STATE_WAITING;
    }
    return n;
}

/* The jobs of a user that has no room wait in their order, and hold up nobody else. */
static void test_user_processes(void)
{
    struct domain *gui;
    struct domain *other;
    struct service *svc;
    int before;

    open_world();
    f.process_limit = 20;
    gui = make("gui/501");
    other = make("gui/502");
    for (int i = 0; i < 15; i++) {
        load_running(gui, "a", i);
    }
    CHECK_INT(f.spawn_calls, 10);
    CHECK_INT(waiting_in(gui), 5);
    CHECK_INT(fake_log_count_with(&f, "user 501: has 10 processes"), 1);
    load_running(domain("user/501"), "u", 0);
    CHECK_INT(service("user/501/u.0")->state, STATE_WAITING);
    load_running(other, "b", 0);
    load_running(&rt.system, "s", 0);
    CHECK_INT(service("gui/502/b.0")->state, STATE_RUNNING);
    CHECK_INT(service("system/s.0")->state, STATE_RUNNING);

    /* Two that end make room for two. */
    fake_exit_child(&f, service("gui/501/a.0")->pid, 0);
    fake_exit_child(&f, service("gui/501/a.1")->pid, 0);
    turn();
    CHECK_INT(service("gui/501/a.10")->state, STATE_RUNNING);
    CHECK_INT(service("gui/501/a.11")->state, STATE_RUNNING);
    CHECK_INT(waiting_in(gui), 3);

    /* Who is next is stopped, or taken away, and its turn goes on. */
    CHECK_INT(manage_stop(&rt, service("gui/501/a.12")), 0);
    CHECK_INT(service("gui/501/a.12")->state, STATE_LOADED);
    fake_exit_child(&f, service("gui/501/a.2")->pid, 0);
    turn();
    CHECK_INT(service("gui/501/a.13")->state, STATE_RUNNING);
    f.spawn_error = ENOENT; /* both that are left fail for good, one after the other */
    before = f.spawn_calls;
    fake_exit_child(&f, service("gui/501/a.3")->pid, 0);
    turn();
    f.spawn_error = 0;
    CHECK_INT(f.spawn_calls, before + 2);
    CHECK_INT(waiting_in(gui), 0);
    CHECK_INT(service("user/501/u.0")->state, STATE_LOADED);
    load_running(gui, "a", 20);
    svc = service("gui/501/a.20");
    CHECK_INT(svc->state, STATE_RUNNING);

    /* While the system has no process either, the user's turn is not lost. */
    load_running(gui, "c", 0);
    CHECK_INT(service("gui/501/c.0")->state, STATE_WAITING);
    f.spawn_error = EAGAIN;
    fake_exit_child(&f, svc->pid, 0);
    turn();
    CHECK_INT(service("gui/501/c.0")->state, STATE_WAITING);
    f.spawn_error = 0;
    turn();
    CHECK_INT(service("gui/501/c.0")->state, STATE_RUNNING);
    close_world();
}

/* Jobs that never get past xpcproxy each keep a descriptor of launchd. */
static void test_user_set_ups(void)
{
    struct domain *gui;
    int before;

    open_world();
    gui = make("gui/501");
    f.hold_set_up = true;
    for (int i = 0; i < 40; i++) {
        load_running(gui, "a", i);
        turn();
    }
    CHECK_INT(f.spawn_calls, USER_SET_UPS_MAX);
    CHECK_INT(waiting_in(gui), 40 - USER_SET_UPS_MAX);
    for (int i = 0; i < 40; i++) {
        load_running(&rt.system, "s", i);
    }
    CHECK_INT(waiting_in(&rt.system), 0);
    before = f.spawn_calls;
    fake_exit_child(&f, service("gui/501/a.0")->pid, SIGKILL);
    turn();
    CHECK_INT(f.spawn_calls, before + 1);
    f.hold_set_up = false;
    for (int i = 0; i < 20; i++) {
        turn();
    }
    CHECK_INT(waiting_in(gui), 0);
    close_world();
}

/* Two limits of different origin make a pair that setrlimit takes. */
static void test_merged_limits(void)
{
    static const struct {
        int64_t set_soft, set_hard;
        bool have_soft, have_hard;
        int64_t soft, hard;
        int64_t want_soft, want_hard;
    } cases[] = {
        {1000, 2000, false, true, 0, 100, 100, 100},
        {1000, 2000, true, false, 5000, 0, 2000, 2000},
        {-1, -1, false, true, 0, 100, 100, 100},
        {1000, 2000, true, false, -1, 0, 2000, 2000},
        {1000, 2000, false, true, 0, -1, 1000, -1},
        {1000, 2000, true, true, 7, 8, 7, 8},
        {1000, 2000, false, false, 0, 0, 1000, 2000},
        {100, 100, false, true, 0, 100, 100, 100},
    };
    static const struct {
        bool set;
        int64_t set_soft, set_hard;
        bool have_soft;
        int64_t soft, hard;
        int64_t want_soft, want_hard;
        bool want_lowers;
    } user[] = {
        {true, 1000, 2000, false, 0, 1000000, 1000, 2000, false},
        {true, 1000, 2000, false, 0, -1, 1000, 2000, false},
        {true, 1000, 2000, true, 5000, 1000000, 2000, 2000, false},
        {true, 1000, 2000, false, 0, 500, 500, 500, false},
        {true, 1000, 2000, false, 0, 2000, 1000, 2000, false},
        {true, -1, -1, false, 0, 1000000, 1000000, 1000000, false},
        {false, 0, 0, false, 0, 1000000, 0, 1000000, true},
        {false, 0, 0, true, 7, -1, 7, -1, true},
    };

    open_world();
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        struct limit set = {.have_soft = true,
                            .have_hard = true,
                            .soft = cases[i].set_soft,
                            .hard = cases[i].set_hard};
        struct limit job[LIMIT_COUNT];
        const struct limit *l = &job[LIMIT_NOFILE];

        CHECK_INT(manage_limit_set(&rt, LIMIT_NOFILE, &set), 0);
        memset(job, 0, sizeof(job));
        job[LIMIT_NOFILE].have_soft = cases[i].have_soft;
        job[LIMIT_NOFILE].have_hard = cases[i].have_hard;
        job[LIMIT_NOFILE].soft = cases[i].soft;
        job[LIMIT_NOFILE].hard = cases[i].hard;
        manage_job_limits(&rt, job, false);
        CHECK(l->have_soft && l->have_hard && !l->hard_lowers);
        CHECK_INT(l->soft, cases[i].want_soft);
        CHECK_INT(l->hard, cases[i].want_hard);
    }
    /*
     * A user wrote the property list: its hard limit lowers what root set and never raises
     * it. Where root set nothing, xpcproxy holds it to what the job inherits.
     */
    for (size_t i = 0; i < sizeof(user) / sizeof(user[0]); i++) {
        struct limit set = {.have_soft = true,
                            .have_hard = true,
                            .soft = user[i].set_soft,
                            .hard = user[i].set_hard};
        struct limit job[LIMIT_COUNT];
        const struct limit *l = &job[LIMIT_NOFILE];

        memset(rt.job_limits, 0, sizeof(rt.job_limits));
        if (user[i].set) {
            CHECK_INT(manage_limit_set(&rt, LIMIT_NOFILE, &set), 0);
        }
        memset(job, 0, sizeof(job));
        job[LIMIT_NOFILE].have_soft = user[i].have_soft;
        job[LIMIT_NOFILE].have_hard = true;
        job[LIMIT_NOFILE].soft = user[i].soft;
        job[LIMIT_NOFILE].hard = user[i].hard;
        job[LIMIT_NOFILE].hard_lowers = !user[i].want_lowers; /* it is worked out, never believed */
        manage_job_limits(&rt, job, true);
        CHECK(l->have_hard);
        CHECK_INT(l->hard, user[i].want_hard);
        CHECK_INT(l->hard_lowers, user[i].want_lowers);
        if (l->have_soft) {
            CHECK_INT(l->soft, user[i].want_soft);
        }
    }
    memset(rt.job_limits, 0, sizeof(rt.job_limits));
    close_world();
}

/* A file that could not be read this time is read again, never written over. */
static void test_not_read(void)
{
    static const char file[] = "<plist><dict><key>old</key><true/></dict></plist>";
    struct domain *gui;
    struct answer a;
    struct saved s;

    open_world();
    CHECK_INT(create("gui/501", &a), 0);
    turn();
    fake_state_end(&f, EMFILE, NULL);
    turn();
    CHECK(a.calls == 1 && a.error == 0); /* it stops no log-in */
    gui = domain("gui/501");
    turn();
    CHECK(!f.state_running);

    CHECK_INT(manage_set_enabled(&rt, gui, "new", false, ask_saved(&s)), 0);
    turn();
    CHECK(f.state_running && !f.state_write);
    fake_state_end(&f, EIO, NULL);
    turn();
    CHECK(s.calls == 1 && s.error == EIO);
    turn();
    CHECK(!f.state_running);

    CHECK_INT(manage_set_enabled(&rt, gui, "more", false, ask_saved(&s)), 0);
    turn();
    CHECK(f.state_running && !f.state_write);
    fake_state_end(&f, 0, file);
    turn();
    CHECK(s.calls == 0 && f.state_running && f.state_write && !f.state_aside);
    CHECK(strstr(f.state_bytes, "<key>old</key>") != NULL);
    CHECK(strstr(f.state_bytes, "<key>new</key>") != NULL);
    CHECK(strstr(f.state_bytes, "<key>more</key>") != NULL);
    fake_state_end(&f, 0, NULL);
    turn();
    CHECK(s.calls == 1 && s.error == 0);
    CHECK_INT(load_text(gui, LABEL("old"), NULL), 0);
    CHECK_INT(service("gui/501/old")->state, STATE_DISABLED);
    close_world();
}

/* What launchctl submit asks for: again after a failure, and only then. */
static void test_after_exit(void)
{
    static const int statuses[] = {0, 1 << 8, SIGKILL};

    for (int success = 0; success < 2; success++) {
        for (size_t i = 0; i < sizeof(statuses) / sizeof(statuses[0]); i++) {
            struct service *svc;
            bool again = (statuses[i] == 0) == (success != 0);

            open_world();
            svc = load(&rt.system,
                       success ? LABEL("j") "<key>KeepAlive</key><dict><key>SuccessfulExit</key>"
                                            "<true/></dict>"
                               : LABEL("j") "<key>KeepAlive</key><dict><key>SuccessfulExit</key>"
                                            "<false/></dict>");
            CHECK_INT(svc->state, STATE_RUNNING);
            fake_exit_child(&f, svc->pid, statuses[i]);
            turn();
            CHECK_INT(svc->state, again ? STATE_THROTTLED : STATE_LOADED);
            f.now_ms += 20000;
            turn();
            CHECK_INT(f.spawn_calls, again ? 2 : 1);
            close_world();
        }
    }
}

/* A user's words cannot make a line of the log, nor move the cursor of who reads it. */
static void test_log_lines(void)
{
    struct domain *gui;

    open_world();
    gui = make("gui/501");
    CHECK_INT(load_text(gui, LABEL("j") "<key>x\n[E] launchd: gone\x1b[2J\x7f</key><true/>", NULL),
              0);
    CHECK_INT(fake_log_count_with(&f, "x?[E] launchd: gone?[2J?"), 1);
    CHECK_INT(fake_log_count_with(&f, "x\n"), 0);
    close_world();
}

/* A job that can never start costs one try a second, whatever its throttle. */
static void test_never_starts(void)
{
    struct service *svc;

    open_world();
    f.spawn_error = E2BIG;
    svc = load(make("gui/501"), LABEL("j") "<key>KeepAlive</key><true/>"
                                           "<key>ThrottleInterval</key><integer>0</integer>");
    for (int i = 0; i < 100; i++) {
        turn();
    }
    CHECK_INT(f.spawn_calls, 1);
    CHECK_INT(svc->state, STATE_THROTTLED);
    CHECK(f.last_wait_ms > 0 || rt.timers.first->deadline_ms == f.now_ms + 1000);
    f.now_ms += 1000;
    turn();
    CHECK_INT(f.spawn_calls, 2);
    close_world();
}

/* A job that ends at once starts once a second at most, whatever its throttle says. */
static void test_ends_at_once(void)
{
    const char *const targets[] = {"gui/501", "system"};

    for (size_t t = 0; t < 2; t++) {
        struct service *svc;

        open_world();
        svc = load(t == 0 ? make(targets[t]) : &rt.system,
                   LABEL("e") "<key>KeepAlive</key><true/>"
                              "<key>ThrottleInterval</key><integer>0</integer>");
        CHECK_INT(svc->def.throttle_ms, 1000);
        CHECK_INT(fake_log_count_with(&f, "ThrottleInterval: less than 1 second"), 1);
        for (int i = 0; i < 100; i++) {
            turn();
            if (svc->pid > 0) {
                fake_exit_child(&f, svc->pid, 0);
            }
        }
        CHECK_INT(f.spawn_calls, 1);
        CHECK_INT(svc->state, STATE_THROTTLED);
        f.now_ms += 999;
        turn();
        CHECK_INT(f.spawn_calls, 1);
        f.now_ms += 1;
        turn();
        CHECK_INT(f.spawn_calls, 2);
        close_world();
    }
}

/* Its arguments are sent once more as the program. */
static void test_too_large_to_start(void)
{
    static char text[1100 * 1024];
    struct service *svc = NULL;
    const char *why = NULL;
    struct domain *gui;
    int n;

    open_world();
    gui = make("gui/501");
    n = sprintf(text, "<plist><dict><key>Label</key><string>j</string>"
                      "<key>ProgramArguments</key><array>");
    for (int i = 0; i < 20; i++) {
        text[n] = '\0';
        strcat(text + n, "<string>/");
        n += (int)strlen(text + n);
        memset(text + n, 'x', 50000);
        n += 50000;
        n += sprintf(text + n, "</string>");
    }
    n += sprintf(text + n, "</array></dict></plist>");
    CHECK_INT(manage_load(&rt, gui, (const unsigned char *)text, (size_t)n, false, &svc, &why),
              ENOSPC);
    CHECK(why != NULL && strstr(why, "too large") != NULL);
    CHECK_INT(gui->count, 0);
    close_world();
}

/* What goes wrong at the start of the program says nothing about the file. */
static void test_reader_does_not_start(void)
{
    static const int errors[] = {ENOENT, EPERM, EFBIG, EAGAIN, E2BIG};

    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
        struct domain *gui;
        struct answer a;
        struct saved s;

        open_world();
        f.state_error = errors[i];
        CHECK_INT(create("gui/501", &a), 0);
        turn();
        CHECK(a.calls == 1 && !f.state_running);
        f.state_error = 0;
        gui = domain("gui/501");
        CHECK_INT(manage_set_enabled(&rt, gui, "j", false, ask_saved(&s)), 0);
        turn();
        CHECK(f.state_running && !f.state_write);
        fake_state_end(&f, ENOENT, NULL);
        turn();
        CHECK(f.state_running && f.state_write && !f.state_aside);
        fake_state_end(&f, 0, NULL);
        turn();
        CHECK(s.calls == 1 && s.error == 0);
        close_world();
    }
}

/* A message for a job that waits for its start is what that start is for. */
static void test_message_while_waiting(void)
{
    struct domain *gui;
    struct service *svc;

    open_world();
    f.process_limit = 2;
    gui = make("gui/501");
    load_running(gui, "a", 0);
    svc = load(gui, LABEL("j") NAMES("n") "<key>RunAtLoad</key><true/>");
    CHECK_INT(svc->state, STATE_WAITING);
    (void)runtime_event(&rt, svc, EV_MESSAGE, NULL);
    fake_exit_child(&f, service("gui/501/a.0")->pid, 0);
    turn();
    CHECK_INT(svc->state, STATE_RUNNING);
    fake_exit_child(&f, svc->pid, 0);
    turn();
    CHECK_INT(svc->state, STATE_LOADED);
    CHECK_INT(svc->starts, 1);
    close_world();
}

/* A start that failed is no success either. */
static void test_after_failed_start(void)
{
    for (int success = 0; success < 2; success++) {
        struct service *svc;

        open_world();
        f.spawn_error = EACCES;
        svc = load(&rt.system, success ? LABEL("j") "<key>KeepAlive</key><dict>"
                                                    "<key>SuccessfulExit</key><true/></dict>"
                                       : LABEL("j") "<key>KeepAlive</key><dict>"
                                                    "<key>SuccessfulExit</key><false/></dict>");
        CHECK_INT(svc->state, success ? STATE_LOADED : STATE_THROTTLED);
        f.spawn_error = 0;
        f.now_ms += 20000;
        turn();
        CHECK_INT(svc->state, success ? STATE_LOADED : STATE_RUNNING);
        close_world();
    }
}

/* A throttle that expires does not go before those that wait already. */
static void test_order_of_starts(void)
{
    struct domain *gui;
    struct service *throttled;

    open_world();
    f.process_limit = 2;
    gui = make("gui/501");
    throttled = load(gui, LABEL("t") "<key>KeepAlive</key><true/>");
    fake_exit_child(&f, throttled->pid, 0);
    turn();
    CHECK_INT(throttled->state, STATE_THROTTLED);
    for (int i = 0; i < 3; i++) {
        load_running(gui, "a", i);
    }
    f.now_ms += 10000;
    fake_exit_child(&f, service("gui/501/a.0")->pid, 0);
    turn();
    CHECK_INT(service("gui/501/a.1")->state, STATE_RUNNING);
    CHECK_INT(service("gui/501/a.2")->state, STATE_WAITING);
    CHECK_INT(throttled->state, STATE_WAITING);
    fake_exit_child(&f, service("gui/501/a.1")->pid, 0);
    turn();
    CHECK_INT(service("gui/501/a.2")->state, STATE_RUNNING);
    fake_exit_child(&f, service("gui/501/a.2")->pid, 0);
    turn();
    CHECK_INT(throttled->state, STATE_RUNNING);
    close_world();
}

/* No change of a setting holds up the end. */
static void test_no_setting_at_the_end(void)
{
    struct domain *gui;

    open_world();
    gui = make("gui/501");
    load_running(gui, "a", 0);
    fake_add_signal(&f, SIGTERM);
    turn();
    CHECK(rt.shutting_down);
    CHECK_INT(manage_set_enabled(&rt, gui, "j", false, NULL), ESHUTDOWN);
    CHECK_INT(manage_set_enabled(&rt, &rt.system, "j", false, NULL), ESHUTDOWN);
    close_world();
}

void run_manage_tests(void)
{
    test_create();
    test_no_more_domains();
    test_end();
    test_end_while_reading();
    test_look_up();
    test_domain_ports();
    test_private_service_port();
    test_load();
    test_too_many_services();
    test_limits();
    test_start();
    test_start_fails();
    test_wait_exit();
    test_remove();
    test_remove_without_timeout();
    test_force();
    test_enable();
    test_enable_system();
    test_queue();
    test_system_file();
    test_previous_copy_used();
    test_previous_copy_of_no_use();
    test_previous_copy_not_read();
    test_no_previous_copy_wanted();
    test_end_while_previous_copy();
    test_system_previous_copy();
    test_slow_disk();
    test_log_of_users();
    test_too_large();
    test_job_without_limit();
    test_shutdown();
    test_client_domain();
    test_no_memory();
    test_many_visits();
    test_user_memory();
    test_user_names();
    test_user_processes();
    test_user_set_ups();
    test_merged_limits();
    test_not_read();
    test_after_exit();
    test_log_lines();
    test_never_starts();
    test_ends_at_once();
    test_too_large_to_start();
    test_reader_does_not_start();
    test_message_while_waiting();
    test_after_failed_start();
    test_order_of_starts();
    test_no_setting_at_the_end();
}
