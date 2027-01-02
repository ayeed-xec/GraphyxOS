/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host tests that drive Services/launchd/src/mach.c through the in-memory
 * Mach model in Tests/host/launchd/mach_stub. The model shares port names
 * between launchd's receive and send rights and counts rights the way the
 * kernel does, so leaked or double-released rights show up as a count that
 * does not return to its baseline.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/types.h>

#include "bootstrap_protocol.h"
#include "bootstrap_protocolServer.h"
#include "control.h"
#include "control_wire.h"
#include "endpoint.h"
#include "launchd.h"
#include "mach.h"
#include "mach_stub.h"
#include "platform.h"

/* More than launchd has room for in one message. */
#define OVERSIZED (CONTROL_REQUEST_MAX + 8192)

static int failures;
static int checks;
static int logs;
static size_t log_max_line;

static void check_int(long long got, long long want, const char *what)
{
    checks++;
    if (got != want) {
        failures++;
        fprintf(stderr, "FAIL %s: got %lld want %lld\n", what, got, want);
    }
}

static void check_true(bool got, const char *what)
{
    checks++;
    if (!got) {
        failures++;
        fprintf(stderr, "FAIL %s\n", what);
    }
}

static void *test_alloc(void *ctx, size_t size)
{
    (void)ctx;
    return malloc(size);
}

static void *test_realloc(void *ctx, void *ptr, size_t size)
{
    (void)ctx;
    return realloc(ptr, size);
}

static void test_free(void *ctx, void *ptr)
{
    (void)ctx;
    free(ptr);
}

static void test_log_write(void *ctx, enum log_level level, const char *line, size_t length)
{
    (void)ctx;
    (void)level;
    (void)line;
    logs++;
    if (length > log_max_line) {
        log_max_line = length;
    }
}

static uint64_t test_clock(void *ctx)
{
    (void)ctx;
    return 0; /* frozen: the rate limiter keeps its whole burst budget */
}

static struct platform pf;
static struct endpoint_domain *dom;
static struct log test_log;
static bootstrap_port_t boot_token;
static int base_rights;

static void wake(bootstrap_port_t token)
{
    struct kevent ev;
    uint32_t woken = 0;

    EV_SET(&ev, 3, EVFILT_MACHPORT, 0, 0, 0, (void *)(uintptr_t)token);
    mach_kqueue_event(&ev, &woken);
}

static void drain_events(void)
{
    struct bootstrap_event ev;

    while (mach_next_bootstrap_event(NULL, &ev) > 0) {
        if (ev.kind == BOOTSTRAP_EVENT_MESSAGE) {
            (void)endpoint_message_event(dom, ev.port);
        }
        else {
            (void)endpoint_notification(dom, ev.port, ev.kind, ev.kernel);
        }
    }
}

static void start_launchd(void)
{
    static const char *const bootstrap = "com.apple.xpc.launchd.domain.system";
    bootstrap_port_t service = 0;
    bootstrap_port_t notify = 0;

    if (dom != NULL) {
        endpoint_domain_destroy(dom);
        dom = endpoint_domain_create(&pf);
        check_true(dom != NULL, "endpoint_domain_create");
    }
    mk_reset();
    logs = 0;
    log_max_line = 0;
    check_int(mach_init(3), 0, "mach_init");
    mach_set_log(NULL, &test_log);
    mach_set_domain(NULL, dom);
    check_int(pf.bootstrap_port_create(pf.ctx, bootstrap, 1, &service, &notify), 0,
              "bootstrap_port_create");
    check_true(service != 0, "bootstrap service token");
    check_true(notify != 0, "bootstrap notify token");
    boot_token = service;
    base_rights = mk_launchd_right_count();
}

static void stop_launchd(void)
{
    mach_shutdown();
    check_int(mk_launchd_right_count(), 0, "right count after shutdown");
}

static int take_actions(struct endpoint_action *acts, int cap)
{
    int n = 0;

    while (n < cap && endpoint_next_action(dom, &acts[n])) {
        n++;
    }
    return n;
}

static mach_port_name_t send_lookup(mach_port_name_t reply, const char *name)
{
    __Request__look_up_t req;
    mach_port_name_t dest;

    memset(&req, 0, sizeof(req));
    req.Head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
    dest = mk_client_send_right_for_launchd_name(mk_service_recv_name(0));
    req.Head.msgh_remote_port = dest;
    req.Head.msgh_local_port = reply;
    req.Head.msgh_id = 403;
    req.NDR = NDR_record;
    snprintf(req.name, sizeof(req.name), "%s", name);
    req.target = 0;
    check_int(mk_client_send(dest, reply, &req, sizeof(req)), 0, "send look_up");
    return dest;
}

static mach_port_name_t send_check_in(mach_port_name_t reply, const char *name, pid_t pid)
{
    __Request__check_in_t req;
    mach_port_name_t dest;

    memset(&req, 0, sizeof(req));
    req.Head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
    dest = mk_client_send_right_for_launchd_name(mk_service_recv_name(0));
    req.Head.msgh_remote_port = dest;
    req.Head.msgh_local_port = reply;
    req.Head.msgh_id = 401;
    req.NDR = NDR_record;
    snprintf(req.name, sizeof(req.name), "%s", name);
    mk_set_client_identity(501, pid);
    check_int(mk_client_send(dest, reply, &req, sizeof(req)), 0, "send check_in");
    mk_set_client_identity(501, 4242);
    return dest;
}

static mach_port_name_t send_register(mach_port_name_t reply, const char *name,
                                      mach_port_name_t service_client_name, uid_t euid, pid_t pid)
{
    __Request__register_t req;
    mach_port_name_t dest;

    memset(&req, 0, sizeof(req));
    req.Head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE) |
                         MACH_MSGH_BITS_COMPLEX;
    dest = mk_client_send_right_for_launchd_name(mk_service_recv_name(0));
    req.Head.msgh_remote_port = dest;
    req.Head.msgh_local_port = reply;
    req.Head.msgh_id = 402;
    req.Head.msgh_size = (mach_msg_size_t)sizeof(req);
    req.msgh_body.msgh_descriptor_count = 1;
    req.service.name = service_client_name;
    req.service.type = MACH_MSG_PORT_DESCRIPTOR;
    req.service.disposition = MACH_MSG_TYPE_MOVE_SEND;
    req.NDR = NDR_record;
    snprintf(req.name, sizeof(req.name), "%s", name);
    mk_set_client_identity(euid, pid);
    check_int(mk_client_send(dest, reply, &req, sizeof(req)), 0, "send register");
    mk_set_client_identity(501, 4242);
    return dest;
}

static size_t request_size(mach_msg_id_t id)
{
    switch (id) {
    case 401:
        return sizeof(__Request__check_in_t);
    case 403:
        return sizeof(__Request__look_up_t);
    case 404:
        return sizeof(__Request__parent_t);
    case 405:
        return sizeof(__Request__swap_integer_t);
    case 406:
        return sizeof(__Request__switch_session_t);
    case 407:
        return sizeof(__Request__look_up_bundle_t);
    default:
        return sizeof(mach_msg_header_t);
    }
}

/* A complex message with a bad id must reply MIG_BAD_ID and drop
 * every right it received without walking launchd's stack. */
static void test_malformed_complex_bad_id(void)
{
    struct {
        mach_msg_header_t head;
        mach_msg_body_t body;
        mach_msg_port_descriptor_t desc;
        char tail[64];
    } junk;
    mach_port_name_t reply;
    unsigned char rbuf[512];
    size_t rsize = 0;

    start_launchd();
    reply = mk_client_reply_port();
    memset(&junk, 0, sizeof(junk));
    junk.head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE) |
                          MACH_MSGH_BITS_COMPLEX;
    junk.head.msgh_remote_port = mk_client_send_right_for_launchd_name(mk_service_recv_name(0));
    junk.head.msgh_local_port = reply;
    junk.head.msgh_id = 9999;
    junk.head.msgh_size = (mach_msg_size_t)sizeof(junk);
    junk.body.msgh_descriptor_count = 1;
    junk.desc.name = junk.head.msgh_remote_port;
    junk.desc.type = MACH_MSG_PORT_DESCRIPTOR;
    junk.desc.disposition = MACH_MSG_TYPE_MOVE_SEND;
    check_int(mk_client_send(junk.head.msgh_remote_port, reply, &junk, sizeof(junk)), 0,
              "send malformed complex");
    wake(boot_token);

    check_int(mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize), 0, "recv error reply");
    check_int(((mig_reply_error_t *)rbuf)->RetCode, MIG_BAD_ID, "RetCode for bad id");
    check_int(mk_launchd_right_count(), base_rights, "launchd rights after bad id");
    stop_launchd();
}

/* A complex message whose size does not match the routine. */
static void test_malformed_complex_bad_size(void)
{
    struct {
        mach_msg_header_t head;
        mach_msg_body_t body;
        mach_msg_port_descriptor_t desc;
        char tail[64];
    } junk;
    mach_port_name_t reply;
    unsigned char rbuf[512];
    size_t rsize = 0;

    start_launchd();
    reply = mk_client_reply_port();
    memset(&junk, 0, sizeof(junk));
    junk.head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE) |
                          MACH_MSGH_BITS_COMPLEX;
    junk.head.msgh_remote_port = mk_client_send_right_for_launchd_name(mk_service_recv_name(0));
    junk.head.msgh_local_port = reply;
    junk.head.msgh_id = 403;
    junk.head.msgh_size =
        (mach_msg_size_t)(sizeof(mach_msg_header_t) + sizeof(mach_msg_body_t) + 8);
    junk.body.msgh_descriptor_count = 1;
    junk.desc.name = junk.head.msgh_remote_port;
    junk.desc.type = MACH_MSG_PORT_DESCRIPTOR;
    junk.desc.disposition = MACH_MSG_TYPE_MOVE_SEND;
    check_int(mk_client_send(junk.head.msgh_remote_port, reply, &junk, sizeof(junk)), 0,
              "send short complex");
    wake(boot_token);
    check_int(mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize), 0, "recv short reply");
    check_int(((mig_reply_error_t *)rbuf)->RetCode, MIG_BAD_ARGUMENTS, "RetCode for bad size");
    check_int(mk_launchd_right_count(), base_rights, "launchd rights after bad size");
    stop_launchd();
}

/* ---- control requests, and the ports of domains ---- */

static struct {
    int calls;
    struct control_request last;
    unsigned char bytes[CONTROL_REQUEST_MAX];
    bool answer_later;
} control;

static void take_request(void *handler, const struct control_request *request)
{
    static const unsigned char answer[] = "the answer";

    check_true(handler == &control, "control handler");
    control.calls++;
    control.last = *request;
    if (request->length <= sizeof(control.bytes)) {
        memcpy(control.bytes, request->bytes, request->length);
    }
    if (!control.answer_later) {
        mach_control_reply(NULL, request->reply, answer, sizeof(answer));
    }
}

/* A payload with a frame that says it has body_length bytes after it. */
static mach_port_name_t send_control(mach_port_name_t port, mach_port_name_t reply, size_t size,
                                     uint32_t body_length)
{
    static union {
        mach_msg_header_t head;
        unsigned char bytes[CONTROL_REQUEST_MAX + 65536];
    } req;
    mach_port_name_t dest = mk_client_send_right_for_launchd_name(port);

    memset(&req, 0, sizeof(req.head) + size);
    req.head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
    req.head.msgh_id = CONTROL_MESSAGE_ID;
    for (size_t i = 0; i < size; i++) {
        req.bytes[sizeof(req.head) + i] = (unsigned char)(i * 7);
    }
    if (size >= 12) {
        memcpy(req.bytes + sizeof(req.head) + 8, &body_length, sizeof(body_length));
    }
    check_int(mk_client_send(dest, reply, &req, sizeof(req.head) + size), 0, "send control");
    return dest;
}

static void test_control(void)
{
    union {
        struct {
            mach_msg_header_t head;
            mach_msg_body_t body;
            mach_msg_ool_descriptor_t payload;
        } reply;
        unsigned char bytes[256];
    } got;
    mach_port_name_t reply;
    mach_port_name_t port;
    size_t size;

    start_launchd();
    port = mk_service_recv_name(0);
    mach_control_attach(NULL, take_request, &control);
    memset(&control, 0, sizeof(control));
    reply = mk_client_reply_port();
    mk_set_client_identity(501, 77);
    (void)send_control(port, reply, 24 + 104, 99);
    wake(boot_token);
    check_int(control.calls, 1, "control call");
    check_int(control.last.euid, 501, "euid from the token");
    check_int(control.last.pid, 77, "pid from the token");
    check_int((long long)control.last.scope, 0, "system scope");
    check_int((long long)control.last.length, 24 + 99, "padding is no payload");
    check_int(control.bytes[24], (unsigned char)(24 * 7), "payload byte");
    check_int(mk_client_recv(reply, &got, sizeof(got), &size), 0, "control reply");
    check_int(got.reply.head.msgh_id, CONTROL_MESSAGE_ID, "reply id");
    check_int(got.reply.payload.size, 11, "reply size");
    check_true(memcmp(got.reply.payload.address, "the answer", 11) == 0, "reply bytes");
    free(got.reply.payload.address);
    check_int(mk_client_recv(reply, &got, sizeof(got), &size), MACH_RCV_TIMED_OUT, "one reply");
    check_int(mk_launchd_right_count(), base_rights, "rights after a control request");

    /* A length that the message has not is for control_wire.c to refuse. */
    (void)send_control(port, reply, 24 + 104, 5);
    (void)send_control(port, reply, 24 + 104, 4000);
    (void)send_control(port, reply, 8, 0);
    wake(boot_token);
    check_int(control.calls, 4, "bad lengths are passed on");
    for (int i = 0; i < 3; i++) {
        check_int(mk_client_recv(reply, &got, sizeof(got), &size), 0, "reply to a bad length");
        free(got.reply.payload.address);
    }

    /* The largest one, and one that is too large, which is dropped with its reply right. */
    (void)send_control(port, reply, CONTROL_REQUEST_MAX, CONTROL_REQUEST_MAX - 24);
    (void)send_control(port, reply, CONTROL_REQUEST_MAX + 8192, 0);
    wake(boot_token);
    check_int(control.calls, 5, "largest control request");
    check_int((long long)control.last.length, CONTROL_REQUEST_MAX, "largest length");
    check_int(mk_client_recv(reply, &got, sizeof(got), &size), 0, "reply to the largest");
    free(got.reply.payload.address);
    check_int(mk_launchd_right_count(), base_rights, "rights after large requests");

    /* Without a reply right nobody can be answered, so nothing is done. */
    (void)send_control(port, MACH_PORT_NULL, 24, 0);
    wake(boot_token);
    check_int(control.calls, 5, "no reply right");

    /* An answer can come later, or never, or when the client is gone. */
    control.answer_later = true;
    (void)send_control(port, reply, 24, 0);
    wake(boot_token);
    check_int(mk_launchd_right_count(), base_rights + 1, "the reply right waits");
    mach_control_reply(NULL, control.last.reply, NULL, 0);
    check_int(mk_launchd_right_count(), base_rights, "a dropped answer");
    (void)send_control(port, reply, 24, 0);
    wake(boot_token);
    (void)mk_client_destroy_receive(reply);
    check_true(mach_control_reply(NULL, control.last.reply, (const unsigned char *)"x", 1) != 0,
               "an answer to nobody is known to be lost");
    check_int(mk_launchd_right_count(), base_rights, "an answer to nobody");

    /* One turn takes a bounded number of them. */
    reply = mk_client_reply_port();
    control.answer_later = false;
    control.calls = 0;
    for (int i = 0; i < 20; i++) {
        (void)send_control(port, reply, 24, 0);
    }
    wake(boot_token);
    check_int(control.calls, 16, "control requests in one turn");
    wake(boot_token);
    check_int(control.calls, 20, "the rest in the next");
    for (int i = 0; i < 20; i++) {
        check_int(mk_client_recv(reply, &got, sizeof(got), &size), 0, "reply of twenty");
        free(got.reply.payload.address);
    }
    /* The kernel hands over whole pages, and launchd's memory is nobody's business. */
    for (size_t length = 1; length <= 3 * 65536; length = length * 5 + 3) {
        unsigned char *answer = malloc(length + 64);

        if (answer == NULL) {
            abort();
        }
        memset(answer, 0xa5, length + 64);
        control.answer_later = true;
        (void)send_control(port, reply, 24, 0);
        wake(boot_token);
        check_int(mach_control_reply(NULL, control.last.reply, answer, length), 0,
                  "an answer that was sent");
        check_int(mk_client_recv(reply, &got, sizeof(got), &size), 0, "an answer of any length");
        check_int(got.reply.payload.size, (long long)length, "its length");
        check_true(memcmp(got.reply.payload.address, answer, length) == 0, "its bytes");
        free(got.reply.payload.address);
        free(answer);
    }
    check_int(mk_ool_leaks(), 0, "bytes of launchd beside its answers");
    control.answer_later = false;

    mach_control_attach(NULL, NULL, NULL);
    (void)send_control(port, reply, 24, 0);
    wake(boot_token);
    check_int(mk_launchd_right_count(), base_rights, "rights with no handler");
    stop_launchd();
}

static void test_domain_port(void)
{
    bootstrap_port_t user = 0;
    mach_port_name_t reply;
    int before;

    start_launchd();
    mach_control_attach(NULL, take_request, &control);
    memset(&control, 0, sizeof(control));
    control.answer_later = true;
    check_int(pf.domain_port_create(NULL, "domain.user.501", 0, &user), EINVAL, "scope 0");
    before = mk_launchd_right_count();
    check_int(pf.domain_port_create(NULL, "domain.user.501", 80, &user), 0, "domain port");
    check_true(mach_domain_port_name(user) != MACH_PORT_NULL, "its name for a job");
    check_true(mach_domain_port_name(boot_token) != mach_domain_port_name(user),
               "a port of its own");
    reply = mk_client_reply_port();
    (void)send_control(mach_domain_port_name(user), reply, 24, 0);
    wake(user);
    check_int((long long)control.last.scope, 80, "scope of the domain");
    mach_control_reply(NULL, control.last.reply, NULL, 0);
    (void)send_control(mk_service_recv_name(0), reply, 24, 0);
    wake(boot_token);
    check_int((long long)control.last.scope, 0, "scope of the system");
    mach_control_reply(NULL, control.last.reply, NULL, 0);
    pf.bootstrap_port_release(NULL, user);
    check_int(mach_domain_port_name(user), MACH_PORT_NULL, "a released domain port");
    check_int(mk_launchd_right_count(), before, "rights after the domain");
    check_true(mach_domain_port_name(boot_token) != MACH_PORT_NULL, "the system's port stays");
    stop_launchd();
}

/* A handle of a port that was released names no later port, however often its place is used. */
static void test_old_handle_stays_dead(void)
{
    bootstrap_port_t old = 0;
    bootstrap_port_t next = 0;
    int wrong = 0;

    start_launchd();
    check_int(pf.domain_port_create(NULL, "domain.user.501", 80, &old), 0, "domain port");
    pf.bootstrap_port_release(NULL, old);
    /* More often than a handle of 32 bits had generations. */
    for (int i = 0; i < 5000; i++) {
        int error = pf.domain_port_create(NULL, "domain.user.501", 80, &next);

        if (error != 0) {
            check_int(error, 0, "a domain port once more");
            check_int(i, -1, "which time");
            wrong = -1;
            break;
        }
        wrong += mach_domain_port_name(old) != MACH_PORT_NULL || next == old;
        pf.bootstrap_port_release(NULL, next);
    }
    check_int(wrong, 0, "an old handle that names a later port");
    stop_launchd();
}

/* ---- look_up_bundle (407) ---- */

static mach_port_name_t look_up(const char *name, int *code);

static struct endpoint_request seen; /* the last request the clients' callbacks got */
static char seen_name[ENDPOINT_NAME_MAX];
static char seen_path[BUNDLE_PATH_MAX];
static int bundle_calls;
static int bundle_error;

static uint64_t test_scope_of(void *ctx, const struct endpoint_request *req)
{
    (void)ctx;
    seen = *req;
    return 0;
}

/* Serves every name from one private service, svc.private in scope 5. */
static int test_look_up_bundle(void *ctx, const struct endpoint_request *req, uint64_t *scope)
{
    (void)ctx;
    seen = *req;
    snprintf(seen_name, sizeof(seen_name), "%s", req->name);
    snprintf(seen_path, sizeof(seen_path), "%s", req->path);
    bundle_calls++;
    *scope = 5;
    return bundle_error;
}

static void start_with_bundles(void)
{
    static const struct endpoint_clients clients = {
        .scope_of = test_scope_of,
        .look_up_bundle = test_look_up_bundle,
    };

    start_launchd();
    endpoint_set_clients(dom, &clients);
    check_int(endpoint_add_owner(dom, 9, "svc.private", 5), 0, "add private owner");
    check_int(endpoint_add_service(dom, 9, "svc.private", false, "svc.private", false, false), 0,
              "add private service");
    base_rights = mk_launchd_right_count();
    bundle_calls = 0;
    bundle_error = 0;
    memset(&seen, 0, sizeof(seen));
}

static void bundle_request(__Request__look_up_bundle_t *req, mach_port_name_t reply,
                           const char *name, const char *path)
{
    memset(req, 0, sizeof(*req));
    req->Head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
    req->Head.msgh_remote_port = mk_client_send_right_for_launchd_name(mk_service_recv_name(0));
    req->Head.msgh_local_port = reply;
    req->Head.msgh_id = 407;
    req->NDR = NDR_record;
    snprintf(req->name, sizeof(req->name), "%s", name);
    snprintf(req->path, sizeof(req->path), "%s", path);
}

/* Sends the message and returns the code of the reply; *port is what it carried. */
static int send_bundle(void *message, size_t size, mach_port_name_t reply, mach_port_name_t *port)
{
    unsigned char rbuf[512];
    mach_msg_header_t *head = message;
    size_t rsize = 0;

    *port = MACH_PORT_NULL;
    check_int(mk_client_send(head->msgh_remote_port, reply, message, size), 0,
              "send look_up_bundle");
    wake(boot_token);
    check_int(mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize), 0, "recv look_up_bundle reply");
    head = (mach_msg_header_t *)rbuf;
    check_int(head->msgh_id, 507, "reply id");
    if ((head->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0) {
        return ((mig_reply_error_t *)rbuf)->RetCode;
    }
    check_int((long long)rsize, sizeof(__Reply__look_up_bundle_t), "reply size");
    *port = ((__Reply__look_up_bundle_t *)rbuf)->service.name;
    return 0;
}

static void check_token(uid_t euid, pid_t pid)
{
    const uint32_t want[8] = {10, euid, 12, 13, 14, (uint32_t)pid, 16, 17};

    check_int(memcmp(seen.token, want, sizeof(want)), 0, "the whole audit token");
    check_int(seen.pid, pid, "pid of the token");
    check_int(seen.euid, euid, "euid of the token");
    check_true(!seen.kernel, "not the kernel");
}

static void test_look_up_bundle_reply(void)
{
    __Request__look_up_bundle_t req;
    struct endpoint_action act[2];
    mach_port_name_t reply;
    mach_port_name_t port;
    char longest[BUNDLE_PATH_MAX];
    char name[ENDPOINT_NAME_MAX];
    int code;

    start_with_bundles();
    reply = mk_client_reply_port();
    mk_set_client_identity(502, 777);
    bundle_request(&req, reply, "svc.private", "/A.app/svc.private.xpc");
    check_int(send_bundle(&req, sizeof(req), reply, &port), 0, "look_up_bundle");
    check_true(port != MACH_PORT_NULL, "look_up_bundle gives a right");
    check_int(strcmp(seen_name, "svc.private"), 0, "name");
    check_int(strcmp(seen_path, "/A.app/svc.private.xpc"), 0, "path");
    check_token(502, 777);
    check_int(mk_launchd_right_count(), base_rights, "rights after look_up_bundle");

    /* The right is one to the private service. */
    memset(&req.Head, 0, sizeof(req.Head));
    req.Head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
    check_int(mk_client_send(port, MACH_PORT_NULL, &req, sizeof(req.Head)), 0, "message to it");
    wake(endpoint_find_in(dom, 5, "svc.private")->port);
    drain_events();
    check_int(take_actions(act, 2), 1, "message wants a start");
    check_int((long long)act[0].owner_id, 9, "of the private service");

    /* Every other request has the whole token, too. */
    mk_set_client_identity(503, 778);
    memset(&seen, 0, sizeof(seen));
    (void)look_up("svc.none", &code);
    check_token(503, 778);

    /* Longest strings, and one byte more. */
    memset(longest, 'p', sizeof(longest));
    longest[0] = '/';
    longest[sizeof(longest) - 1] = '\0';
    memset(name, 'n', sizeof(name));
    name[sizeof(name) - 1] = '\0';
    bundle_request(&req, reply, name, longest);
    check_int(send_bundle(&req, sizeof(req), reply, &port), BOOTSTRAP_UNKNOWN_SERVICE,
              "longest strings");
    check_int((long long)strlen(seen_path), BUNDLE_PATH_MAX - 1, "whole path");
    check_int((long long)strlen(seen_name), ENDPOINT_NAME_MAX - 1, "whole name");
    bundle_calls = 0;
    memset(req.path, 'p', sizeof(req.path));
    check_int(send_bundle(&req, sizeof(req), reply, &port), MIG_BAD_ARGUMENTS, "path without NUL");
    bundle_request(&req, reply, "svc.private", "/x.xpc");
    memset(req.name, 'n', sizeof(req.name));
    check_int(send_bundle(&req, sizeof(req), reply, &port), MIG_BAD_ARGUMENTS, "name without NUL");
    bundle_request(&req, reply, "svc.private", "/x.xpc");
    check_int(send_bundle(&req, sizeof(req) - 4, reply, &port), MIG_BAD_ARGUMENTS, "short message");
    check_int(bundle_calls, 0, "malformed requests go no further");
    check_int(mk_launchd_right_count(), base_rights, "rights after malformed requests");

    bundle_error = BOOTSTRAP_NO_MEMORY;
    bundle_request(&req, reply, "svc.private", "/x.xpc");
    check_int(send_bundle(&req, sizeof(req), reply, &port), BOOTSTRAP_NO_MEMORY, "refusal");
    check_int(mk_launchd_right_count(), base_rights, "rights after a refusal");
    mk_set_client_identity(501, 4242);
    stop_launchd();
}

/* A message that carries a right is refused, and the right destroyed. */
static void test_look_up_bundle_complex(void)
{
    __Request__look_up_bundle_t req;
    mach_port_name_t reply;
    mach_port_name_t port;
    mach_msg_body_t *body = (mach_msg_body_t *)(void *)(&req.Head + 1);
    mach_msg_port_descriptor_t *desc = (mach_msg_port_descriptor_t *)(void *)(body + 1);

    start_with_bundles();
    reply = mk_client_reply_port();
    bundle_request(&req, reply, "svc.private", "/x.xpc");
    req.Head.msgh_bits |= MACH_MSGH_BITS_COMPLEX;
    memset(body, 0, sizeof(*body) + sizeof(*desc));
    body->msgh_descriptor_count = 1;
    desc->name = req.Head.msgh_remote_port;
    desc->type = MACH_MSG_PORT_DESCRIPTOR;
    desc->disposition = MACH_MSG_TYPE_COPY_SEND;
    check_int(send_bundle(&req, sizeof(req), reply, &port), MIG_BAD_ARGUMENTS, "complex message");
    check_int(bundle_calls, 0, "complex message goes no further");
    check_int(mk_launchd_right_count(), base_rights, "rights after a complex message");
    stop_launchd();
}

static void test_look_up_bundle_reply_failure(void)
{
    __Request__look_up_bundle_t req;
    mach_port_name_t reply;

    start_with_bundles();
    reply = mk_client_reply_port();
    bundle_request(&req, reply, "svc.private", "/x.xpc");
    check_int(mk_client_send(req.Head.msgh_remote_port, reply, &req, sizeof(req)), 0,
              "send look_up_bundle");
    mk_client_destroy_receive(reply);
    wake(boot_token);
    check_int(bundle_calls, 1, "request served");
    check_int(mk_launchd_right_count(), base_rights, "rights after a reply nobody gets");
    check_int(mach_port_send_count(NULL, endpoint_find_in(dom, 5, "svc.private")->port), 0,
              "no send right counted");
    stop_launchd();
}

/* A look_up whose reply cannot be sent must release the reply right
 * and the carried send right; the counts return to baseline. */
static void test_reply_send_failure_releases_rights(void)
{
    mach_port_name_t reply;

    start_launchd();
    check_int(endpoint_add_service(dom, 7, "job", true, "svc.r", false, false), 0, "add service");
    base_rights = mk_launchd_right_count();
    reply = mk_client_reply_port();
    send_lookup(reply, "svc.r");
    mk_client_destroy_receive(reply);
    wake(boot_token);
    check_int(mk_launchd_right_count(), base_rights, "rights after failed reply");
    stop_launchd();
}

/* The parent look-up reply carries a copied send right; when the
 * reply fails that copy must be released too. */
static void test_parent_reply_failure_releases_copy(void)
{
    mach_port_name_t reply;
    __Request__parent_t req;

    start_launchd();
    reply = mk_client_reply_port();
    memset(&req, 0, sizeof(req));
    req.Head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
    req.Head.msgh_remote_port = mk_client_send_right_for_launchd_name(mk_service_recv_name(0));
    req.Head.msgh_local_port = reply;
    req.Head.msgh_id = 404;
    check_int(mk_client_send(req.Head.msgh_remote_port, reply, &req, sizeof(req)), 0,
              "send parent");
    mk_client_destroy_receive(reply);
    wake(boot_token);
    check_int(mk_launchd_right_count(), base_rights, "rights after failed parent reply");
    stop_launchd();
}

/* The mach.c token of a service's port, as a name in launchd's space. */
static mach_port_name_t service_port_name(int index)
{
    mach_port_name_t name = mk_service_recv_name(index);

    check_true(name != MACH_PORT_NULL, "service port exists");
    return name;
}

static mach_port_name_t check_in_ok(const char *name, pid_t pid)
{
    unsigned char rbuf[512];
    size_t rsize = 0;
    mach_port_name_t reply = mk_client_reply_port();

    send_check_in(reply, name, pid);
    wake(boot_token);
    check_int(mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize), 0, "recv check-in reply");
    check_true((((mach_msg_header_t *)rbuf)->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0,
               "check-in accepted");
    return ((__Reply__check_in_t *)rbuf)->service.name;
}

/* The port a look-up of the name returns, or 0 when it is refused. */
static mach_port_name_t look_up(const char *name, int *code)
{
    unsigned char rbuf[512];
    size_t rsize = 0;
    mach_port_name_t reply = mk_client_reply_port();

    send_lookup(reply, name);
    wake(boot_token);
    check_int(mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize), 0, "recv look-up reply");
    if ((((mach_msg_header_t *)rbuf)->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0) {
        *code = ((mig_reply_error_t *)rbuf)->RetCode;
        return MACH_PORT_NULL;
    }
    *code = 0;
    return ((__Reply__look_up_t *)rbuf)->service.name;
}

static int register_port(const char *name, mach_port_name_t port, pid_t pid)
{
    unsigned char rbuf[512];
    size_t rsize = 0;
    mach_port_name_t reply = mk_client_reply_port();

    send_register(reply, name, port, 0, pid);
    wake(boot_token);
    check_int(mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize), 0, "recv register reply");
    return ((mig_reply_error_t *)rbuf)->RetCode;
}

/* launchd keeps the right a register message carries: look-ups return the port
 * until the job that registered it exits, and then the right is released. */
static void test_registered_name_is_served(void)
{
    mach_port_name_t owned;
    int code = 0;

    start_launchd();
    check_int(endpoint_add_child(dom, 7, 200, true), 0, "add child");
    base_rights = mk_launchd_right_count();
    owned = mk_client_reply_port();
    check_int(mk_client_make_send(owned), KERN_SUCCESS, "client send right");
    check_int(register_port("reg.s", owned, 200), KERN_SUCCESS, "register accepted");
    for (int i = 0; i < 3; i++) {
        check_int(look_up("reg.s", &code), owned, "look-up returns the registered port");
        check_int(code, 0, "look-up of a registered name");
        mk_client_dealloc(owned);
    }
    check_int(mk_client_make_send(owned), KERN_SUCCESS, "second send right");
    check_int(register_port("reg.s", owned, 200), BOOTSTRAP_SERVICE_ACTIVE, "name is taken");
    check_int(look_up("reg.s", &code), owned, "a refused register changes nothing");
    endpoint_drop_child(dom, 200);
    check_int(look_up("reg.s", &code), 0, "name goes with its job");
    check_int(code, BOOTSTRAP_UNKNOWN_SERVICE, "look-up after the job");
    check_int(mk_launchd_right_count(), base_rights, "registered right released");
    stop_launchd();
}

/* A right that launchd could not send on is refused before anybody can look it up. */
static void test_immovable_right_is_refused(void)
{
    mach_port_name_t owned;
    int code = 0;

    start_launchd();
    check_int(endpoint_add_child(dom, 7, 200, true), 0, "add child");
    base_rights = mk_launchd_right_count();
    for (int i = 0; i < 20; i++) {
        owned = mk_client_port(MK_IMMOVABLE);
        check_int(mk_client_make_send(owned), KERN_SUCCESS, "client send right");
        check_int(register_port("reg.i", owned, 200), KERN_INVALID_RIGHT, "register refused");
        check_int(look_up("reg.i", &code), 0, "the name does not exist");
        check_int(code, BOOTSTRAP_UNKNOWN_SERVICE, "look-up of the refused name");
        mk_client_destroy_receive(owned);
    }
    check_int(mk_guards(), 0, "the kernel had no reason to end launchd");
    check_int(mk_launchd_right_count(), base_rights, "refused rights released");
    owned = mk_client_reply_port();
    check_int(mk_client_make_send(owned), KERN_SUCCESS, "client send right");
    check_int(register_port("reg.i", owned, 200), KERN_SUCCESS, "the name is free");
    stop_launchd();
}

/* A job registers a second name for its own service port. launchd's send right
 * for the service has to outlive the alias: it keeps the port's name, and xnu
 * panics when a service port returns to launchd under another one. */
static void test_alias_keeps_service_reachable(void)
{
    mach_port_name_t name;
    mach_port_name_t port;
    int code = 0;

    start_launchd();
    check_int(endpoint_add_service(dom, 7, "job", true, "svc.a", false, false), 0, "add service");
    /* Service ports are numbered from the bootstrap port, 0. */
    name = service_port_name(1);
    for (int round = 0; round < 3; round++) {
        check_int(endpoint_add_child(dom, 7, 200, true), 0, "add child");
        port = check_in_ok("svc.a", 200);
        check_int(mk_client_make_send(port), KERN_SUCCESS, "job send right");
        check_int(register_port("alias.a", port, 200), KERN_SUCCESS, "alias accepted");
        check_int(look_up("alias.a", &code), port, "alias names the service port");
        mk_client_destroy_receive(port);
        wake(endpoint_find(dom, "svc.a")->notify_port);
        drain_events();
        endpoint_drop_child(dom, 200);
        check_true(endpoint_find(dom, "alias.a") == NULL, "alias goes with the job");
        check_int(service_port_name(1), name, "service port returns under its name");
        check_true(look_up("svc.a", &code) != 0, "service still answers");
    }
    stop_launchd();
}

/* A reply that finds the client's queue full is dropped with the right it was
 * to be sent through, which the kernel hands back under a new name. */
static void test_full_reply_queue_releases_right(void)
{
    __Request__look_up_t req;
    mach_port_name_t reply;
    mach_port_name_t dest;

    start_launchd();
    check_int(endpoint_add_service(dom, 7, "job", true, "svc.q", false, false), 0, "add service");
    base_rights = mk_launchd_right_count();
    reply = mk_client_reply_port();
    for (int i = 0; i < 40; i++) {
        memset(&req, 0, sizeof(req));
        req.Head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND);
        dest = mk_client_send_right_for_launchd_name(service_port_name(0));
        req.Head.msgh_remote_port = dest;
        req.Head.msgh_local_port = reply;
        req.Head.msgh_id = 403;
        req.NDR = NDR_record;
        /* Refusals and answers that carry a right, by turns. */
        snprintf(req.name, sizeof(req.name), "%s", i % 2 == 0 ? "svc.q" : "svc.none");
        check_int(mk_client_send(dest, reply, &req, sizeof(req)), 0, "send look_up");
        wake(boot_token);
        check_int(mk_launchd_right_count(), base_rights, "rights after an unread reply");
    }
    stop_launchd();
}

/* A service whose ports cannot be watched would never start: it is refused,
 * and nothing it was given stays behind. */
static void test_unwatched_service_is_refused(void)
{
    bootstrap_port_t port = 0;
    bootstrap_port_t notify = 0;

    start_launchd();
    mk_fail_watches(1);
    check_int(pf.bootstrap_port_create(pf.ctx, "svc.w", 2, &port, &notify), ENOMEM,
              "service port without a watch");
    check_int(mk_launchd_right_count(), base_rights, "nothing left of the port");
    mk_fail_watches(1);
    check_int(pf.bootstrap_port_notify_create(pf.ctx, 2, &notify), ENOMEM,
              "notification port without a watch");
    check_int(mk_launchd_right_count(), base_rights, "nothing left of the notify port");
    check_int(endpoint_add_service(dom, 7, "job", true, "svc.w", false, false), 0,
              "the name is free afterwards");
    stop_launchd();
}

/* A returned service port that kqueue refuses is reported and watched again
 * on a later turn, so the message that waits in it still starts the job. */
static void test_returned_port_is_watched_again(void)
{
    struct endpoint_action acts[4];
    struct endpoint *ep;
    mach_port_name_t port;
    mach_port_name_t client;
    mach_msg_header_t ping;
    int code = 0;
    int before;

    start_launchd();
    check_int(endpoint_add_service(dom, 7, "job", true, "svc.v", false, false), 0, "add service");
    check_int(endpoint_add_child(dom, 7, 200, true), 0, "add child");
    ep = endpoint_find(dom, "svc.v");
    client = look_up("svc.v", &code);
    port = check_in_ok("svc.v", 200);
    mk_client_destroy_receive(port);
    before = logs;
    mk_fail_watches(3);
    wake(ep->notify_port);
    check_int(logs, before + 1, "the refusal is logged");
    drain_events();
    drain_events();
    endpoint_drop_child(dom, 200);
    memset(&ping, 0, sizeof(ping));
    ping.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
    check_int(mk_client_send(client, 0, &ping, sizeof(ping)), 0, "client message");
    drain_events();
    wake(ep->port);
    drain_events();
    check_int(take_actions(acts, 4), 1, "the message starts the job");
    stop_launchd();
}

/* An oversized message is logged through the bounded log and the
 * drain continues with the next queued message. */
static void test_oversized_message_does_not_starve_drain(void)
{
    mach_port_name_t reply;
    unsigned char rbuf[512];
    size_t rsize = 0;
    unsigned char *big;
    int before;

    start_launchd();
    check_int(endpoint_add_service(dom, 7, "job", true, "svc.f", false, false), 0, "add service");
    base_rights = mk_launchd_right_count();
    reply = mk_client_reply_port();
    big = malloc(OVERSIZED);
    check_true(big != NULL, "alloc big message");
    memset(big, 0, OVERSIZED);
    {
        mach_msg_header_t *h = (mach_msg_header_t *)big;

        h->msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
        h->msgh_remote_port = mk_client_send_right_for_launchd_name(mk_service_recv_name(0));
        h->msgh_local_port = reply;
        h->msgh_id = 403;
        h->msgh_size = OVERSIZED;
    }
    before = logs;
    check_int(mk_client_send(((mach_msg_header_t *)big)->msgh_remote_port, reply, big, OVERSIZED),
              0, "send oversized");
    reply = mk_client_reply_port();
    send_lookup(reply, "svc.f");
    wake(boot_token);
    check_int(mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize), 0, "recv look_up reply");
    check_true((((mach_msg_header_t *)rbuf)->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0,
               "queued look_up served");
    check_true(logs > before, "oversized message logged");
    check_true(log_max_line <= LOG_LINE_MAX, "log line bounded");
    free(big);
    stop_launchd();
}

/* A flood of oversized messages cannot flood the log. */
static void test_oversized_flood_is_rate_limited(void)
{
    mach_port_name_t reply;
    unsigned char *big;
    int i;

    start_launchd();
    reply = mk_client_reply_port();
    big = malloc(OVERSIZED);
    check_true(big != NULL, "alloc big message");
    memset(big, 0, OVERSIZED);
    {
        mach_msg_header_t *h = (mach_msg_header_t *)big;

        h->msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
        h->msgh_remote_port = mk_client_send_right_for_launchd_name(mk_service_recv_name(0));
        h->msgh_local_port = reply;
        h->msgh_id = 403;
        h->msgh_size = OVERSIZED;
    }
    for (i = 0; i < 150; i++) {
        check_int(
            mk_client_send(((mach_msg_header_t *)big)->msgh_remote_port, reply, big, OVERSIZED), 0,
            "send oversized flood");
    }
    free(big);
    for (i = 0; i < 8; i++) {
        wake(boot_token);
    }
    check_true(logs >= 1, "flood logged at least once");
    check_true(logs <= (int)LOG_BURST, "flood respects LOG_BURST");
    check_int(mk_launchd_right_count(), base_rights, "rights after flood");
    stop_launchd();
}

/* A stranger's check-in on a moved port is NOT_PRIVILEGED, not
 * SERVICE_ACTIVE. */
static void test_stranger_check_in_after_move(void)
{
    mach_port_name_t reply;
    unsigned char rbuf[512];
    size_t rsize = 0;

    start_launchd();
    check_int(endpoint_add_service(dom, 7, "job", true, "svc.b", false, false), 0, "add service");
    check_int(endpoint_add_child(dom, 7, 200, true), 0, "add child");
    reply = mk_client_reply_port();
    send_check_in(reply, "svc.b", 200);
    wake(boot_token);
    check_int(mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize), 0, "recv first check-in");
    check_true((((mach_msg_header_t *)rbuf)->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0,
               "owner check-in");

    reply = mk_client_reply_port();
    send_check_in(reply, "svc.b", 999);
    wake(boot_token);
    check_int(mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize), 0, "recv stranger reply");
    check_int(((mig_reply_error_t *)rbuf)->RetCode, BOOTSTRAP_NOT_PRIVILEGED,
              "stranger gets NOT_PRIVILEGED");
    stop_launchd();
}

/* A registered port that dies carries one extra reference in the
 * dead-name notice; handling it must leave no reference behind. */
static void test_dead_name_reference_is_released(void)
{
    mach_port_name_t reply;
    mach_port_name_t owned;
    unsigned char rbuf[512];
    size_t rsize = 0;
    struct endpoint *reg;

    start_launchd();
    check_int(endpoint_add_child(dom, 7, 200, true), 0, "add child");
    base_rights = mk_launchd_right_count();
    owned = mk_client_reply_port();
    check_int(mk_client_make_send(owned), KERN_SUCCESS, "client send right");
    reply = mk_client_reply_port();
    send_register(reply, "reg.d", owned, 0, 200);
    wake(boot_token);
    check_int(mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize), 0, "recv register reply");
    check_int(((mig_reply_error_t *)rbuf)->RetCode, KERN_SUCCESS, "register accepted");
    reg = endpoint_find(dom, "reg.d");
    check_true(reg != NULL, "registered endpoint exists");
    mk_client_destroy_receive(owned);
    wake(reg->notify_port);
    drain_events();
    check_true(endpoint_find(dom, "reg.d") == NULL, "a dead port loses its name");
    check_int(mk_launchd_right_count(), base_rights, "no leaked dead reference");
    stop_launchd();
}

/* A failed check-in reply must not mark the live child dead, which
 * would cause an extra START. */
/* A port dies and its job goes before launchd has read what the kernel said: nothing is kept. */
static void test_dead_port_of_a_job_that_went(void)
{
    mach_port_name_t reply;
    mach_port_name_t owned;
    unsigned char rbuf[512];
    size_t rsize = 0;

    start_launchd();
    check_int(endpoint_add_child(dom, 7, 200, true), 0, "add child");
    base_rights = mk_launchd_right_count();
    for (int i = 0; i < 100; i++) {
        owned = mk_client_reply_port();
        reply = mk_client_reply_port();
        check_int(mk_client_make_send(owned), KERN_SUCCESS, "client send right");
        check_int(endpoint_add_child(dom, 8, 201, true), 0, "add child");
        send_register(reply, "gone.a", owned, 0, 201);
        wake(boot_token);
        check_int(mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize), 0, "recv register reply");
        check_int(((mig_reply_error_t *)rbuf)->RetCode, KERN_SUCCESS, "register accepted");
        mk_client_destroy_receive(owned);
        endpoint_drop_child(dom, 201);
        endpoint_remove_owner(dom, 8);
        drain_events();
        mk_client_destroy_receive(reply);
        check_true(endpoint_find(dom, "gone.a") == NULL, "the name of a job that went");
    }
    check_int(mk_launchd_right_count(), base_rights, "no right of a dead port is kept");
    stop_launchd();
}

/* One port under two names: when it dies, both names go. The kernel keeps one request a name. */
static void test_dead_port_with_two_names(void)
{
    mach_port_name_t reply;
    mach_port_name_t owned;
    unsigned char rbuf[512];
    size_t rsize = 0;
    struct endpoint *first;
    struct endpoint *second;

    start_launchd();
    check_int(endpoint_add_child(dom, 7, 200, true), 0, "add child");
    base_rights = mk_launchd_right_count();
    owned = mk_client_reply_port();
    reply = mk_client_reply_port();
    check_int(mk_client_make_send(owned), KERN_SUCCESS, "client send right");
    send_register(reply, "two.a", owned, 0, 200);
    wake(boot_token);
    check_int(mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize), 0, "recv register reply");
    check_int(((mig_reply_error_t *)rbuf)->RetCode, KERN_SUCCESS, "the first name");
    check_int(mk_client_make_send(owned), KERN_SUCCESS, "client send right");
    send_register(reply, "two.b", owned, 0, 200);
    wake(boot_token);
    check_int(mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize), 0, "recv register reply");
    check_int(((mig_reply_error_t *)rbuf)->RetCode, KERN_SUCCESS, "the second name");
    first = endpoint_find(dom, "two.a");
    second = endpoint_find(dom, "two.b");
    check_true(first != NULL && second != NULL, "both names");
    if (first != NULL && second != NULL) {
        bootstrap_port_t notify[2] = {first->notify_port, second->notify_port};

        mk_client_destroy_receive(owned);
        wake(notify[0]);
        wake(notify[1]);
        drain_events();
    }
    check_true(endpoint_find(dom, "two.a") == NULL, "the first name of a dead port goes");
    check_true(endpoint_find(dom, "two.b") == NULL, "the second name of a dead port goes");
    check_int(mk_launchd_right_count(), base_rights, "no right of the dead port is kept");
    stop_launchd();
}

/*
 * One port under the names of two jobs, and the job whose name the kernel's request was
 * made for last goes first: the other name still goes when the port dies. Then the same
 * with a port that dies before the first job has gone.
 */
static void test_dead_port_after_a_name_went(void)
{
    for (int late = 0; late < 2; late++) {
        mach_port_name_t reply;
        mach_port_name_t owned;
        unsigned char rbuf[512];
        size_t rsize = 0;
        struct endpoint *first;

        start_launchd();
        check_int(endpoint_add_child(dom, 7, 200, true), 0, "add child");
        check_int(endpoint_add_child(dom, 8, 201, true), 0, "add child");
        base_rights = mk_launchd_right_count();
        owned = mk_client_reply_port();
        reply = mk_client_reply_port();
        check_int(mk_client_make_send(owned), KERN_SUCCESS, "client send right");
        send_register(reply, "two.a", owned, 0, 200);
        wake(boot_token);
        check_int(mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize), 0, "recv register reply");
        check_int(mk_client_make_send(owned), KERN_SUCCESS, "client send right");
        send_register(reply, "two.b", owned, 0, 201);
        wake(boot_token);
        check_int(mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize), 0, "recv register reply");
        check_int(((mig_reply_error_t *)rbuf)->RetCode, KERN_SUCCESS, "the second name");
        first = endpoint_find(dom, "two.a");
        check_true(first != NULL && endpoint_find(dom, "two.b") != NULL, "both names");
        if (first != NULL) {
            bootstrap_port_t notify = first->notify_port;

            if (late != 0) {
                mk_client_destroy_receive(owned); /* said to the second name's port */
            }
            endpoint_drop_child(dom, 201);
            endpoint_remove_owner(dom, 8);
            drain_events();
            check_true(endpoint_find(dom, "two.b") == NULL, "the name of a job that went");
            check_true(late != 0 || endpoint_find(dom, "two.a") != NULL, "the other one stays");
            if (late == 0) {
                mk_client_destroy_receive(owned);
            }
            wake(notify);
            drain_events();
        }
        check_true(endpoint_find(dom, "two.a") == NULL, "the name that was left goes too");
        check_int(mk_launchd_right_count(), base_rights, "no right of the dead port is kept");
        stop_launchd();
    }
}

static void test_failed_check_in_reply_keeps_child_alive(void)
{
    mach_port_name_t reply;
    struct endpoint_action acts[4];

    start_launchd();
    check_int(endpoint_add_service(dom, 7, "job", true, "svc.d", false, false), 0, "add service");
    check_int(endpoint_add_child(dom, 7, 200, true), 0, "add child");
    base_rights = mk_launchd_right_count();
    reply = mk_client_reply_port();
    send_check_in(reply, "svc.d", 200);
    mk_client_destroy_receive(reply);
    wake(boot_token);
    wake(endpoint_find(dom, "svc.d")->notify_port);
    drain_events();
    check_int(take_actions(acts, 4), 0, "no extra START after failed reply");
    check_int(mk_launchd_right_count(), base_rights, "rights reclaimed");
    stop_launchd();
}

/* The look_up happy path: the send right comes back and is handed back. */
static void test_lookup_happy_path(void)
{
    mach_port_name_t reply;
    unsigned char rbuf[512];
    size_t rsize = 0;

    start_launchd();
    check_int(endpoint_add_service(dom, 7, "job", true, "svc.l", false, false), 0, "add service");
    base_rights = mk_launchd_right_count();
    reply = mk_client_reply_port();
    send_lookup(reply, "svc.l");
    wake(boot_token);
    check_int(mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize), 0, "recv lookup reply");
    check_true((((mach_msg_header_t *)rbuf)->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0,
               "lookup reply complex");
    check_int(((__Reply__look_up_t *)rbuf)->service.disposition, MACH_MSG_TYPE_MOVE_SEND,
              "lookup returns a send right");
    mk_client_dealloc(((__Reply__look_up_t *)rbuf)->service.name);
    check_int(mk_launchd_right_count(), base_rights, "rights drained");
    stop_launchd();
}

/* Check-in, then the job pings its own port; no extra start is raised. */
static void test_check_in_then_job_message(void)
{
    mach_port_name_t reply;
    unsigned char rbuf[512];
    size_t rsize = 0;
    struct endpoint_action acts[4];

    start_launchd();
    check_int(endpoint_add_service(dom, 7, "job", true, "svc.e", false, false), 0, "add service");
    check_int(endpoint_add_child(dom, 7, 200, true), 0, "add child");
    reply = mk_client_reply_port();
    send_check_in(reply, "svc.e", 200);
    wake(boot_token);
    check_int(mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize), 0, "recv check-in");
    check_true((((mach_msg_header_t *)rbuf)->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0,
               "check-in ok");
    {
        __Reply__check_in_t *ci = (__Reply__check_in_t *)rbuf;
        mach_msg_header_t ping;

        memset(&ping, 0, sizeof(ping));
        ping.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
        check_int(mk_client_make_send(ci->service.name), KERN_SUCCESS, "job send right");
        check_int(mk_client_send(ci->service.name, 0, &ping, sizeof(ping)), 0,
                  "job pings its own port");
    }
    wake(endpoint_find(dom, "svc.e")->port);
    check_int(take_actions(acts, 4), 0, "no start for a checked-in service");
    stop_launchd();
}

/*
 * A reply right that is no send-once right gets no answer: it can name any port that the
 * client has a send right to, a kernel object too, and launchd would call that in its own name.
 */
static void test_reply_right_is_send_once(void)
{
    static const mach_msg_id_t ids[] = {9999, 401, 403, 404, 405, 406, 407, CONTROL_MESSAGE_ID};
    static const mach_msg_type_name_t rights[] = {MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND};
    static const enum mk_kind kinds[] = {MK_QUEUE, MK_KERNEL_OBJECT, MK_TIMER};
    union {
        mach_msg_header_t head;
        __Request__look_up_bundle_t largest;
    } req;
    mach_port_name_t dest;
    unsigned char rbuf[512];
    size_t rsize = 0;

    start_launchd();
    dest = mk_client_send_right_for_launchd_name(mk_service_recv_name(0));
    for (size_t k = 0; k < sizeof(kinds) / sizeof(kinds[0]); k++) {
        mach_port_name_t port = mk_client_port(kinds[k]);
        const int before = mk_launchd_right_count();

        check_int(mk_client_make_send(port), KERN_SUCCESS, "a send right to the reply port");
        for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
            for (size_t r = 0; r < sizeof(rights) / sizeof(rights[0]); r++) {
                memset(&req, 0, sizeof(req));
                req.head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, rights[r]);
                req.head.msgh_remote_port = dest;
                req.head.msgh_local_port = port;
                req.head.msgh_id = ids[i];
                req.head.msgh_size = (mach_msg_size_t)request_size(ids[i]);
                check_int(mk_client_send(dest, port, &req, request_size(ids[i])), 0, "send");
                wake(boot_token);
                check_int(mk_client_recv(port, rbuf, sizeof(rbuf), &rsize) != 0, 1,
                          "a send right gets no answer");
            }
        }
        check_int(mk_guards(), 0, "guards");
        check_int(mk_kernel_calls(), 0, "calls of kernel objects");
        check_int(mk_launchd_right_count(), before, "rights after refused replies");
        mk_client_destroy_receive(port);
    }
    stop_launchd();
}

/* A timer port gives a send-once right too, so the answer itself must not raise the guard. */
static void test_reply_to_timer_port(void)
{
    static const mach_msg_id_t ids[] = {9999, 401, 403, 404, 405, 406, 407};
    union {
        mach_msg_header_t head;
        __Request__look_up_bundle_t largest;
    } req;
    mach_port_name_t dest;
    mach_port_name_t port;
    int before;

    start_launchd();
    dest = mk_client_send_right_for_launchd_name(mk_service_recv_name(0));
    port = mk_client_port(MK_TIMER);
    before = mk_launchd_right_count();
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        memset(&req, 0, sizeof(req));
        req.head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
        req.head.msgh_remote_port = dest;
        req.head.msgh_local_port = port;
        req.head.msgh_id = ids[i];
        req.head.msgh_size = (mach_msg_size_t)request_size(ids[i]);
        check_int(mk_client_send(dest, port, &req, request_size(ids[i])), 0, "send");
        wake(boot_token);
    }
    check_int(mk_guards(), 0, "guards");
    mk_client_destroy_receive(port);
    check_int(mk_launchd_right_count(), before, "rights after answers to a timer port");
    stop_launchd();
}

/* A deterministic fuzzer sends real complex messages with random
 * ids, sizes, dispositions and descriptor counts through the bootstrap port.
 * Under ASan/UBSan it must not read outside the buffer, crash or leak a
 * right; every message is drained and the right count returns to baseline. */
static void test_fuzz_malformed_complex_messages(void)
{
    static const mach_msg_type_name_t dispos[] = {
        MACH_MSG_TYPE_COPY_SEND,      MACH_MSG_TYPE_MAKE_SEND,      MACH_MSG_TYPE_MOVE_SEND,
        MACH_MSG_TYPE_MAKE_SEND_ONCE, MACH_MSG_TYPE_MOVE_SEND_ONCE,
    };
    uint32_t seed = 0x12345678u;
    int base;
    int i;

    start_launchd();
    base = mk_launchd_right_count();
    {
        mach_port_name_t reply = mk_client_reply_port();
        mach_port_name_t svc = mk_client_send_right_for_launchd_name(mk_service_recv_name(0));
        unsigned char rbuf[512];
        size_t rsize;

        for (i = 0; i < 5000; i++) {
            _Alignas(8) unsigned char buf[512];
            mach_msg_header_t *h = (mach_msg_header_t *)buf;
            size_t size;

            seed = seed * 1664525u + 1013904223u;
            size = 40 + (seed % (sizeof(buf) - 40));
            size = (size + 3) & ~(size_t)3;
            memset(buf, 0, size);
            seed = seed * 1664525u + 1013904223u;
            h->msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
            if (seed & 1) {
                h->msgh_bits |= MACH_MSGH_BITS_COMPLEX;
            }
            h->msgh_remote_port = svc;
            h->msgh_local_port = reply;
            seed = seed * 1664525u + 1013904223u;
            h->msgh_id = (mach_msg_id_t)(seed % 420);
            h->msgh_size = (mach_msg_size_t)size;
            if (h->msgh_bits & MACH_MSGH_BITS_COMPLEX) {
                mach_msg_body_t *body = (mach_msg_body_t *)(h + 1);
                unsigned count;
                unsigned d;

                seed = seed * 1664525u + 1013904223u;
                count = seed % 4;
                body->msgh_descriptor_count = count;
                for (d = 0; d < count && 40 + (d + 1) * 12 <= size; d++) {
                    mach_msg_port_descriptor_t *pd = (mach_msg_port_descriptor_t *)(body + 1) + d;

                    seed = seed * 1664525u + 1013904223u;
                    pd->name = (seed & 1) ? reply : svc;
                    pd->disposition = dispos[(seed >> 1) % 5];
                    pd->type = MACH_MSG_PORT_DESCRIPTOR;
                }
            }
            (void)mk_client_send(h->msgh_remote_port, reply, buf, size);
            wake(boot_token);
            drain_events();
            while (mk_client_recv(reply, rbuf, sizeof(rbuf), &rsize) == 0) {
            }
        }
        mk_client_destroy_receive(reply);
    }
    check_int(mk_launchd_right_count(), base, "rights after complex fuzz");
    stop_launchd();
}

static void test_clock_changes(void)
{
    bootstrap_port_t token;
    int rights;

    start_launchd();
    mk_fail_watches(1);
    check_true(!mach_clock_changed(NULL), "no watch, no report");
    check_int(mk_launchd_right_count(), base_rights, "and no port kept");
    mk_fail_clock_request();
    check_true(!mach_clock_changed(NULL), "no answer from the kernel, no report");
    check_true(mach_clock_changed(NULL), "asked again, and the first look is one");
    token = mk_last_watch();
    rights = mk_launchd_right_count();
    check_true(!mach_clock_changed(NULL), "one report");
    for (int i = 0; i < 1000; i++) {
        check_int(mk_set_clock(), 1, "asked exactly once");
        wake(token);
        check_true(mach_clock_changed(NULL), "a change is reported");
        check_true(!mach_clock_changed(NULL), "once");
        /* Asked again before the report: this one is not lost either. */
        check_int(mk_set_clock(), 1, "asked before it was reported");
        wake(token);
        check_true(mach_clock_changed(NULL), "the next one too");
    }
    check_int(mk_launchd_right_count(), rights, "no right per change");
    stop_launchd();
}

static void test_descriptor_ports(void)
{
    bootstrap_port_t ports[64];
    bootstrap_port_t none = 0;

    start_launchd();
    check_int(mach_descriptor_port(NULL, -1, &none), EBADF, "no descriptor, no port");
    for (int round = 0; round < 10; round++) {
        for (int i = 0; i < 64; i++) {
            check_int(mach_descriptor_port(NULL, i, &ports[i]), 0, "a port for a descriptor");
        }
        for (int i = 0; i < 64; i++) {
            mach_port_release_send(NULL, ports[i]);
        }
        check_int(mk_launchd_right_count(), base_rights, "all given back");
    }
    stop_launchd();
}

/* ---- activate_socket (409) ---- */

static int activate_error;
static size_t activate_count;
static int activate_calls;

static int test_activate_socket(void *ctx, const struct endpoint_request *req,
                                bootstrap_port_t ports[ENDPOINT_SOCKETS_MAX], size_t *count)
{
    (void)ctx;
    seen = *req;
    snprintf(seen_name, sizeof(seen_name), "%s", req->name);
    activate_calls++;
    *count = 0;
    if (activate_error != 0) {
        return activate_error;
    }
    for (size_t i = 0; i < activate_count; i++) {
        check_int(mach_descriptor_port(NULL, (int)i, &ports[i]), 0, "port of a socket");
    }
    *count = activate_count;
    return 0;
}

static void start_with_sockets(void)
{
    static const struct endpoint_clients clients = {.activate_socket = test_activate_socket};

    start_launchd();
    endpoint_set_clients(dom, &clients);
    base_rights = mk_launchd_right_count();
    activate_error = 0;
    activate_count = 1;
    activate_calls = 0;
}

static void activate_request(__Request__activate_socket_t *req, mach_port_name_t reply)
{
    memset(req, 0, sizeof(*req));
    req->Head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
    req->Head.msgh_remote_port = mk_client_send_right_for_launchd_name(mk_service_recv_name(0));
    req->Head.msgh_local_port = reply;
    req->Head.msgh_id = 409;
    req->NDR = NDR_record;
    snprintf(req->name, sizeof(req->name), "Listeners");
}

/* The code of the answer, and how many rights came with it. */
static int send_activate(void *message, size_t size, mach_port_name_t reply, size_t *rights)
{
    unsigned char bytes[2048];
    const __Reply__activate_socket_t *answer = (const void *)bytes;
    mach_msg_header_t *head = message;
    size_t length = 0;

    *rights = 0;
    check_int(mk_client_send(head->msgh_remote_port, reply, message, size), 0, "send activate");
    wake(boot_token);
    check_int(mk_client_recv(reply, bytes, sizeof(bytes), &length), 0, "recv activate reply");
    check_int(answer->Head.msgh_id, 509, "reply id");
    if ((answer->Head.msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0) {
        return ((const mig_reply_error_t *)(const void *)bytes)->RetCode;
    }
    /* What MIG makes for LP64 (Docs/spec/libxpc.md). */
    check_int((long long)sizeof(*answer), 808, "layout");
    check_int((long long)length, sizeof(*answer), "reply size");
    for (size_t i = 0; i < SOCKET_PORTS_MAX; i++) {
        bool given = answer->sockets[i].name != MACH_PORT_NULL;

        check_true(given == (i < answer->socketsCnt), "the rights come first");
        *rights += given;
    }
    return 0;
}

static void test_activate_reply(void)
{
    static const size_t counts[] = {1, 2, 63, 64};
    static const int errors[] = {BOOTSTRAP_NOT_PRIVILEGED, BOOTSTRAP_UNKNOWN_SERVICE,
                                 BOOTSTRAP_SERVICE_ACTIVE, BOOTSTRAP_NO_MEMORY};
    __Request__activate_socket_t req;
    mach_port_name_t reply;
    size_t rights;

    start_with_sockets();
    reply = mk_client_reply_port();
    mk_set_client_identity(502, 777);
    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); i++) {
        activate_count = counts[i];
        activate_request(&req, reply);
        check_int(send_activate(&req, sizeof(req), reply, &rights), 0, "activate_socket");
        check_int((long long)rights, (long long)counts[i], "every right arrives");
        check_int(mk_launchd_right_count(), base_rights, "launchd keeps none");
    }
    check_int(strcmp(seen_name, "Listeners"), 0, "name");
    check_token(502, 777);
    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
        activate_error = errors[i];
        activate_request(&req, reply);
        check_int(send_activate(&req, sizeof(req), reply, &rights), errors[i], "an error");
        check_int((long long)rights, 0, "no right with it");
    }
    activate_error = 0;

    /* A name without an end, an empty one, a wrong size, and rights that nobody asked for. */
    activate_calls = 0;
    activate_request(&req, reply);
    memset(req.name, 'a', sizeof(req.name));
    check_int(send_activate(&req, sizeof(req), reply, &rights), MIG_BAD_ARGUMENTS, "no end");
    activate_request(&req, reply);
    memset(req.name, 0, sizeof(req.name));
    check_true(send_activate(&req, sizeof(req), reply, &rights) != 0, "an empty name");
    activate_request(&req, reply);
    check_int(send_activate(&req, sizeof(req) - 4, reply, &rights), MIG_BAD_ARGUMENTS, "short");
    check_int(activate_calls, 0, "none of them was served");
    check_int(mk_launchd_right_count(), base_rights, "nor left a right");
    stop_launchd();
}

/* The caller is gone: the rights must not stay with launchd. */
static void test_activate_reply_failure(void)
{
    __Request__activate_socket_t req;

    start_with_sockets();
    activate_count = 64;
    for (int i = 0; i < 20; i++) {
        mach_port_name_t reply = mk_client_reply_port();

        activate_request(&req, reply);
        check_int(mk_client_send(req.Head.msgh_remote_port, reply, &req, sizeof(req)), 0, "send");
        mk_client_destroy_receive(reply);
        wake(boot_token);
        check_int(activate_calls, i + 1, "served");
        check_int(mk_launchd_right_count(), base_rights, "rights after a reply nobody gets");
    }
    stop_launchd();
}

int main(void)
{
    memset(&pf, 0, sizeof(pf));
    pf.ctx = NULL;
    pf.alloc = test_alloc;
    pf.realloc = test_realloc;
    pf.free = test_free;
    pf.log_write = test_log_write;
    pf.clock_monotonic_ms = test_clock;
    pf.bootstrap_port_create = mach_port_create;
    pf.bootstrap_port_notify_create = mach_port_notify_create;
    pf.domain_port_create = mach_domain_port_create;
    pf.bootstrap_port_arm_check_in = mach_port_arm_check_in;
    pf.bootstrap_port_arm_dead_name = mach_port_arm_dead_name;
    pf.bootstrap_port_copy_send = mach_port_copy_send;
    pf.bootstrap_port_release_send = mach_port_release_send;
    pf.bootstrap_port_release = mach_port_release;
    pf.bootstrap_port_notify_release = mach_port_notify_release;
    pf.bootstrap_port_has_messages = mach_port_has_messages;
    pf.bootstrap_port_send_count = mach_port_send_count;
    pf.bootstrap_port_service_name = mach_port_service_name;
    pf.next_bootstrap_event = mach_next_bootstrap_event;
    pf.bootstrap_attach = mach_set_domain;
    pf.bootstrap_set_log = mach_set_log;
    log_init(&test_log, &pf);

    dom = endpoint_domain_create(&pf);
    if (dom == NULL) {
        fprintf(stderr, "FAIL endpoint_domain_create\n");
        return 1;
    }
    mach_set_domain(NULL, dom);

    test_lookup_happy_path();
    test_check_in_then_job_message();
    test_control();
    test_domain_port();
    test_malformed_complex_bad_id();
    test_malformed_complex_bad_size();
    test_reply_send_failure_releases_rights();
    test_parent_reply_failure_releases_copy();
    test_look_up_bundle_reply();
    test_look_up_bundle_complex();
    test_look_up_bundle_reply_failure();
    test_activate_reply();
    test_old_handle_stays_dead();
    test_activate_reply_failure();
    test_registered_name_is_served();
    test_immovable_right_is_refused();
    test_alias_keeps_service_reachable();
    test_full_reply_queue_releases_right();
    test_unwatched_service_is_refused();
    test_returned_port_is_watched_again();
    test_oversized_message_does_not_starve_drain();
    test_oversized_flood_is_rate_limited();
    test_stranger_check_in_after_move();
    test_dead_name_reference_is_released();
    test_dead_port_of_a_job_that_went();
    test_dead_port_with_two_names();
    test_dead_port_after_a_name_went();
    test_failed_check_in_reply_keeps_child_alive();
    test_clock_changes();
    test_descriptor_ports();
    test_reply_right_is_send_once();
    test_reply_to_timer_port();
    test_fuzz_malformed_complex_messages();

    endpoint_domain_destroy(dom);

    printf("mach: %d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
