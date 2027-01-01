/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host tests for the kernel-free bootstrap endpoint state machine and the
 * fake Mach port model: every state and event order, forged notifications,
 * allocation failure at every point, a 10,000 start/stop sweep and a fuzzer.
 */

#include "check.h"
#include "endpoint.h"
#include "fake_platform.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct env {
    struct fake_platform f;
    struct endpoint_domain *d;
};

static void env_init(struct env *e)
{
    fake_platform_init(&e->f);
    e->d = endpoint_domain_create(&e->f.p);
}

static void env_free(struct env *e)
{
    endpoint_domain_destroy(e->d);
    e->d = NULL;
    fake_platform_free(&e->f);
}

static size_t drain_events(struct env *e)
{
    struct bootstrap_event ev;
    size_t n = 0;

    while (e->f.p.next_bootstrap_event(e->f.p.ctx, &ev) == 1) {
        if (ev.kind == BOOTSTRAP_EVENT_MESSAGE) {
            endpoint_message_event(e->d, ev.port);
        }
        else {
            endpoint_notification(e->d, ev.port, ev.kind, ev.kernel);
        }
        n++;
    }
    return n;
}

static size_t take_actions(struct env *e, struct endpoint_action *out, size_t cap)
{
    size_t n = 0;

    while (n < cap && endpoint_next_action(e->d, &out[n])) {
        n++;
    }
    return n;
}

static int do_check_in(struct env *e, const char *name, pid_t pid, pid_t euid, bool kernel,
                       struct endpoint_reply *rep)
{
    struct endpoint_request req;

    memset(&req, 0, sizeof(req));
    req.routine = ENDPOINT_ROUTINE_CHECK_IN;
    req.name = name;
    req.pid = pid;
    req.euid = euid;
    req.kernel = kernel;
    return endpoint_request(e->d, &req, rep);
}

static int do_look_up(struct env *e, const char *name, int flags, pid_t target,
                      struct endpoint_reply *rep)
{
    struct endpoint_request req;

    memset(&req, 0, sizeof(req));
    req.routine = ENDPOINT_ROUTINE_LOOK_UP;
    req.name = name;
    req.flags = flags;
    req.target = target;
    req.pid = 1000;
    return endpoint_request(e->d, &req, rep);
}

static int do_register(struct env *e, const char *name, bootstrap_port_t port, pid_t pid,
                       pid_t euid, bool kernel)
{
    struct endpoint_request req;
    struct endpoint_reply rep;

    memset(&req, 0, sizeof(req));
    req.routine = ENDPOINT_ROUTINE_REGISTER;
    req.name = name;
    req.has_port = port != 0;
    req.port = port;
    req.pid = pid;
    req.euid = euid;
    req.kernel = kernel;
    return endpoint_request(e->d, &req, &rep);
}

static void test_first_message_starts_once(void)
{
    struct env e;
    struct endpoint_action acts[4];
    struct endpoint *ep;

    env_init(&e);
    CHECK_INT(
        endpoint_add_service(e.d, 7, "com.example.svc", false, "com.example.svc", false, false), 0);
    ep = endpoint_find(e.d, "com.example.svc");
    CHECK(ep != NULL);
    CHECK_INT(take_actions(&e, acts, 4), 0);

    fake_send_message(&e.f, ep->port);
    CHECK_INT(drain_events(&e), 1);
    CHECK_INT(take_actions(&e, acts, 4), 1);
    CHECK_INT(acts[0].kind, ENDPOINT_ACTION_START);
    CHECK_INT(acts[0].owner_id, 7);
    CHECK_INT(acts[0].port, ep->port);
    CHECK(strcmp(acts[0].label, "com.example.svc") == 0);
    CHECK_INT(take_actions(&e, acts, 4), 0);

    CHECK_INT(endpoint_add_child(e.d, 7, 200, true), 0);
    fake_send_message(&e.f, ep->port);
    CHECK_INT(drain_events(&e), 1);
    CHECK_INT(take_actions(&e, acts, 4), 0);
    env_free(&e);
}

static void test_check_in_and_reply(void)
{
    struct env e;
    struct endpoint_reply rep;
    struct endpoint *ep;
    bootstrap_port_t moved_port;

    env_init(&e);
    endpoint_add_service(e.d, 1, "a", true, "svc.checkin", true, false);
    ep = endpoint_find(e.d, "svc.checkin");
    moved_port = ep->port;
    CHECK_INT(endpoint_add_child(e.d, 1, 300, true), 0);

    CHECK_INT(do_check_in(&e, "svc.checkin", 400, 0, false, &rep), BOOTSTRAP_NOT_PRIVILEGED);
    CHECK_INT(ep->state, ENDPOINT_HELD);
    CHECK_INT(do_check_in(&e, "svc.checkin", 300, 0, true, &rep), BOOTSTRAP_NOT_PRIVILEGED);
    CHECK_INT(do_check_in(&e, "missing", 300, 0, false, &rep), BOOTSTRAP_UNKNOWN_SERVICE);

    CHECK_INT(do_check_in(&e, "svc.checkin", 300, 0, false, &rep), 0);
    CHECK_INT(rep.kind, ENDPOINT_REPLY_MOVE_RECEIVE);
    CHECK_INT(rep.port, moved_port);
    CHECK_INT(ep->state, ENDPOINT_MOVED);
    CHECK_INT(ep->notification_armed, 1);
    CHECK_INT(ep->visible, 0);
    {
        struct endpoint_reply dup;

        CHECK_INT(do_check_in(&e, "svc.checkin", 300, 0, false, &dup), BOOTSTRAP_SERVICE_ACTIVE);
    }

    CHECK_INT(fake_deliver_reply(&e.f, e.d, &rep, 300, true), 0);
    CHECK_INT(ep->visible, 1);
    CHECK(fake_port_is_moved(&e.f, moved_port));
    env_free(&e);
}

static void test_hide_until_check_in(void)
{
    struct env e;
    struct endpoint_reply rep;
    struct endpoint *ep;

    env_init(&e);
    endpoint_add_service(e.d, 1, "hidden", false, "svc.hidden", true, false);
    ep = endpoint_find(e.d, "svc.hidden");
    CHECK_INT(do_look_up(&e, "svc.hidden", 0, 0, &rep), BOOTSTRAP_UNKNOWN_SERVICE);
    endpoint_add_child(e.d, 1, 301, false);
    CHECK_INT(do_check_in(&e, "svc.hidden", 301, 0, false, &rep), 0);
    CHECK_INT(fake_deliver_reply(&e.f, e.d, &rep, 301, true), 0);
    CHECK_INT(do_look_up(&e, "svc.hidden", 0, 0, &rep), 0);
    CHECK_INT(rep.kind, ENDPOINT_REPLY_SEND);
    fake_release_send(&e.f, rep.port);

    endpoint_remove_owner(e.d, 1);
    CHECK(ep != NULL);
    CHECK(endpoint_find(e.d, "svc.hidden") == NULL);
    env_free(&e);
}

static void test_duplicate_name_first_keeps(void)
{
    struct env e;

    env_init(&e);
    CHECK_INT(endpoint_add_service(e.d, 1, "first", true, "dup", false, false), 0);
    CHECK_INT(endpoint_add_service(e.d, 2, "second", true, "dup", false, false),
              BOOTSTRAP_SERVICE_ACTIVE);
    CHECK(strcmp(endpoint_find(e.d, "dup")->owner->label, "first") == 0);
    CHECK_INT(endpoint_count(e.d), 1);
    endpoint_remove_owner(e.d, 1);
    CHECK_INT(endpoint_add_service(e.d, 2, "second", true, "dup", false, false), 0);
    endpoint_remove_owner(e.d, 2);
    CHECK(endpoint_find(e.d, "dup") == NULL);
    env_free(&e);
}

static void test_death_orders(void)
{
    struct env e;
    struct endpoint *ep;
    struct endpoint_reply rep;
    struct endpoint_action acts[4];

    /* Reaped first, port returns later with a message waiting. */
    env_init(&e);
    endpoint_add_service(e.d, 1, "a", true, "order.reapfirst", false, false);
    ep = endpoint_find(e.d, "order.reapfirst");
    endpoint_add_child(e.d, 1, 10, true);
    CHECK_INT(do_check_in(&e, "order.reapfirst", 10, 0, false, &rep), 0);
    CHECK_INT(fake_deliver_reply(&e.f, e.d, &rep, 10, true), 0);
    fake_send_message(&e.f, ep->port);
    CHECK_INT(drain_events(&e), 0); /* moved: no event */
    endpoint_drop_child(e.d, 10);
    CHECK_INT(take_actions(&e, acts, 4), 0); /* old instance still holds the port */
    fake_kill_process(&e.f, 10);
    CHECK_INT(drain_events(&e), 1);
    CHECK_INT(take_actions(&e, acts, 4), 1);
    CHECK_INT(acts[0].kind, ENDPOINT_ACTION_START);
    CHECK_INT(ep->state, ENDPOINT_RETURNED);

    env_free(&e);

    /* Port returns first, child is reaped after. */
    env_init(&e);
    endpoint_add_service(e.d, 1, "a", true, "order.returnfirst", false, false);
    ep = endpoint_find(e.d, "order.returnfirst");
    endpoint_add_child(e.d, 1, 11, true);
    CHECK_INT(do_check_in(&e, "order.returnfirst", 11, 0, false, &rep), 0);
    CHECK_INT(fake_deliver_reply(&e.f, e.d, &rep, 11, true), 0);
    fake_send_message(&e.f, ep->port);
    fake_kill_process(&e.f, 11);
    CHECK_INT(drain_events(&e), 1);
    CHECK_INT(take_actions(&e, acts, 4), 0); /* child is not reaped yet */
    endpoint_drop_child(e.d, 11);
    CHECK_INT(take_actions(&e, acts, 4), 1);
    CHECK_INT(acts[0].kind, ENDPOINT_ACTION_START);

    env_free(&e);

    /* Return with all messages read: no restart. */
    env_init(&e);
    endpoint_add_service(e.d, 1, "a", true, "order.read", false, false);
    ep = endpoint_find(e.d, "order.read");
    endpoint_add_child(e.d, 1, 12, true);
    CHECK_INT(do_check_in(&e, "order.read", 12, 0, false, &rep), 0);
    CHECK_INT(fake_deliver_reply(&e.f, e.d, &rep, 12, true), 0);
    fake_send_message(&e.f, ep->port);
    fake_take_messages(&e.f, ep->port, 1);
    fake_kill_process(&e.f, 12);
    CHECK_INT(drain_events(&e), 1);
    endpoint_drop_child(e.d, 12);
    CHECK_INT(take_actions(&e, acts, 4), 0);
    CHECK_INT(ep->state, ENDPOINT_RETURNED);

    env_free(&e);

    /* Death before check-in keeps a pending message for the next instance. */
    env_init(&e);
    endpoint_add_service(e.d, 1, "a", true, "order.precheckin", false, false);
    ep = endpoint_find(e.d, "order.precheckin");
    fake_send_message(&e.f, ep->port);
    CHECK_INT(drain_events(&e), 1);
    CHECK_INT(take_actions(&e, acts, 4), 1);
    endpoint_add_child(e.d, 1, 13, true);
    endpoint_drop_child(e.d, 13);
    CHECK_INT(take_actions(&e, acts, 4), 1);
    CHECK_INT(acts[0].kind, ENDPOINT_ACTION_START);
    CHECK_INT(ep->state, ENDPOINT_HELD);
    CHECK(fake_port_is_moved(&e.f, ep->port) == false);

    env_free(&e);

    /* A message on a returned port before the next start keeps it pending. */
    env_init(&e);
    endpoint_add_service(e.d, 1, "a", true, "order.returnedmsg", false, false);
    ep = endpoint_find(e.d, "order.returnedmsg");
    endpoint_add_child(e.d, 1, 14, true);
    CHECK_INT(do_check_in(&e, "order.returnedmsg", 14, 0, false, &rep), 0);
    CHECK_INT(fake_deliver_reply(&e.f, e.d, &rep, 14, true), 0);
    fake_kill_process(&e.f, 14);
    CHECK_INT(drain_events(&e), 1);
    fake_send_message(&e.f, ep->port);
    CHECK_INT(drain_events(&e), 1);
    endpoint_drop_child(e.d, 14);
    CHECK_INT(take_actions(&e, acts, 4), 1);
    CHECK_INT(acts[0].kind, ENDPOINT_ACTION_START);
    CHECK_INT(ep->state, ENDPOINT_RETURNED);
    env_free(&e);
}

static void test_reply_failure_keeps_name(void)
{
    struct env e;
    struct endpoint *ep;
    struct endpoint_reply rep;
    struct endpoint_action acts[4];
    bootstrap_port_t old_port;

    env_init(&e);
    endpoint_add_service(e.d, 1, "a", true, "svc.replyfail", false, false);
    ep = endpoint_find(e.d, "svc.replyfail");
    old_port = ep->port;
    CHECK_INT(fake_send_message(&e.f, old_port), old_port);
    endpoint_add_child(e.d, 1, 20, true);
    CHECK_INT(do_check_in(&e, "svc.replyfail", 20, 0, false, &rep), 0);
    CHECK_INT(fake_deliver_reply(&e.f, e.d, &rep, 20, false), 0);
    CHECK_INT(ep->state, ENDPOINT_HELD);
    CHECK(ep->port == old_port);
    CHECK_INT(ep->notification_armed, 1);
    CHECK_INT(fake_port_messages(&e.f, old_port), 1);
    CHECK_INT(take_actions(&e, acts, 4), 0); /* child 20 is still alive */
    endpoint_drop_child(e.d, 20);
    CHECK_INT(take_actions(&e, acts, 4), 0);
    CHECK_INT(do_look_up(&e, "svc.replyfail", 0, 0, &rep), 0);
    fake_release_send(&e.f, rep.port);
    CHECK_INT(fake_port_messages(&e.f, old_port), 1);
    CHECK_INT(fake_bad_releases(&e.f), 0);
    env_free(&e);
}

static void test_right_accounting(void)
{
    struct env e;
    struct endpoint *ep;
    struct endpoint_reply rep;
    bootstrap_port_t first;
    bootstrap_port_t second;

    env_init(&e);
    endpoint_add_service(e.d, 1, "a", true, "svc.rights", false, false);
    ep = endpoint_find(e.d, "svc.rights");
    CHECK_INT(do_look_up(&e, "svc.rights", 0, 0, &rep), 0);
    first = rep.port;
    CHECK_INT(fake_port_ext_sends(&e.f, ep->port), 1);
    CHECK_INT(do_look_up(&e, "svc.rights", 0, 0, &rep), 0);
    second = rep.port;
    CHECK_INT(fake_port_ext_sends(&e.f, ep->port), 2);
    fake_release_send(&e.f, first);
    CHECK_INT(fake_port_ext_sends(&e.f, ep->port), 1);
    fake_release_send(&e.f, first);
    CHECK_INT(fake_port_ext_sends(&e.f, ep->port), 1);
    CHECK_INT(fake_bad_releases(&e.f), 1);
    fake_release_send(&e.f, second);
    CHECK_INT(fake_port_ext_sends(&e.f, ep->port), 0);
    CHECK_INT(fake_bad_releases(&e.f), 1);
    env_free(&e);
}

static void test_lookup_rules(void)
{
    struct env e;
    struct endpoint_reply rep;

    env_init(&e);
    endpoint_add_service(e.d, 1, "rootjob", true, "svc.root", false, false);
    endpoint_add_service(e.d, 2, "userjob", false, "svc.user", false, false);
    CHECK_INT(do_look_up(&e, "svc.root", BOOTSTRAP_PRIVILEGED_SERVER, 0, &rep), 0);
    fake_release_send(&e.f, rep.port);
    CHECK_INT(do_look_up(&e, "svc.user", BOOTSTRAP_PRIVILEGED_SERVER, 0, &rep),
              BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK_INT(do_look_up(&e, "svc.user", 0, 0, &rep), 0);
    fake_release_send(&e.f, rep.port);
    CHECK_INT(do_look_up(&e, "svc.user", BOOTSTRAP_PER_PID_SERVICE, 0, &rep),
              BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK_INT(do_look_up(&e, "svc.user", 0, 501, &rep), BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK_INT(do_look_up(&e, "", 0, 0, &rep), BOOTSTRAP_UNKNOWN_SERVICE);
    env_free(&e);
}

static void test_register_and_parent(void)
{
    struct env e;
    struct endpoint_reply rep;
    struct endpoint_request req;
    bootstrap_port_t port;

    env_init(&e);
    endpoint_add_service(e.d, 1, "svc.owner", true, "svc.owner", false, false);
    endpoint_add_child(e.d, 1, 40, true);
    endpoint_add_child(e.d, 2, 41, false);
    endpoint_add_service(e.d, 2, "svc.user", false, "svc.user", false, false);
    endpoint_add_child(e.d, 2, 42, false);

    port = fake_new_registered(&e.f, "alias.one");
    CHECK_INT(do_register(&e, "alias.one", port, 40, 0, false), 0);
    CHECK_INT(do_register(&e, "alias.one", fake_new_registered(&e.f, "alias.dup"), 40, 0, false),
              BOOTSTRAP_SERVICE_ACTIVE);
    CHECK_INT(do_register(&e, "alias.two", 0, 40, 0, false), BOOTSTRAP_BAD_COUNT);
    CHECK_INT(do_register(&e, "", port, 40, 0, false), ENDPOINT_KERN_INVALID_ARGUMENT);
    CHECK_INT(
        do_register(&e, "alias.three", fake_new_registered(&e.f, "alias.three"), 40, 501, false),
        BOOTSTRAP_NOT_PRIVILEGED);
    CHECK_INT(do_register(&e, "alias.four", fake_new_registered(&e.f, "alias.four"), 42, 0, false),
              BOOTSTRAP_NOT_PRIVILEGED);
    CHECK_INT(do_register(&e, "alias.five", fake_new_registered(&e.f, "alias.five"), 999, 0, false),
              BOOTSTRAP_NOT_PRIVILEGED);
    CHECK_INT(do_register(&e, "alias.six", fake_new_registered(&e.f, "alias.six"), 40, 0, true),
              BOOTSTRAP_NOT_PRIVILEGED);
    CHECK_INT(do_register(&e, "alias.pid1", fake_new_registered(&e.f, "alias.pid1"), 1, 0, false),
              0);

    CHECK_INT(do_look_up(&e, "alias.one", 0, 0, &rep), 0);
    fake_release_send(&e.f, rep.port);
    CHECK_INT(do_check_in(&e, "alias.one", 40, 0, false, &rep), BOOTSTRAP_UNKNOWN_SERVICE);

    /* The owner exiting removes its aliases. */
    endpoint_drop_child(e.d, 40);
    CHECK(endpoint_find(e.d, "alias.one") == NULL);
    CHECK(endpoint_find(e.d, "alias.pid1") != NULL);
    CHECK_INT(do_look_up(&e, "alias.one", 0, 0, &rep), BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK(endpoint_find(e.d, "svc.owner") != NULL);

    /* A real dead-name notification removes a pid-1 alias. */
    {
        struct endpoint *alias = endpoint_find(e.d, "alias.pid1");

        CHECK_INT(endpoint_notification(e.d, alias->notify_port, BOOTSTRAP_EVENT_DEAD_NAME, true),
                  0);
        CHECK(endpoint_find(e.d, "alias.pid1") == NULL);
    }

    memset(&req, 0, sizeof(req));
    req.routine = ENDPOINT_ROUTINE_PARENT;
    req.pid = 40;
    /* Nobody says which domain that is. */
    CHECK_INT(endpoint_request(e.d, &req, &rep), BOOTSTRAP_NOT_PRIVILEGED);
    env_free(&e);
}

static void test_swap_integer_and_session(void)
{
    struct env e;
    struct endpoint_request req;
    struct endpoint_reply rep;

    env_init(&e);
    endpoint_add_child(e.d, 1, 50, true);
    memset(&req, 0, sizeof(req));
    req.routine = ENDPOINT_ROUTINE_SWAP_INTEGER;
    req.pid = 50;
    req.out_key = VPROC_GSK_IS_MANAGED;
    CHECK_INT(endpoint_request(e.d, &req, &rep), 0);
    CHECK_INT(rep.value, 1);
    req.pid = 51;
    CHECK_INT(endpoint_request(e.d, &req, &rep), 0);
    CHECK_INT(rep.value, 0);
    req.pid = 50;
    req.in_key = VPROC_GSK_IS_MANAGED;
    CHECK_INT(endpoint_request(e.d, &req, &rep), ENDPOINT_KERN_INVALID_ARGUMENT);
    req.in_key = 0;
    req.in_value = 1;
    CHECK_INT(endpoint_request(e.d, &req, &rep), ENDPOINT_KERN_INVALID_ARGUMENT);
    req.in_value = 0;
    req.out_key = 6;
    CHECK_INT(endpoint_request(e.d, &req, &rep), ENDPOINT_KERN_INVALID_ARGUMENT);
    req.out_key = 0;
    CHECK_INT(endpoint_request(e.d, &req, &rep), ENDPOINT_KERN_INVALID_ARGUMENT);

    memset(&req, 0, sizeof(req));
    req.routine = ENDPOINT_ROUTINE_SWITCH_SESSION;
    req.pid = 50;
    req.euid = 0;
    CHECK_INT(endpoint_request(e.d, &req, &rep), BOOTSTRAP_NOT_PRIVILEGED);
    env_free(&e);
}

static int refuse_port_create(void *ctx, const char *name, uint64_t guard,
                              bootstrap_port_t *service_port, bootstrap_port_t *notify_port)
{
    (void)ctx;
    (void)name;
    (void)guard;
    (void)service_port;
    (void)notify_port;
    return ENOMEM;
}

/* ResetAtClose destroys the old port before it makes the new one. When that
 * fails the name is not lost: look-ups say why, and the first one after memory
 * is back makes the port. */
static void test_reset_at_close_without_memory(void)
{
    struct env e;
    struct endpoint *ep;
    struct endpoint_reply rep;
    struct endpoint_request req;
    int (*create)(void *, const char *, uint64_t, bootstrap_port_t *, bootstrap_port_t *);

    env_init(&e);
    endpoint_add_service(e.d, 1, "a", true, "svc.reset", false, true);
    ep = endpoint_find(e.d, "svc.reset");
    endpoint_add_child(e.d, 1, 60, true);
    CHECK_INT(do_check_in(&e, "svc.reset", 60, 0, false, &rep), 0);
    CHECK_INT(fake_deliver_reply(&e.f, e.d, &rep, 60, true), 0);
    create = e.f.p.bootstrap_port_create;
    e.f.p.bootstrap_port_create = refuse_port_create;
    fake_kill_process(&e.f, 60);
    CHECK_INT(drain_events(&e), 1);
    CHECK_INT(ep->port, 0);
    CHECK_INT(ep->state, ENDPOINT_HELD);
    memset(&req, 0, sizeof(req));
    req.routine = ENDPOINT_ROUTINE_LOOK_UP;
    req.pid = 70;
    req.name = "svc.reset";
    CHECK_INT(endpoint_request(e.d, &req, &rep), BOOTSTRAP_NO_MEMORY);
    CHECK_INT(do_check_in(&e, "svc.reset", 60, 0, false, &rep), BOOTSTRAP_NO_MEMORY);
    e.f.p.bootstrap_port_create = create;
    CHECK_INT(endpoint_request(e.d, &req, &rep), 0);
    CHECK_INT(rep.kind, ENDPOINT_REPLY_SEND);
    CHECK(ep->port != 0 && ep->notify_port != 0);
    e.f.p.bootstrap_port_release_send(e.f.p.ctx, rep.port);
    CHECK_INT(do_check_in(&e, "svc.reset", 60, 0, false, &rep), 0);
    env_free(&e);
}

static void test_reset_at_close(void)
{
    struct env e;
    struct endpoint *ep;
    struct endpoint_reply rep;
    struct endpoint_action acts[4];
    bootstrap_port_t client;
    bootstrap_port_t old_port;

    env_init(&e);
    endpoint_add_service(e.d, 1, "a", true, "svc.reset", false, true);
    ep = endpoint_find(e.d, "svc.reset");
    endpoint_add_child(e.d, 1, 60, true);
    client = fake_hold_send(&e.f, ep->port);
    CHECK_INT(do_check_in(&e, "svc.reset", 60, 0, false, &rep), 0);
    CHECK_INT(fake_deliver_reply(&e.f, e.d, &rep, 60, true), 0);
    CHECK_INT(take_actions(&e, acts, 4), 0);
    old_port = ep->port;
    /* The job lets go of the receive right: clients lose the old port and
     * launchd makes the port again, with no STOP action. */
    fake_kill_process(&e.f, 60);
    CHECK_INT(drain_events(&e), 1);
    CHECK_INT(ep->state, ENDPOINT_HELD);
    CHECK(ep->port != 0 && ep->port != old_port);
    CHECK_INT(take_actions(&e, acts, 4), 0);
    CHECK_INT(do_check_in(&e, "svc.reset", 60, 0, false, &rep), 0);
    CHECK_INT(rep.port, ep->port);
    fake_release_send(&e.f, client);
    env_free(&e);

    /* Without ResetAtClose the port is recycled under the same name. */
    env_init(&e);
    endpoint_add_service(e.d, 1, "a", true, "svc.keep", false, false);
    ep = endpoint_find(e.d, "svc.keep");
    endpoint_add_child(e.d, 1, 61, true);
    client = fake_hold_send(&e.f, ep->port);
    CHECK_INT(do_check_in(&e, "svc.keep", 61, 0, false, &rep), 0);
    CHECK_INT(fake_deliver_reply(&e.f, e.d, &rep, 61, true), 0);
    old_port = ep->port;
    fake_kill_process(&e.f, 61);
    CHECK_INT(drain_events(&e), 1);
    CHECK_INT(ep->port, old_port);
    CHECK_INT(take_actions(&e, acts, 4), 0);
    fake_release_send(&e.f, client);
    env_free(&e);
}

static void test_forged_notification(void)
{
    struct env e;
    struct endpoint *ep;
    struct endpoint_action acts[4];

    env_init(&e);
    endpoint_add_service(e.d, 1, "a", true, "svc.forge", false, false);
    ep = endpoint_find(e.d, "svc.forge");
    fake_send_message(&e.f, ep->port);
    CHECK_INT(drain_events(&e), 1);
    CHECK_INT(take_actions(&e, acts, 4), 1);

    fake_forge_notification(&e.f, ep->notify_port, BOOTSTRAP_EVENT_DESTROYED);
    CHECK_INT(drain_events(&e), 1);
    CHECK_INT(ep->state, ENDPOINT_HELD);
    CHECK_INT(take_actions(&e, acts, 4), 0);

    fake_forge_notification(&e.f, ep->notify_port, BOOTSTRAP_EVENT_NO_SENDERS);
    CHECK_INT(drain_events(&e), 1);
    CHECK_INT(take_actions(&e, acts, 4), 0);

    CHECK_INT(endpoint_notification(e.d, 0xffff0001u, BOOTSTRAP_EVENT_DESTROYED, true),
              BOOTSTRAP_UNKNOWN_SERVICE);
    CHECK_INT(endpoint_notification(e.d, ep->notify_port, BOOTSTRAP_EVENT_DESTROYED, false),
              ENDPOINT_KERN_INVALID_ARGUMENT);
    CHECK_INT(endpoint_notification(e.d, ep->notify_port, (enum bootstrap_event_kind)99, true),
              ENDPOINT_KERN_INVALID_ARGUMENT);
    env_free(&e);
}

static void test_allocation_failures(void)
{
    long fail_at;

    for (fail_at = 1; fail_at < 200; fail_at++) {
        struct env e;
        int r;
        long before;

        bool hit = false;
        long failed_before;
        long live_op;
        size_t count_op;
        bootstrap_port_t alias_port;

        env_init(&e);
        endpoint_add_service(e.d, 1, "a", true, "svc.a", false, false);
        endpoint_add_service(e.d, 2, "b", true, "svc.b", false, false);
        endpoint_add_child(e.d, 1, 80, true);
        for (int k = 0; k < 8; k++) {
            endpoint_add_child(e.d, 2, 81 + k, true);
        }
        before = e.f.live;
        e.f.fail_at = e.f.alloc_calls + fail_at;
        e.f.failed_allocs = 0;

        failed_before = e.f.failed_allocs;
        live_op = e.f.live;
        count_op = endpoint_count(e.d);
        r = endpoint_add_service(e.d, 1, "a", true, "svc.c", false, false);
        if (e.f.failed_allocs != failed_before) {
            CHECK_INT(r, BOOTSTRAP_NO_MEMORY);
            CHECK(endpoint_find(e.d, "svc.c") == NULL);
            CHECK_INT(endpoint_count(e.d), count_op);
            CHECK_INT(e.f.live, live_op);
            hit = true;
        }
        else {
            CHECK_INT(r, 0);
        }

        failed_before = e.f.failed_allocs;
        live_op = e.f.live;
        count_op = endpoint_count(e.d);
        r = endpoint_add_child(e.d, 2, 89, true);
        if (e.f.failed_allocs != failed_before) {
            CHECK_INT(r, BOOTSTRAP_NO_MEMORY);
            CHECK_INT(e.f.live, live_op);
            hit = true;
        }
        else {
            CHECK_INT(r, 0);
        }

        failed_before = e.f.failed_allocs;
        live_op = e.f.live;
        count_op = endpoint_count(e.d);
        alias_port = fake_new_registered(&e.f, "alias.a");
        r = do_register(&e, "alias.a", alias_port, 80, 0, false);
        if (e.f.failed_allocs != failed_before) {
            CHECK_INT(r, BOOTSTRAP_NO_MEMORY);
            CHECK(endpoint_find(e.d, "alias.a") == NULL);
            CHECK_INT(endpoint_count(e.d), count_op);
            CHECK_INT(e.f.live, live_op);
            fake_release_send(&e.f, alias_port);
            hit = true;
        }
        else {
            CHECK_INT(r, 0);
        }

        endpoint_drop_child(e.d, 80);
        env_free(&e);
        CHECK_INT(e.f.live, 0);
        (void)before;
        if (!hit) {
            break;
        }
    }
    CHECK(fail_at > 1);
}

static void test_cycle_leak(void)
{
    struct env e;
    struct endpoint *ep;
    struct endpoint_reply rep;
    struct endpoint_action act;
    pid_t pid = 1000;
    long live_start;
    long live_empty;
    size_t ports_start;
    int i;

    env_init(&e);
    live_empty = e.f.live;
    CHECK_INT(endpoint_add_service(e.d, 1, "cyc", true, "svc.cycle", false, false), 0);
    ep = endpoint_find(e.d, "svc.cycle");
    live_start = e.f.live;
    ports_start = fake_live_ports(&e.f);

    for (i = 0; i < 10000; i++) {
        int r;

        fake_send_message(&e.f, ep->port);
        CHECK_INT(drain_events(&e), 1);
        CHECK(endpoint_next_action(e.d, &act));
        CHECK_INT(act.kind, ENDPOINT_ACTION_START);
        while (endpoint_next_action(e.d, &act)) {
        }
        CHECK_INT(endpoint_add_child(e.d, 1, pid, true), 0);
        r = do_check_in(&e, "svc.cycle", pid, 0, false, &rep);
        if (r != 0) {
            CHECK_INT(r, 0);
            break;
        }
        CHECK_INT(fake_deliver_reply(&e.f, e.d, &rep, pid, true), 0);
        fake_send_message(&e.f, ep->port);
        fake_kill_process(&e.f, pid);
        CHECK_INT(drain_events(&e), 1);
        endpoint_drop_child(e.d, pid);
        CHECK(endpoint_next_action(e.d, &act));
        CHECK_INT(act.kind, ENDPOINT_ACTION_START);
        while (endpoint_next_action(e.d, &act)) {
        }
        endpoint_drop_child(e.d, pid);
        pid++;
    }
    CHECK_INT(i, 10000);
    CHECK_INT(e.f.live, live_start);
    CHECK_INT(fake_live_ports(&e.f), ports_start);
    CHECK_INT(fake_event_count(&e.f), 0);
    endpoint_remove_owner(e.d, 1);
    CHECK_INT(endpoint_count(e.d), 0);
    CHECK_INT(e.f.live, live_empty);
    CHECK_INT(fake_live_ports(&e.f), 0);
    env_free(&e);
    CHECK_INT(e.f.live, 0);
}

static void test_fuzz(void)
{
    struct env e;
    uint32_t seed = 0x12345678u;
    int i;

    env_init(&e);
    endpoint_add_service(e.d, 1, "fuzz", true, "svc.fuzz", false, false);
    endpoint_add_child(e.d, 1, 90, true);
    for (i = 0; i < 3000; i++) {
        struct endpoint_request req;
        struct endpoint_reply rep;
        struct endpoint_action act;

        seed = seed * 1664525u + 1013904223u;
        memset(&req, 0, sizeof(req));
        req.routine = (enum endpoint_routine)(seed % 7u);
        req.pid = (seed >> 8) % 3u == 0 ? 90 : (pid_t)((seed >> 4) % 200u);
        req.euid = (seed >> 12) % 2u == 0 ? 0 : 501;
        req.kernel = ((seed >> 16) & 7u) == 0;
        req.flags = seed >> 20;
        req.target = (seed & 0x10u) ? 1 : 0;
        req.in_key = (seed & 0x20u) ? VPROC_GSK_IS_MANAGED : 0;
        req.in_value = (seed & 0x40u) ? 1 : 0;
        req.out_key = (seed & 0x80u) ? VPROC_GSK_IS_MANAGED : (int)(seed % 11u);
        req.has_port = (seed & 0x100u) != 0;
        req.port = 0;
        switch (seed % 5u) {
        case 0:
            req.name = "svc.fuzz";
            break;
        case 1:
            req.name = "missing";
            break;
        case 2:
            req.name = "";
            break;
        case 3:
            req.name = NULL;
            break;
        default:
            req.name = "svc.fuzz";
            break;
        }
        if (req.routine == ENDPOINT_ROUTINE_REGISTER && req.has_port && (seed & 0x200u) != 0) {
            bootstrap_port_t p = fake_new_registered(&e.f, "alias.fuzz");

            if (p != 0) {
                req.port = p;
                req.pid = 1;
                req.euid = 0;
                req.kernel = false;
            }
        }
        endpoint_request(e.d, &req, &rep);
        if (rep.kind == ENDPOINT_REPLY_SEND) {
            fake_release_send(&e.f, rep.port);
        }
        while (endpoint_next_action(e.d, &act)) {
        }
        if (i % 50 == 0) {
            drain_events(&e);
        }
        if (i % 200 == 0) {
            endpoint_remove_owner(e.d, 0);
            endpoint_remove_owner(e.d, 1);
            endpoint_add_service(e.d, 1, "fuzz", true, "svc.fuzz", false, false);
            endpoint_add_child(e.d, 1, 90, true);
        }
    }
    fake_clear_events(&e.f);
    endpoint_remove_owner(e.d, 0);
    endpoint_remove_owner(e.d, 1);
    endpoint_drop_child(e.d, 90);
    CHECK_INT(endpoint_count(e.d), 0);
    env_free(&e);
    CHECK_INT(e.f.live, 0);
}

static double now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

static void test_cost(void)
{
    struct env e;
    struct endpoint *ep;
    struct endpoint_reply rep;
    struct endpoint_action act;
    const int n = 20000;
    double t0;
    double lookup_ns;
    double first_ns;
    double checkin_ns;
    int i;

    env_init(&e);
    endpoint_add_service(e.d, 1, "cost", true, "svc.cost", false, false);
    ep = endpoint_find(e.d, "svc.cost");

    t0 = now_ns();
    for (i = 0; i < n; i++) {
        do_look_up(&e, "svc.cost", 0, 0, &rep);
        fake_release_send(&e.f, rep.port);
    }
    lookup_ns = (now_ns() - t0) / n;

    t0 = now_ns();
    for (i = 0; i < n; i++) {
        fake_send_message(&e.f, ep->port);
        drain_events(&e);
        endpoint_next_action(e.d, &act);
        endpoint_add_child(e.d, 1, 500, true);
        fake_kill_process(&e.f, 500);
        drain_events(&e);
        endpoint_drop_child(e.d, 500);
        while (endpoint_next_action(e.d, &act)) {
        }
    }
    first_ns = (now_ns() - t0) / n;

    t0 = now_ns();
    for (i = 0; i < n; i++) {
        endpoint_add_child(e.d, 1, 501, true);
        do_check_in(&e, "svc.cost", 501, 0, false, &rep);
        fake_deliver_reply(&e.f, e.d, &rep, 501, true);
        fake_kill_process(&e.f, 501);
        drain_events(&e);
        endpoint_drop_child(e.d, 501);
    }
    checkin_ns = (now_ns() - t0) / n;
    printf("endpoint cost: lookup %.0f ns, first-message start %.0f ns, check-in+return %.0f ns\n",
           lookup_ns, first_ns, checkin_ns);
    CHECK(lookup_ns < 1e6);
    CHECK(first_ns < 1e7);
    CHECK(checkin_ns < 1e7);
    env_free(&e);
}

/* The time to find, start and reap one service among count. */
static double cost_among(int count)
{
    static struct env e;
    struct endpoint_action act;
    double best = 1e18;
    char name[ENDPOINT_NAME_MAX];

    env_init(&e);
    for (int i = 1; i <= count; i++) {
        snprintf(name, sizeof(name), "svc.many.%d", i);
        endpoint_add_service(e.d, (uint64_t)i, "many", true, name, false, false);
    }
    for (int round = 0; round < 7; round++) {
        double t0 = now_ns();

        for (int i = 0; i < 500; i++) {
            int k = 1 + i * 7919 % count;

            snprintf(name, sizeof(name), "svc.many.%d", k);
            endpoint_message_event(e.d, endpoint_find(e.d, name)->port);
            CHECK(endpoint_next_action(e.d, &act));
            CHECK_INT(act.owner_id, k);
            endpoint_add_child(e.d, (uint64_t)k, 5000, true);
            endpoint_drop_child(e.d, 5000);
            CHECK(endpoint_next_action(e.d, &act));
        }
        t0 = (now_ns() - t0) / 500;
        best = t0 < best ? t0 : best;
    }
    env_free(&e);
    return best;
}

/* What one event costs must not depend on how many services there are. */
static void test_cost_does_not_grow(void)
{
    double few = cost_among(20);
    double many = cost_among(1000);

    printf("endpoint cost: %.0f ns among 20 services, %.0f ns among 1000\n", few, many);
    CHECK(many < few * 12);
}

static uint64_t test_scope_of(void *ctx, const struct endpoint_request *req)
{
    (void)ctx;
    return req->pid == 1000 ? 77 : 0;
}

static int test_bundle(void *ctx, const struct endpoint_request *req, uint64_t *scope)
{
    CHECK(strcmp(req->path, "/A.app/Contents/XPCServices/own.xpc") == 0);
    *scope = test_scope_of(ctx, req);
    return *scope != 0 ? 0 : BOOTSTRAP_NOT_PRIVILEGED;
}

/* user/501 has scope 80 and gui/501, below it, 81. */
static bootstrap_port_t domain_ports[2];

static size_t test_domains_of(void *ctx, const struct endpoint_request *req,
                              uint64_t scopes[ENDPOINT_DOMAINS_MAX])
{
    size_t n = 0;

    (void)ctx;
    if (req->domain == 0 || (req->euid != 0 && req->euid != 501)) {
        return 0;
    }
    if (req->domain == 81) {
        scopes[n++] = 81;
    }
    scopes[n++] = 80;
    return n;
}

static int test_parent_port(void *ctx, const struct endpoint_request *req, bootstrap_port_t *port)
{
    (void)ctx;
    *port = domain_ports[0];
    return req->domain == 81 ? 0 : BOOTSTRAP_UNKNOWN_SERVICE;
}

static int test_session_port(void *ctx, const struct endpoint_request *req, bootstrap_port_t *port)
{
    (void)ctx;
    (void)req;
    *port = domain_ports[1];
    return 0;
}

/* Which domain answers a look-up that comes on a domain's port. */
static void test_domain_look_up(void)
{
    static const struct endpoint_clients clients = {
        NULL, test_scope_of, test_bundle, test_domains_of, test_parent_port, test_session_port,
        NULL,
    };
    static const struct {
        uint64_t domain;
        uid_t euid;
        pid_t pid;
        uint64_t flags;
        const char *name;
        uint64_t scope;
        bool found;
    } cases[] = {
        {81, 501, 5, 0, "all", 81, true},
        {80, 501, 5, 0, "all", 80, true},
        {0, 501, 5, 0, "all", 0, true},
        {81, 501, 5, 0, "user", 80, true},
        {80, 501, 5, 0, "gui", 0, false},
        {81, 501, 5, 0, "sys", 0, true},
        /* The private name of a process comes before all of them. */
        {81, 501, 1000, 0, "all", 77, true},
        /* Another user's process, with a right it should not have, is in the system. */
        {81, 502, 5, 0, "all", 0, true},
        {81, 502, 5, 0, "gui", 0, false},
        {81, 0, 5, 0, "all", 81, true},
        /* No domain stands in for a system name. */
        {81, 501, 5, BOOTSTRAP_PRIVILEGED_SERVER, "all", 0, true},
        {81, 501, 5, BOOTSTRAP_PRIVILEGED_SERVER, "gui", 0, false},
        {81, 501, 5, BOOTSTRAP_PER_PID_SERVICE, "all", 0, false},
    };
    struct env e;
    struct endpoint_reply rep;
    struct endpoint_request req;

    env_init(&e);
    endpoint_set_clients(e.d, &clients);
    endpoint_add_service(e.d, 1, "s", true, "all", false, false);
    endpoint_add_service(e.d, 1, "s", true, "sys", false, false);
    endpoint_add_owner(e.d, 2, "u", 80);
    endpoint_add_service(e.d, 2, "u", false, "all", false, false);
    endpoint_add_service(e.d, 2, "u", false, "user", false, false);
    endpoint_add_owner(e.d, 3, "g", 81);
    endpoint_add_service(e.d, 3, "g", false, "all", false, false);
    endpoint_add_service(e.d, 3, "g", false, "gui", false, false);
    endpoint_add_owner(e.d, 4, "p", 77);
    endpoint_add_service(e.d, 4, "p", false, "all", false, false);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        struct endpoint *want =
            cases[i].found ? endpoint_find_in(e.d, cases[i].scope, cases[i].name) : NULL;
        uint32_t held = want != NULL ? fake_port_ext_sends(&e.f, want->port) : 0;

        memset(&req, 0, sizeof(req));
        req.routine = ENDPOINT_ROUTINE_LOOK_UP;
        req.pid = cases[i].pid;
        req.euid = cases[i].euid;
        req.domain = cases[i].domain;
        req.flags = cases[i].flags;
        req.name = cases[i].name;
        CHECK_INT(endpoint_request(e.d, &req, &rep), want != NULL ? 0 : BOOTSTRAP_UNKNOWN_SERVICE);
        if (want != NULL) {
            CHECK_INT(fake_port_ext_sends(&e.f, want->port), held + 1);
            fake_release_send(&e.f, rep.port);
        }
    }

    /* The ports of domains: for root, and from the kernel's word on who asks. */
    CHECK_INT(e.f.p.domain_port_create(&e.f, "user", 80, &domain_ports[0]), 0);
    CHECK_INT(e.f.p.domain_port_create(&e.f, "background", 82, &domain_ports[1]), 0);
    for (int session = 0; session < 2; session++) {
        memset(&req, 0, sizeof(req));
        req.routine = session ? ENDPOINT_ROUTINE_SWITCH_SESSION : ENDPOINT_ROUTINE_PARENT;
        req.pid = 5;
        req.domain = 81;
        CHECK_INT(endpoint_request(e.d, &req, &rep), 0);
        CHECK_INT(rep.kind, ENDPOINT_REPLY_SEND);
        CHECK_INT(fake_port_ext_sends(&e.f, domain_ports[session]), 1);
        fake_release_send(&e.f, rep.port);
        req.euid = 501;
        CHECK_INT(endpoint_request(e.d, &req, &rep), BOOTSTRAP_NOT_PRIVILEGED);
        req.euid = 0;
        req.kernel = true;
        CHECK_INT(endpoint_request(e.d, &req, &rep), BOOTSTRAP_NOT_PRIVILEGED);
    }
    memset(&req, 0, sizeof(req));
    req.routine = ENDPOINT_ROUTINE_PARENT;
    CHECK_INT(endpoint_request(e.d, &req, &rep), BOOTSTRAP_UNKNOWN_SERVICE);
    e.f.p.bootstrap_port_release(&e.f, domain_ports[0]);
    e.f.p.bootstrap_port_release(&e.f, domain_ports[1]);
    env_free(&e);
}

/* Who sees which of a system name, a private name and a name that is both. */
static void test_private_look_up(void)
{
    static const struct endpoint_clients clients = {
        .scope_of = test_scope_of,
        .look_up_bundle = test_bundle,
    };
    struct env e;
    struct endpoint_reply rep;
    struct endpoint_request req;

    env_init(&e);
    endpoint_set_clients(e.d, &clients);
    endpoint_add_service(e.d, 1, "sys", true, "both", false, false);
    endpoint_add_service(e.d, 1, "sys", true, "sysname", false, false);
    endpoint_add_owner(e.d, 2, "mine", 77);
    endpoint_add_service(e.d, 2, "mine", false, "both", false, false);
    endpoint_add_service(e.d, 2, "mine", false, "own", false, false);
#define SEES(pid_, name_, flags_, target_, id_)                                                    \
    do {                                                                                           \
        uint32_t held;                                                                             \
        struct endpoint *want = NULL;                                                              \
        memset(&req, 0, sizeof(req));                                                              \
        req.routine = ENDPOINT_ROUTINE_LOOK_UP;                                                    \
        req.pid = (pid_);                                                                          \
        req.name = (name_);                                                                        \
        req.flags = (flags_);                                                                      \
        req.target = (target_);                                                                    \
        if ((id_) != 0) {                                                                          \
            want = endpoint_find_in(e.d, (id_) == 1 ? 0 : 77, name_);                              \
        }                                                                                          \
        held = want != NULL ? fake_port_ext_sends(&e.f, want->port) : 0;                           \
        CHECK_INT(endpoint_request(e.d, &req, &rep), want ? 0 : BOOTSTRAP_UNKNOWN_SERVICE);        \
        if (want != NULL) {                                                                        \
            CHECK_INT(fake_port_ext_sends(&e.f, want->port), held + 1);                            \
            fake_release_send(&e.f, rep.port);                                                     \
        }                                                                                          \
    } while (0)
    SEES(1000, "both", 0, 0, 2);
    SEES(1000, "own", 0, 0, 2);
    SEES(1000, "sysname", 0, 0, 1);
    SEES(1000, "both", BOOTSTRAP_PRIVILEGED_SERVER, 0, 1);
    SEES(1000, "own", BOOTSTRAP_PRIVILEGED_SERVER, 0, 0);
    SEES(1000, "own", BOOTSTRAP_PER_PID_SERVICE, 0, 2);
    SEES(1000, "own", BOOTSTRAP_PER_PID_SERVICE, 1000, 2);
    SEES(1000, "sysname", BOOTSTRAP_PER_PID_SERVICE, 0, 0);
    SEES(1000, "sysname", 0, 1000, 0);
    SEES(1000, "own", BOOTSTRAP_PER_PID_SERVICE | BOOTSTRAP_PRIVILEGED_SERVER, 0, 0);
    SEES(2000, "both", 0, 0, 1);
    SEES(2000, "own", 0, 0, 0);
    SEES(2000, "own", BOOTSTRAP_PER_PID_SERVICE, 1000, 0);
    SEES(2000, "both", 0, 1000, 0);
#undef SEES
    memset(&req, 0, sizeof(req));
    req.routine = ENDPOINT_ROUTINE_LOOK_UP_BUNDLE;
    req.pid = 1000;
    req.name = "own";
    CHECK_INT(endpoint_request(e.d, &req, &rep), ENDPOINT_KERN_INVALID_ARGUMENT);
    req.path = "/A.app/Contents/XPCServices/own.xpc";
    CHECK_INT(endpoint_request(e.d, &req, &rep), 0);
    CHECK_INT(fake_port_ext_sends(&e.f, endpoint_find_in(e.d, 77, "own")->port), 1);
    fake_release_send(&e.f, rep.port);
    req.pid = 2000;
    CHECK_INT(endpoint_request(e.d, &req, &rep), BOOTSTRAP_NOT_PRIVILEGED);
    req.pid = 1000;
    req.kernel = true;
    CHECK_INT(endpoint_request(e.d, &req, &rep), BOOTSTRAP_NOT_PRIVILEGED);
    env_free(&e);
    CHECK_INT(e.f.live, 0);
}

/* Equal names in two scopes are two services, and each job sees only its own. */
static void test_scopes(void)
{
    struct env e;
    struct endpoint_reply rep;

    env_init(&e);
    CHECK_INT(endpoint_add_service(e.d, 1, "sys", true, "same", false, false), 0);
    CHECK_INT(endpoint_add_owner(e.d, 2, "mine", 77), 0);
    CHECK_INT(endpoint_add_service(e.d, 2, "mine", false, "same", false, false), 0);
    CHECK_INT(endpoint_add_service(e.d, 2, "mine", false, "same", false, false),
              BOOTSTRAP_SERVICE_ACTIVE);
    CHECK_INT(endpoint_add_service(e.d, 2, "mine", false, "own", false, false), 0);
    CHECK(endpoint_find(e.d, "same")->owner->id == 1);
    CHECK(endpoint_find_in(e.d, 77, "same")->owner->id == 2);
    CHECK(endpoint_find(e.d, "own") == NULL);
    CHECK(endpoint_find_in(e.d, 78, "own") == NULL);
    endpoint_add_child(e.d, 1, 10, true);
    endpoint_add_child(e.d, 2, 20, false);
    CHECK_INT(do_check_in(&e, "same", 20, 501, false, &rep), 0);
    CHECK_INT(rep.port, endpoint_find_in(e.d, 77, "same")->port);
    CHECK_INT(fake_deliver_reply(&e.f, e.d, &rep, 20, true), 0);
    CHECK_INT(endpoint_find(e.d, "same")->state, ENDPOINT_HELD);
    CHECK(do_check_in(&e, "own", 10, 0, false, &rep) != 0);
    CHECK(do_look_up(&e, "own", 0, 0, &rep) != 0);
    endpoint_remove_owner(e.d, 2);
    CHECK(endpoint_find_in(e.d, 77, "same") == NULL);
    CHECK(endpoint_find(e.d, "same") != NULL);
    env_free(&e);
    CHECK_INT(e.f.live, 0);
}

void run_endpoint_tests(void)
{
    test_first_message_starts_once();
    test_check_in_and_reply();
    test_hide_until_check_in();
    test_duplicate_name_first_keeps();
    test_death_orders();
    test_reply_failure_keeps_name();
    test_right_accounting();
    test_lookup_rules();
    test_register_and_parent();
    test_swap_integer_and_session();
    test_reset_at_close();
    test_reset_at_close_without_memory();
    test_forged_notification();
    test_allocation_failures();
    test_cycle_leak();
    test_fuzz();
    test_cost();
    test_cost_does_not_grow();
    test_scopes();
    test_private_look_up();
    test_domain_look_up();
}
