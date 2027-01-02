/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Random requests, exits, clients and failures. After each step the counts of every user
 * are compared with a recount, and the queues of waiting starts with the states: who
 * waits is in one queue, and nobody waits while there is room.
 */

#include "check.h"
#include "endpoint.h"
#include "fake_platform.h"
#include "manage.h"
#include "process.h"
#include "store.h"
#include "usage.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>

#define RUNS 120
#define STEPS 600
#define CLIENTS 20
#define FIRST_CLIENT 2000

static struct fake_platform f;
static struct runtime rt;
static uint32_t state;
static long asked;
static long answered;
static uint32_t versions[CLIENTS]; /* of the clients that run; 0: it does not */
static const uid_t uids[] = {0, 501, 502};

static unsigned below(unsigned n)
{
    state = state * 1103515245u + 12345u;
    return (state >> 12) % n;
}

/* ---- those who wait for an answer ---- */

static void service_done(struct service_waiter *waiter, int error, pid_t pid)
{
    (void)error;
    (void)pid;
    answered++;
    free(waiter);
}

static void saved_done(struct override_waiter *waiter, int error)
{
    (void)error;
    answered++;
    free(waiter);
}

static struct service_waiter *waiter_new(void)
{
    struct service_waiter *waiter = calloc(1, sizeof(*waiter));

    if (waiter == NULL) {
        abort();
    }
    waiter->done = service_done;
    asked++;
    return waiter;
}

static void refused(void *waiter)
{
    asked--;
    free(waiter);
}

/* ---- invariants ---- */

static size_t check_queue(const struct start_queue *queue)
{
    const struct service *previous = NULL;
    size_t length = 0;

    for (const struct service *s = queue->first; s != NULL; s = s->queue_next) {
        CHECK(s->queue == queue && s->queue_previous == previous);
        CHECK(s->state == STATE_WAITING && s->spawn_deferred);
        previous = s;
        length++;
    }
    CHECK(queue->last == previous);
    return length;
}

static struct service *service_in(const struct map_node *node)
{
    return MAP_ENTRY(node, struct service, by_id);
}

static size_t check_usage(struct usage *usage)
{
    struct usage sum;
    size_t waiting = check_queue(&usage->waiting);

    memset(&sum, 0, sizeof(sum));
    for (size_t i = 0; i < process_map_buckets(&rt.services_by_id); i++) {
        for (struct map_node *n = process_map_bucket(&rt.services_by_id, i); n != NULL;
             n = n->next) {
            const struct service *s = service_in(n);

            if (s->usage == usage) {
                sum.services++;
                sum.private_services += s->def.bundle_path != NULL;
                sum.processes += s->pid > 0;
                sum.set_ups += s->pid > 0 && !s->set_up;
                sum.bytes += s->usage_bytes;
                sum.names += s->usage_names;
            }
        }
    }
    CHECK(usage->services != 0);
    CHECK_INT(usage->services, sum.services);
    CHECK_INT(usage->private_services, sum.private_services);
    CHECK_INT(usage->processes, sum.processes);
    CHECK_INT(usage->set_ups, sum.set_ups);
    CHECK_INT(usage->bytes, sum.bytes);
    CHECK_INT(usage->names, sum.names);
    if (usage->uid != 0) {
        CHECK(sum.processes <= f.process_limit / 2 && sum.set_ups <= USER_SET_UPS_MAX);
    }
    if (usage->next != NULL) {
        CHECK(usage->next->queue == (usage->uid == 0 ? &rt.deferred : &rt.deferred_users));
        CHECK(usage->next->usage == usage);
    }
    CHECK(waiting == 0 || usage->next != NULL || !usage_may_start(&rt, usage));
    return waiting;
}

static bool check_world(void)
{
    int before = failures;
    size_t queued = check_queue(&rt.deferred) + check_queue(&rt.deferred_users);
    size_t waiting = 0;

    for (size_t i = 0; i < process_map_buckets(&rt.services_by_id); i++) {
        for (struct map_node *n = process_map_bucket(&rt.services_by_id, i); n != NULL;
             n = n->next) {
            const struct service *s = service_in(n);

            waiting += s->state == STATE_WAITING;
            CHECK((s->state == STATE_WAITING) == (s->queue != NULL));
            CHECK(s->queue != &rt.deferred || s->usage == NULL || s->usage->uid == 0);
            CHECK(s->queue != &rt.deferred_users || (s->usage != NULL && s->usage->uid != 0));
            CHECK((s->domain->kind == DOMAIN_SYSTEM) == (s->usage == NULL));
        }
    }
    for (size_t i = 0; i < process_map_buckets(&rt.usages); i++) {
        for (struct map_node *n = process_map_bucket(&rt.usages, i); n != NULL; n = n->next) {
            queued += check_usage(MAP_ENTRY(n, struct usage, by_uid));
        }
    }
    CHECK_INT(queued, waiting);
    return failures == before;
}

/* ---- steps ---- */

static struct service *any_service(void)
{
    size_t left;

    if (rt.services_by_id.count == 0) {
        return NULL;
    }
    left = below((unsigned)rt.services_by_id.count);
    for (size_t i = 0; i < process_map_buckets(&rt.services_by_id); i++) {
        for (struct map_node *n = process_map_bucket(&rt.services_by_id, i); n != NULL;
             n = n->next) {
            if (left-- == 0) {
                return service_in(n);
            }
        }
    }
    return NULL;
}

/* A service that requests can name: not one of a client. */
static struct service *any_job(void)
{
    struct service *svc = any_service();

    return svc != NULL && svc->domain->kind != DOMAIN_PID ? svc : NULL;
}

static pid_t any_child(void)
{
    unsigned count = 0;
    unsigned left;

    for (size_t i = 0; i < f.nchildren; i++) {
        count += !f.children[i].reaped && !f.children[i].exited;
    }
    if (count == 0) {
        return 0;
    }
    left = below(count);
    for (size_t i = 0; i < f.nchildren; i++) {
        if (!f.children[i].reaped && !f.children[i].exited && left-- == 0) {
            return f.children[i].pid;
        }
    }
    return 0;
}

static void child_ends(pid_t pid, int status)
{
    fake_kill_process(&f, pid);
    fake_exit_child(&f, pid, status);
}

static void load_job(struct domain *domain)
{
    static const char *const kinds[] = {
        "",
        "<key>KeepAlive</key><true/>",
        "<key>KeepAlive</key><dict><key>SuccessfulExit</key><false/></dict>",
        "<key>KeepAlive</key><dict><key>SuccessfulExit</key><true/></dict>",
        "<key>LaunchOnlyOnce</key><true/>",
        "<key>RemoveAfterExit</key><true/>",
        "<key>Disabled</key><true/>",
    };
    char text[1024];
    struct service *svc = NULL;
    const char *why = NULL;

    snprintf(text, sizeof(text),
             "<plist><dict><key>Label</key><string>j%u</string><key>ProgramArguments</key><array>"
             "<string>/bin/j</string></array><key>LimitLoadToSessionType</key><array>"
             "<string>Aqua</string><string>Background</string></array>%s%s"
             "<key>ThrottleInterval</key><integer>%u</integer><key>MachServices</key><dict>"
             "<key>m%u</key><true/></dict></dict></plist>",
             below(40), below(3) != 0 ? "<key>RunAtLoad</key><true/>" : "",
             kinds[below(sizeof(kinds) / sizeof(kinds[0]))], below(4), below(60));
    (void)manage_load(&rt, domain, (const unsigned char *)text, strlen(text), below(5) == 0, &svc,
                      &why);
}

static void ask_for_bundle(uint32_t version)
{
    unsigned c = below(CLIENTS);
    pid_t pid = FIRST_CLIENT + (pid_t)c;
    uid_t uid = uids[c % 3];
    struct endpoint_request req;
    struct endpoint_reply rep;
    char name[16];
    char path[64];

    if (versions[c] == 0) {
        versions[c] = version;
        fake_client_start(&f, pid, version);
    }
    memset(&req, 0, sizeof(req));
    memset(&rep, 0, sizeof(rep));
    snprintf(name, sizeof(name), "x%u", below(6));
    snprintf(path, sizeof(path), "/a/%s.xpc", name);
    req.routine = ENDPOINT_ROUTINE_LOOK_UP_BUNDLE;
    req.pid = pid;
    req.euid = uid;
    req.token[0] = req.token[1] = req.token[3] = uid;
    req.token[2] = 20;
    req.token[5] = (uint32_t)pid;
    req.token[7] = versions[c];
    req.name = name;
    req.path = path;
    if (endpoint_request(rt.endpoints, &req, &rep) == 0) {
        fake_send_message(&f, rep.port);
        fake_release_send(&f, rep.port);
    }
}

static void client_changes(uint32_t version)
{
    unsigned c = below(CLIENTS);
    pid_t pid = FIRST_CLIENT + (pid_t)c;

    if (versions[c] == 0) {
        return;
    }
    if (below(2) != 0) {
        fake_client_exit(&f, pid);
        versions[c] = 0;
    }
    else {
        versions[c] = version;
        fake_client_exec(&f, pid, version);
    }
}

static void state_program_ends(void)
{
    static const int errors[] = {0, ENOENT, EIO, EPERM};
    int error = errors[below(4)];

    if (f.state_running) {
        fake_state_end(&f, error,
                       error == 0 && !f.state_write
                           ? "<plist><dict><key>j1</key><true/></dict></plist>"
                           : NULL);
    }
}

static void step(uint32_t version)
{
    static const int spawn_errors[] = {0, 0, 0, EAGAIN, EMFILE, ENOMEM, ENOENT};
    struct target target = {.kind = below(2) != 0 ? DOMAIN_GUI : DOMAIN_USER,
                            .uid = uids[below(3)]};
    struct domain *domain = manage_find_domain(&rt, &target);
    struct service_waiter *waiter;
    struct override_waiter *saved;
    struct service *svc;
    pid_t pid;

    switch (below(23)) {
    case 0:
        waiter = waiter_new();
        if (manage_create_domain(&rt, &target, waiter) != 0) {
            refused(waiter);
        }
        break;
    case 1:
        if (below(12) == 0 && domain != NULL) {
            waiter = waiter_new();
            if (manage_end_domain(&rt, domain, waiter) != 0) {
                refused(waiter);
            }
        }
        break;
    case 2:
    case 3:
    case 4:
    case 5:
    case 6:
        domain = below(6) == 0 ? &rt.system : domain;
        if (domain != NULL) {
            load_job(domain);
        }
        break;
    case 7:
    case 8:
    case 9:
        for (unsigned i = below(5) + 1; i != 0 && (pid = any_child()) != 0; i--) {
            child_ends(pid, below(2) != 0 ? 0 : below(2) != 0 ? 1 << 8 : SIGKILL);
        }
        break;
    case 10:
        pid = any_child();
        if (pid != 0 && fake_child_of(&f, pid)->set_up_due) {
            fake_fail_child(&f, pid, "exec", below(2) != 0 ? ENOENT : ENOMEM);
        }
        break;
    case 11:
        f.hold_set_up = below(2) != 0;
        break;
    case 12:
        f.spawn_error = spawn_errors[below(7)];
        break;
    case 13:
        svc = any_job();
        if (svc != NULL) {
            (void)manage_stop(&rt, svc);
        }
        break;
    case 14:
        svc = any_job();
        if (svc != NULL) {
            waiter = waiter_new();
            if (manage_start(&rt, svc, below(2) != 0, waiter) != 0) {
                refused(waiter);
            }
        }
        break;
    case 15:
        svc = any_job();
        if (svc != NULL) {
            waiter = waiter_new();
            if (manage_remove(&rt, svc, waiter) != 0) {
                refused(waiter);
            }
        }
        break;
    case 16:
        svc = any_job();
        if (svc != NULL) {
            saved = calloc(1, sizeof(*saved));
            if (saved == NULL) {
                abort();
            }
            saved->done = saved_done;
            asked++;
            if (manage_set_enabled(&rt, svc->domain, svc->def.label, below(2) != 0, saved) != 0) {
                refused(saved);
            }
        }
        break;
    case 17:
    case 18:
    case 19:
        ask_for_bundle(version);
        break;
    case 20:
        client_changes(version);
        break;
    case 21:
        f.now_ms += below(30000);
        break;
    case 22:
        state_program_ends();
        break;
    }
}

/* Nothing starts any more, and once all processes have ended there is nothing to do. */
static void shut_down(void)
{
    int starts;

    f.spawn_error = below(3) != 0 ? 0 : EAGAIN;
    f.hold_set_up = below(2) != 0;
    fake_add_signal(&f, SIGTERM);
    for (int i = 0; i < 4; i++) {
        runtime_turn(&rt, 0);
    }
    (void)check_world();
    for (size_t i = 0; i < process_map_buckets(&rt.services_by_id); i++) {
        for (struct map_node *n = process_map_bucket(&rt.services_by_id, i); n != NULL;
             n = n->next) {
            CHECK(service_in(n)->state != STATE_WAITING);
        }
    }
    starts = f.spawn_calls;
    for (int i = 0; i < 3000; i++) {
        pid_t pid = any_child();

        if (pid == 0 && !f.state_running && rt.services_by_pid.count == 0 && !store_busy(&rt)) {
            break;
        }
        if (pid != 0) {
            child_ends(pid, 0);
        }
        if (f.state_running) {
            fake_state_end(&f, EIO, NULL);
        }
        runtime_turn(&rt, 0);
    }
    (void)check_world();
    CHECK_INT(rt.services_by_pid.count, 0);
    CHECK(!store_busy(&rt));
    CHECK_INT(f.spawn_calls, starts);
}

static bool run(uint32_t seed)
{
    bool no_memory = seed % 3 == 0;
    bool good = true;

    state = seed * 2654435761u;
    fake_platform_init(&f);
    fake_more_ports(&f, 1u << 14);
    f.now_ms = 1000;
    f.process_limit = 2 + below(50);
    memset(versions, 0, sizeof(versions));
    asked = answered = 0;
    CHECK_INT(runtime_init(&rt, &f.p, NULL, 0), 0);
    CHECK_INT(runtime_load(&rt), 0);
    for (uint32_t i = 1; good && i <= STEPS; i++) {
        if (no_memory && below(4) == 0) {
            f.fail_at = f.alloc_calls + 1 + (long)below(12);
            f.fail_sticky = below(3) == 0;
        }
        step(i);
        good = check_world();
        if (below(2) != 0) {
            runtime_turn(&rt, 0);
            good = check_world() && good;
        }
        f.fail_at = 0;
        f.nkills = 0;
        f.nlogs = 0;
    }
    shut_down();
    runtime_free(&rt);
    CHECK_INT(answered, asked);
    CHECK_INT(f.live, 0);
    CHECK_INT(fake_live_ports(&f), 0);
    fake_platform_free(&f);
    return good;
}

void run_model_tests(void)
{
    for (uint32_t seed = 1; seed <= RUNS; seed++) {
        int before = failures;

        if (!run(seed) || failures != before) {
            printf("model: seed %u\n", (unsigned)seed);
            return;
        }
    }
}
