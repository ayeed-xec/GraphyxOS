/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Runs Libraries/libxpc between simulated tasks (mach.c) and checks what
 * Docs/spec/libxpc.md says about connections. Every case runs in a process of
 * its own with a time limit, so a hang or a crash fails that case only, and
 * ends by checking that no port name, queue or block is left.
 */

#include "check.h"
#include "message.h"
#include "model.h"

#include <bootstrap_priv.h>
#include <errno.h>
#include <mach/notify.h>
#include <signal.h>
#include <stdio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vproc_priv.h>
#include <xpc/private.h>

void xpc_atfork_child(void);

#define CASE_SECONDS 60
#define CASES_AT_ONCE 4
#define MESSAGE_ID 0x58504331

static int failures;

void check(bool ok, const char *what)
{
    if (!ok) {
        failures++;
        printf("  FAIL: %s\n", what);
    }
}

bool well_in_child(void (*part)(void))
{
    int status = 0;
    pid_t child;

    fflush(stdout);
    child = fork();
    if (child == 0) {
        alarm(10);
        failures = 0;
        part();
        fflush(stdout);
        _exit(failures == 0 ? 0 : 1);
    }
    while (waitpid(child, &status, 0) < 0) {
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static double now(void)
{
    struct timespec time;

    clock_gettime(CLOCK_MONOTONIC, &time);
    return (double)time.tv_sec + (double)time.tv_nsec / 1e9;
}

static void nap(void)
{
    usleep(2000);
}

/* Events a handler has seen, retained, and the task each belongs to. Boxes stay
 * until the case ends, since a last event may still be on its way. A case that
 * looks at events makes fewer than a box holds; what does not fit is not kept. */
#define BOX_EVENTS 1024

struct box {
    struct box *next;
    int tasks[BOX_EVENTS];
    pthread_mutex_t lock;
    pthread_cond_t changed;
    xpc_object_t events[BOX_EVENTS];
    int count;
};

static struct box *boxes;
static pthread_mutex_t boxes_lock = PTHREAD_MUTEX_INITIALIZER;

static struct box *box_create(void)
{
    struct box *box = calloc(1, sizeof(*box));

    pthread_mutex_init(&box->lock, NULL);
    pthread_cond_init(&box->changed, NULL);
    pthread_mutex_lock(&boxes_lock);
    box->next = boxes;
    boxes = box;
    pthread_mutex_unlock(&boxes_lock);
    return box;
}

static void box_put(struct box *box, xpc_object_t event)
{
    pthread_mutex_lock(&box->lock);
    if (box->count < BOX_EVENTS) {
        box->tasks[box->count] = task_current();
        box->events[box->count++] = xpc_retain(event);
    }
    pthread_cond_broadcast(&box->changed);
    pthread_mutex_unlock(&box->lock);
}

static int box_count(struct box *box)
{
    int count;

    pthread_mutex_lock(&box->lock);
    count = box->count;
    pthread_mutex_unlock(&box->lock);
    return count;
}

/* The event at `index`, borrowed; NULL if it does not come within 5 s. */
static xpc_object_t box_wait(struct box *box, int index)
{
    struct timespec end;
    xpc_object_t event = NULL;

    clock_gettime(CLOCK_REALTIME, &end);
    end.tv_sec += 5;
    pthread_mutex_lock(&box->lock);
    while (box->count <= index) {
        if (pthread_cond_timedwait(&box->changed, &box->lock, &end) != 0) {
            break;
        }
    }
    if (box->count > index) {
        event = box->events[index];
    }
    pthread_mutex_unlock(&box->lock);
    return event;
}

/* Lets go of the events, each in its own task. */
static void box_empty(struct box *box)
{
    int task = task_current();

    pthread_mutex_lock(&box->lock);
    for (int i = 0; i < box->count; i++) {
        task_enter(box->tasks[i]);
        xpc_release(box->events[i]);
    }
    box->count = 0;
    pthread_mutex_unlock(&box->lock);
    task_enter(task);
}

static xpc_object_t dict_with(const char *key, int64_t value)
{
    xpc_object_t dict = xpc_dictionary_create(NULL, NULL, 0);

    xpc_dictionary_set_int64(dict, key, value);
    return dict;
}

struct service {
    int task;
    xpc_connection_t listener;
    xpc_object_t endpoint;
    struct box *peers;
    struct box *messages;
};

/* Answers a request with what the server knows about its sender. */
static void answer(xpc_object_t event)
{
    xpc_object_t reply = xpc_dictionary_create_reply(event);
    xpc_connection_t from = xpc_dictionary_get_remote_connection(event);
    audit_token_t token;
    size_t length = 0;

    if (reply == NULL) {
        return;
    }
    (void)xpc_dictionary_get_data(event, "data", &length);
    xpc_connection_get_audit_token(from, &token);
    xpc_dictionary_set_data(reply, "token", &token, sizeof(token));
    xpc_dictionary_set_int64(reply, "n", xpc_dictionary_get_int64(event, "n"));
    xpc_dictionary_set_int64(reply, "pid", xpc_connection_get_pid(from));
    xpc_dictionary_set_int64(reply, "euid", xpc_connection_get_euid(from));
    xpc_dictionary_set_int64(reply, "egid", xpc_connection_get_egid(from));
    xpc_dictionary_set_uint64(reply, "length", length);
    if (length != 0) {
        xpc_dictionary_set_data(reply, "data", xpc_dictionary_get_data(event, "data", NULL),
                                length);
    }
    xpc_connection_send_message(from, reply);
    xpc_release(reply);
}

/* A root service. Requests with "mute" set are recorded and not answered. */
static struct service *service_start(bool activate_peers)
{
    struct service *service = calloc(1, sizeof(*service));
    struct box *peers = box_create();
    struct box *messages = box_create();

    service->task = task_create(100, 0, 0);
    service->peers = peers;
    service->messages = messages;
    task_enter(service->task);
    service->listener = xpc_connection_create(NULL, NULL);
    xpc_connection_set_event_handler(service->listener, ^(xpc_object_t event) {
      /* Before it is activated: a peer's own events come on another queue, and
       * a case that has seen them counts on finding the peer here. */
      box_put(peers, event);
      if (xpc_get_type(event) == XPC_TYPE_CONNECTION) {
          xpc_connection_set_event_handler(event, ^(xpc_object_t message) {
            box_put(messages, message);
            if (xpc_get_type(message) == XPC_TYPE_DICTIONARY &&
                !xpc_dictionary_get_bool(message, "mute")) {
                answer(message);
            }
          });
          if (activate_peers) {
              xpc_connection_activate(event);
          }
      }
    });
    xpc_connection_activate(service->listener);
    service->endpoint = xpc_endpoint_create(service->listener);
    return service;
}

static mach_port_t endpoint_port(xpc_object_t endpoint)
{
    return ((struct _xpc_object_s *)endpoint)->u.endpoint.port;
}

/* The endpoint as another task gets it. */
static xpc_object_t endpoint_for(struct service *service, int task)
{
    struct _xpc_object_s *endpoint = xpc_object_alloc(&_xpc_type_endpoint);

    endpoint->u.endpoint.port =
        task_copy_send(service->task, endpoint_port(service->endpoint), task);
    return endpoint;
}

/* Enters `task`, which must be the caller's from then on. */
static xpc_connection_t client_start(struct service *service, int task, struct box *events)
{
    xpc_object_t endpoint = endpoint_for(service, task);
    xpc_connection_t client;

    task_enter(task);
    client = xpc_connection_create_from_endpoint(endpoint);
    xpc_release(endpoint);
    if (client != NULL) {
        xpc_connection_set_event_handler(client, ^(xpc_object_t event) {
          box_put(events, event);
        });
        xpc_connection_activate(client);
    }
    return client;
}

static void client_stop(xpc_connection_t client, int task)
{
    task_enter(task);
    xpc_connection_cancel(client);
    xpc_release(client);
}

static void service_stop(struct service *service)
{
    task_enter(service->task);
    xpc_connection_cancel(service->listener);
    xpc_release(service->listener);
    xpc_release(service->endpoint);
    free(service);
}

static bool eventually(bool (^condition)(void))
{
    double end = now() + 5;

    while (!condition()) {
        if (now() > end) {
            return false;
        }
        nap();
    }
    return true;
}

/* A round trip: the reply's "n", or -1. */
static int64_t ask(xpc_connection_t client, int64_t n)
{
    xpc_object_t request = dict_with("n", n);
    xpc_object_t reply = xpc_connection_send_message_with_reply_sync(client, request);
    int64_t answer_n = -1;

    if (reply != NULL && xpc_get_type(reply) == XPC_TYPE_DICTIONARY) {
        answer_n = xpc_dictionary_get_int64(reply, "n");
    }
    xpc_release(reply);
    xpc_release(request);
    return answer_n;
}

/* A mute request, answered only by the end of the connection. */
static bool ask_mute(xpc_connection_t client)
{
    xpc_object_t request = xpc_dictionary_create(NULL, NULL, 0);
    xpc_object_t reply;

    xpc_dictionary_set_bool(request, "mute", true);
    reply = xpc_connection_send_message_with_reply_sync(client, request);
    xpc_release(request);
    return reply == XPC_ERROR_CONNECTION_INVALID;
}

static void test_identity(void)
{
    struct service *service = service_start(true);
    struct box *events = box_create();
    const audit_token_t nobody = INVALID_AUDIT_TOKEN_VALUE;
    const audit_token_t *from_client;
    audit_token_t token;
    size_t length = 0;
    int task = task_create(501, 1501, 20);
    xpc_connection_t client = client_start(service, task, events);
    xpc_object_t request = dict_with("n", 1);
    xpc_object_t reply;

    check(xpc_connection_get_euid(client) == (uid_t)-1 &&
              xpc_connection_get_egid(client) == (gid_t)-1 && xpc_connection_get_pid(client) == 0,
          "an unheard remote is nobody, not root and not the caller");
    check(xpc_connection_get_euid(NULL) == (uid_t)-1, "no connection is not root");
    xpc_connection_get_audit_token(client, &token);
    check(memcmp(&token, &nobody, sizeof(token)) == 0, "an unheard remote has nobody's token");
    memset(&token, 0, sizeof(token));
    xpc_connection_get_audit_token(NULL, &token);
    check(memcmp(&token, &nobody, sizeof(token)) == 0, "nor has no connection the kernel's");
    reply = xpc_connection_send_message_with_reply_sync(client, request);
    check(xpc_dictionary_get_int64(reply, "pid") == 501 &&
              (uid_t)xpc_dictionary_get_int64(reply, "euid") == 1501 &&
              xpc_dictionary_get_int64(reply, "egid") == 20,
          "the service sees the client's kernel identity");
    from_client = xpc_dictionary_get_data(reply, "token", &length);
    check(length == sizeof(token) && from_client->val[1] == 1501 && from_client->val[5] == 501,
          "and its whole token");
    check(xpc_connection_get_pid(client) == 100 && xpc_connection_get_euid(client) == 0,
          "the client sees the service's");
    xpc_release(reply);
    xpc_release(request);
    client_stop(client, task);
    service_stop(service);
    check(eventually(^bool(void) {
            return blocks_live() == 0;
          }),
          "handlers are let go");
}

static void test_async_replies(void)
{
    struct service *service = service_start(true);
    struct box *events = box_create();
    struct box *replies = box_create();
    int task = task_create(501, 1501, 20);
    xpc_connection_t client = client_start(service, task, events);
    dispatch_queue_t queue = dispatch_queue_create("replies", NULL);
    bool in_order = true;

    for (int i = 0; i < 200; i++) {
        xpc_object_t request = dict_with("n", i);

        xpc_connection_send_message_with_reply(client, request, i % 2 == 0 ? queue : NULL,
                                               ^(xpc_object_t reply) {
                                                 box_put(replies, reply);
                                               });
        xpc_release(request);
    }
    check(box_wait(replies, 199) != NULL, "every reply handler runs");
    for (int i = 0; i < 200; i++) {
        xpc_object_t message = box_wait(service->messages, i);

        in_order = in_order && message != NULL && xpc_dictionary_get_int64(message, "n") == i;
    }
    check(in_order, "messages arrive in the order they were sent");
    nap();
    check(box_count(replies) == 200, "and runs once");
    client_stop(client, task);
    service_stop(service);
    dispatch_release(queue);
}

static void raw_send(mach_port_t to, mach_port_t inbox, uint32_t inbox_disposition, int id,
                     const void *body, size_t length, uint32_t bits)
{
    mach_msg_port_descriptor_t right = {0};
    mach_msg_body_t count = {0};
    unsigned char *buffer =
        calloc(1, sizeof(mach_msg_header_t) + sizeof(count) + length + sizeof(right));
    mach_msg_header_t *header = (mach_msg_header_t *)(void *)buffer;
    unsigned char *cursor = (unsigned char *)(header + 1);

    /* The body has descriptors of its own only when `bits` says so; the inbox
     * is the last, before a payload. */
    if (bits != 0) {
        memcpy(&count, body, sizeof(count));
        memcpy(cursor, body, length);
        cursor += length;
    }
    if (inbox != MACH_PORT_NULL) {
        bits |= MACH_MSGH_BITS_COMPLEX;
        count.msgh_descriptor_count++;
        memcpy(header + 1, &count, sizeof(count));
        if (cursor == (unsigned char *)(header + 1)) {
            cursor += sizeof(count);
        }
        right.name = inbox;
        right.disposition = inbox_disposition & 0xffu;
        right.type = MACH_MSG_PORT_DESCRIPTOR;
        memcpy(cursor, &right, sizeof(right));
        cursor += sizeof(right);
    }
    if (length != 0 && count.msgh_descriptor_count <= 1) {
        memcpy(cursor, body, length);
        cursor += length;
    }
    header->msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0) | bits;
    header->msgh_size = (mach_msg_size_t)(cursor - buffer);
    header->msgh_remote_port = to;
    header->msgh_id = id;
    (void)mach_msg(header, MACH_SEND_MSG, header->msgh_size, 0, 0, 0, 0);
    free(buffer);
}

static void test_large(void)
{
    struct service *service = service_start(true);
    struct box *events = box_create();
    int task = task_create(501, 1501, 20);
    xpc_connection_t client = client_start(service, task, events);
    static const size_t sizes[] = {1, 4000, 4096, 8100, 8192, 9000, 100000, 5000000};
    unsigned char *data = malloc(5000000);
    unsigned char junk[9000] = {0};
    mach_port_t port;

    for (size_t i = 0; i < 5000000; i++) {
        data[i] = (unsigned char)(i * 31 >> 3);
    }
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        xpc_object_t request = xpc_dictionary_create(NULL, NULL, 0);
        xpc_object_t reply;
        const void *bytes;
        size_t length = 0;

        xpc_dictionary_set_data(request, "data", data, sizes[i]);
        reply = xpc_connection_send_message_with_reply_sync(client, request);
        bytes = xpc_get_type(reply) == XPC_TYPE_DICTIONARY
                    ? xpc_dictionary_get_data(reply, "data", &length)
                    : NULL;
        check(length == sizes[i] && bytes != NULL && memcmp(bytes, data, length) == 0,
              "a message of any size makes the round trip");
        xpc_release(reply);
        xpc_release(request);
    }
    port = task_copy_send(service->task, endpoint_port(service->endpoint), task);
    raw_send(port, 0, 0, MESSAGE_ID, junk, sizeof(junk), 0);
    mach_port_deallocate(mach_task_self(), port);
    check(ask(client, 5) == 5, "a message over the receive buffer does not stop the listener");
    free(data);
    client_stop(client, task);
    service_stop(service);
}

/* Runs `end` once the service has a mute request from the client. */
static void waiting_client(struct service *service, void (^end)(void))
{
    struct box *events = box_create();
    int task = task_create(501, 1501, 20);
    int server = service->task;
    xpc_connection_t client = client_start(service, task, events);
    dispatch_queue_t queue = dispatch_queue_create("end", NULL);
    struct box *messages = service->messages;
    dispatch_block_t work = Block_copy(^{
      (void)box_wait(messages, 0);
      task_enter(server);
      end();
    });

    dispatch_async_f(queue, work, (dispatch_function_t)(uintptr_t)((void **)work)[2]);
    check(ask_mute(client), "a waiting caller is told the connection is invalid");
    check(box_wait(events, 0) == XPC_ERROR_CONNECTION_INVALID, "and so is the event handler");
    nap();
    check(box_count(events) == 1, "once");
    check(ask(client, 1) == -1, "later requests fail at once");
    client_stop(client, task);
    Block_release(work);
    dispatch_release(queue);
}

static void test_service_dies(void)
{
    struct service *service = service_start(true);
    int task = service->task;

    waiting_client(service, ^{
      task_kill(task);
    });
    service_stop(service);
}

static void test_service_cancels_peer(void)
{
    struct service *service = service_start(true);
    struct box *peers = service->peers;

    waiting_client(service, ^{
      xpc_connection_cancel(box_wait(peers, 0));
    });
    nap();
    check(box_count(peers) == 1, "a cancelled peer does not come back");
    service_stop(service);
}

static void test_service_cancels_listener(void)
{
    struct service *service = service_start(true);
    xpc_connection_t listener = service->listener;

    waiting_client(service, ^{
      xpc_connection_cancel(listener);
    });
    check(box_wait(service->peers, 1) == XPC_ERROR_CONNECTION_INVALID,
          "the listener's handler hears of it");
    service_stop(service);
}

static void test_dead_endpoint(void)
{
    struct service *service = service_start(true);
    struct box *events = box_create();
    int task = task_create(501, 1501, 20);
    xpc_connection_t client = client_start(service, task, events);

    task_kill(service->task);
    task_enter(task);
    check(ask(client, 1) == -1, "a request to a service that is gone fails");
    check(box_wait(events, 0) == XPC_ERROR_CONNECTION_INVALID, "the handler is told");
    client_stop(client, task);
    service_stop(service);
}

static void test_client_dies(void)
{
    struct service *service = service_start(true);
    int before = task_names(service->task);

    for (int i = 0; i < 20; i++) {
        struct box *events = box_create();
        int task = task_create(501 + (uint32_t)i, 1501, 20);
        xpc_connection_t client = client_start(service, task, events);
        xpc_object_t message = dict_with("n", i);

        xpc_connection_send_message(client, message);
        xpc_release(message);
        (void)box_wait(service->messages, 2 * i);
        task_kill(task);
        check(box_wait(service->messages, 2 * i + 1) == XPC_ERROR_CONNECTION_INVALID,
              "the peer hears that its client is gone");
        client_stop(client, task);
    }
    check(eventually(^bool(void) {
            return blocks_live() <= 3;
          }),
          "a peer's handler goes with it");
    box_empty(service->peers);
    box_empty(service->messages);
    int task = service->task;
    check(eventually(^bool(void) {
            return task_names(task) == before;
          }),
          "the listener keeps nothing of clients that are gone");
    service_stop(service);
}

static void test_requests_both_ways(void)
{
    struct service *service = service_start(true);
    int task = task_create(501, 1501, 20);
    xpc_object_t endpoint = endpoint_for(service, task);
    xpc_connection_t client;

    task_enter(task);
    client = xpc_connection_create_from_endpoint(endpoint);
    xpc_release(endpoint);
    xpc_connection_set_event_handler(client, ^(xpc_object_t event) {
      if (xpc_get_type(event) == XPC_TYPE_DICTIONARY) {
          xpc_object_t reply = xpc_dictionary_create_reply(event);

          xpc_dictionary_set_int64(reply, "n", xpc_dictionary_get_int64(event, "n") + 1000);
          xpc_connection_send_message(client, reply);
          xpc_release(reply);
      }
    });
    xpc_connection_activate(client);
    check(ask(client, 1) == 1, "the client asks the service");
    task_enter(service->task);
    check(ask(box_wait(service->peers, 0), 2) == 1002, "the service asks the client");
    task_enter(task);
    check(ask(client, 3) == 3, "and the client again");
    client_stop(client, task);
    service_stop(service);
}

static void test_forward(void)
{
    struct service *front = service_start(true);
    struct service *back = service_start(true);
    struct box *events = box_create();
    struct box *middle_events = box_create();
    int task = task_create(501, 1501, 20);
    xpc_connection_t client = client_start(front, task, events);
    xpc_connection_t onward = client_start(back, front->task, middle_events);
    xpc_object_t message = dict_with("n", 7);
    xpc_object_t received;

    task_enter(task);
    xpc_connection_send_message(client, message);
    received = box_wait(front->messages, 0);
    check(xpc_dictionary_create_reply(received) == NULL, "a plain message takes no reply");
    task_enter(front->task);
    xpc_connection_send_message(onward, received);
    check(box_wait(back->messages, 0) != NULL, "a received message can be sent on");
    nap();
    check(box_count(events) == 0, "and does not go back to its sender");
    xpc_release(message);
    client_stop(onward, front->task);
    client_stop(client, task);
    service_stop(front);
    service_stop(back);
}

/* A payload as the library writes it. */
static struct xpc_serialized wire(xpc_object_t message, uint64_t id, uint16_t flags)
{
    struct xpc_serialized serialized;

    if (!xpc_serialize(message, id, flags, &serialized)) {
        abort();
    }
    return serialized;
}

/* The kernel gives a receiver whole pages, so only the payload may be in them. */
static void test_payload_pages(void)
{
    size_t page = (size_t)getpagesize();

    for (size_t size = 1; size < 200000; size = size * 3 + 1) {
        xpc_object_t message = xpc_dictionary_create(NULL, NULL, 0);
        void *bytes = calloc(1, size);
        struct xpc_serialized out;
        bool clean = true;

        xpc_dictionary_set_data(message, "d", bytes, size);
        /* What malloc gives next was not empty. */
        for (int i = 0; i < 8; i++) {
            void *dirt = malloc(size * 2);

            memset(dirt, 0xa5, size * 2);
            free(dirt);
        }
        out = wire(message, 0, 0);
        if (out.length > 4096) {
            check((uintptr_t)out.data % page == 0, "a large payload begins its page");
            for (size_t at = out.length; at % page != 0; at++) {
                clean = clean && out.data[at] == 0;
            }
            check(clean, "nothing else is in its last page");
        }
        xpc_serialized_dispose(&out);
        free(bytes);
        xpc_release(message);
    }
}

static void test_hijack(void)
{
    struct service *service = service_start(true);
    struct box *events = box_create();
    int task = task_create(501, 0, 0);
    int thief = task_create(666, 1666, 20);
    xpc_connection_t client = client_start(service, task, events);
    xpc_object_t message = dict_with("n", 99);
    struct xpc_serialized plain = wire(message, 0, 0);
    struct xpc_serialized replies;
    mach_port_t inbox = MACH_PORT_NULL;
    mach_port_t port;
    int count;

    check(ask(client, 1) == 1, "the client is known");
    /* Whatever way it leaked, the thief has a right to the client's inbox. */
    for (mach_port_t name = 1; name < 64 && inbox == MACH_PORT_NULL; name++) {
        mach_port_t copy = task_copy_send(service->task, name, thief);

        if (MACH_PORT_VALID(copy) && name != endpoint_port(service->endpoint)) {
            inbox = copy;
        }
        else if (MACH_PORT_VALID(copy)) {
            task_enter(thief);
            mach_port_deallocate(mach_task_self(), copy);
        }
    }
    check(inbox != MACH_PORT_NULL, "the test found the inbox");
    port = task_copy_send(service->task, endpoint_port(service->endpoint), thief);
    count = box_count(service->messages);
    task_enter(thief);
    raw_send(port, inbox, MACH_MSG_TYPE_COPY_SEND, MESSAGE_ID, plain.data, plain.length, 0);
    raw_send(inbox, 0, 0, MESSAGE_ID, plain.data, plain.length, 0);
    for (uint64_t id = 1; id < 20; id++) {
        replies = wire(message, id, 2);
        raw_send(inbox, 0, 0, MESSAGE_ID, replies.data, replies.length, 0);
        xpc_serialized_dispose(&replies);
    }
    replies = wire(message, 0, 4);
    raw_send(inbox, 0, 0, MESSAGE_ID, replies.data, replies.length, 0);
    xpc_serialized_dispose(&replies);
    raw_send(inbox, 0, 0, MACH_NOTIFY_NO_SENDERS, "\0\0\0\0\0\0\0\0\1\0\0\0", 12, 0);
    task_enter(task);
    check(ask(client, 2) == 2, "the client still works");
    check(box_count(service->messages) == count + 1,
          "the service takes nothing from the thief as the client's");
    check(xpc_connection_get_pid(box_wait(service->peers, 0)) == 501, "the peer is still itself");
    check(box_count(events) == 0, "the client takes nothing from it");
    xpc_serialized_dispose(&plain);
    xpc_release(message);
    task_kill(thief);
    client_stop(client, task);
    service_stop(service);
}

static void test_exec(void)
{
    struct service *service = service_start(true);
    struct box *events = box_create();
    int task = task_create(501, 0, 0);
    xpc_connection_t client = client_start(service, task, events);
    xpc_object_t message = dict_with("n", 5);

    check(ask(client, 1) == 1, "the client is known");
    task_exec(task, 1501);
    xpc_connection_send_message(client, message);
    usleep(100000);
    check(box_count(service->messages) == 1, "another program in the same pid is another sender");
    xpc_release(message);
    client_stop(client, task);
    service_stop(service);
}

static void test_malformed(void)
{
    struct service *service = service_start(true);
    struct box *events = box_create();
    int task = task_create(501, 1501, 20);
    xpc_connection_t client = client_start(service, task, events);
    xpc_object_t message = dict_with("n", 5);
    struct xpc_serialized good = wire(message, 0, 0);
    struct xpc_serialized other;
    int names;
    mach_port_t port;
    mach_port_t inbox;
    unsigned char body[1024];

    check(ask(client, 1) == 1, "the client is known");
    port = task_copy_send(service->task, endpoint_port(service->endpoint), task);
    mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &inbox);
    names = task_names(service->task);
    for (size_t length = 0; length + 4 < good.length; length += 4) {
        raw_send(port, inbox, MACH_MSG_TYPE_MAKE_SEND, MESSAGE_ID, good.data, length, 0);
    }
    for (size_t i = 0; i < 6; i++) {
        /* The magic number and the version. */
        memcpy(body, good.data, good.length);
        body[i] ^= 0x55;
        raw_send(port, inbox, MACH_MSG_TYPE_MAKE_SEND, MESSAGE_ID, body, good.length, 0);
    }
    raw_send(port, inbox, MACH_MSG_TYPE_MAKE_SEND, 7, good.data, good.length, 0);
    raw_send(port, 0, 0, MESSAGE_ID, good.data, good.length, 0);
    raw_send(port, inbox, MACH_MSG_TYPE_MAKE_SEND_ONCE, MESSAGE_ID, good.data, good.length, 0);
    raw_send(port, inbox, MACH_MSG_TYPE_MAKE_SEND, MACH_NOTIFY_DEAD_NAME,
             "\0\0\0\0\0\0\0\0\1\0\0\0", 12, 0);
    {
        xpc_object_t text = xpc_string_create("not a dictionary");

        other = wire(text, 0, 0);
        raw_send(port, inbox, MACH_MSG_TYPE_MAKE_SEND, MESSAGE_ID, other.data, other.length, 0);
        xpc_serialized_dispose(&other);
        xpc_release(text);
        other = wire(XPC_ERROR_CONNECTION_INVALID, 0, 0);
        raw_send(port, inbox, MACH_MSG_TYPE_MAKE_SEND, MESSAGE_ID, other.data, other.length, 0);
        xpc_serialized_dispose(&other);
    }
    for (uint32_t count = 1; count < 40; count += 33) {
        /* Receive rights where send rights belong, and too many of them. */
        mach_msg_body_t descriptors = {1 + count};
        mach_msg_ool_descriptor_t ool = {0};
        size_t offset = sizeof(descriptors);

        ool.address = good.data;
        ool.size = (mach_msg_size_t)good.length;
        ool.type = MACH_MSG_OOL_DESCRIPTOR;
        memcpy(body, &descriptors, sizeof(descriptors));
        memcpy(body + offset, &ool, sizeof(ool));
        offset += sizeof(ool);
        for (uint32_t i = 0; i < count; i++) {
            mach_msg_port_descriptor_t right = {0};

            mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &right.name);
            right.disposition = MACH_MSG_TYPE_MOVE_RECEIVE;
            right.type = MACH_MSG_PORT_DESCRIPTOR;
            memcpy(body + offset, &right, sizeof(right));
            offset += sizeof(right);
        }
        raw_send(port, inbox, MACH_MSG_TYPE_MAKE_SEND, MESSAGE_ID, body, offset,
                 MACH_MSGH_BITS_COMPLEX);
    }
    check(ask(client, 2) == 2, "the listener survives malformed messages");
    check(box_count(service->peers) == 1 && box_count(service->messages) == 2,
          "and makes nothing of them");
    check(task_names(service->task) == names, "no right they carried is kept");
    mach_port_mod_refs(mach_task_self(), inbox, MACH_PORT_RIGHT_RECEIVE, -1);
    mach_port_deallocate(mach_task_self(), port);
    xpc_serialized_dispose(&good);
    xpc_release(message);
    client_stop(client, task);
    service_stop(service);
}

/* Every byte of a message with every kind of value, changed in turn. Some
 * results are messages still; none may do harm or leave anything behind. */
static void test_corrupted(void)
{
    static const unsigned char changes[] = {0x01, 0x04, 0x80, 0xff};
    struct service *service = service_start(true);
    struct box *events = box_create();
    int task = task_create(501, 1501, 20);
    xpc_connection_t client = client_start(service, task, events);
    xpc_object_t message = dict_with("n", 5);
    xpc_object_t inner = dict_with("inner", 1);
    xpc_object_t array = xpc_array_create(NULL, 0);
    struct xpc_serialized good;
    mach_port_t port = task_copy_send(service->task, endpoint_port(service->endpoint), task);

    xpc_dictionary_set_bool(message, "mute", true);
    xpc_dictionary_set_string(message, "string", "text");
    xpc_dictionary_set_data(message, "data", "bytes", 5);
    xpc_dictionary_set_double(message, "double", 1.5);
    xpc_array_append_value(array, inner);
    xpc_array_append_value(array, XPC_ERROR_CONNECTION_INVALID);
    xpc_dictionary_set_value(message, "array", array);
    good = wire(message, 0, 0);
    for (size_t i = 0; i < good.length; i++) {
        for (size_t c = 0; c < sizeof(changes); c++) {
            unsigned char *bad = malloc(good.length);
            mach_port_t inbox;

            memcpy(bad, good.data, good.length);
            bad[i] ^= changes[c];
            mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &inbox);
            raw_send(port, inbox, MACH_MSG_TYPE_MAKE_SEND, MESSAGE_ID, bad, good.length, 0);
            mach_port_mod_refs(mach_task_self(), inbox, MACH_PORT_RIGHT_RECEIVE, -1);
            free(bad);
        }
        if (i % 16 == 0) {
            check(ask(client, (int64_t)i) == (int64_t)i, "the listener goes on");
            box_empty(service->peers);
            box_empty(service->messages);
        }
    }
    check(ask(client, 2) == 2, "the listener survives corrupted messages");
    mach_port_deallocate(mach_task_self(), port);
    xpc_serialized_dispose(&good);
    xpc_release(array);
    xpc_release(inner);
    xpc_release(message);
    client_stop(client, task);
    service_stop(service);
}

static void test_endpoints_in_messages(void)
{
    struct service *service = service_start(true);
    struct service *target = service_start(true);
    struct box *events = box_create();
    struct box *more = box_create();
    int task = task_create(501, 1501, 20);
    xpc_connection_t client = client_start(service, task, events);
    xpc_object_t endpoint = endpoint_for(target, task);
    xpc_object_t message = xpc_dictionary_create(NULL, NULL, 0);
    xpc_object_t received;

    xpc_dictionary_set_value(message, "a", endpoint);
    xpc_dictionary_set_value(message, "b", endpoint);
    xpc_connection_send_message(client, message);
    received = box_wait(service->messages, 0);
    check(received != NULL, "one endpoint twice in a message arrives");
    task_enter(service->task);
    for (int i = 0; i < 2 && received != NULL; i++) {
        xpc_connection_t onward = xpc_connection_create_from_endpoint(
            xpc_dictionary_get_value(received, i == 0 ? "a" : "b"));

        xpc_connection_set_event_handler(onward, ^(xpc_object_t event) {
          box_put(more, event);
        });
        xpc_connection_activate(onward);
        check(ask(onward, i) == i, "and both copies connect");
        client_stop(onward, service->task);
    }
    task_enter(task);
    xpc_release(endpoint);
    xpc_release(message);
    client_stop(client, task);
    service_stop(service);
    service_stop(target);
}

static void test_suspend(void)
{
    struct service *service = service_start(true);
    struct box *events = box_create();
    int task = task_create(501, 1501, 20);
    xpc_connection_t client = client_start(service, task, events);
    xpc_connection_t peer;
    bool in_order = true;

    check(ask(client, 0) == 0, "the peer is active");
    peer = box_wait(service->peers, 0);
    task_enter(service->task);
    xpc_connection_suspend(peer);
    task_enter(task);
    for (int i = 1; i <= 50; i++) {
        xpc_object_t message = dict_with("n", i);

        xpc_connection_send_message(client, message);
        xpc_release(message);
    }
    usleep(100000);
    check(box_count(service->messages) == 1, "a suspended connection delivers nothing");
    task_enter(service->task);
    xpc_connection_resume(peer);
    for (int i = 1; i <= 50; i++) {
        xpc_object_t message = box_wait(service->messages, i);

        in_order = in_order && message != NULL && xpc_dictionary_get_int64(message, "n") == i;
    }
    check(in_order, "and all of it, in order, when resumed");
    client_stop(client, task);
    service_stop(service);
}

static void test_unactivated(void)
{
    struct service *service = service_start(false);
    struct box *events = box_create();
    struct box *late = box_create();
    int task = task_create(501, 1501, 20);
    xpc_connection_t client = client_start(service, task, events);
    xpc_object_t message = dict_with("n", 1);
    xpc_object_t endpoint;
    xpc_connection_t idle;

    /* A peer nobody activates, with a message waiting on it. */
    xpc_connection_send_message(client, message);
    check(box_wait(service->peers, 0) != NULL, "the listener hears of the peer");
    xpc_release(message);

    endpoint = endpoint_for(service, task);
    idle = xpc_connection_create_from_endpoint(endpoint);
    xpc_release(endpoint);
    check(ask(idle, 1) == -1, "waiting on a connection that reads nothing fails");
    xpc_connection_set_event_handler(idle, ^(xpc_object_t event) {
      box_put(late, event);
    });
    xpc_connection_cancel(idle);
    nap();
    check(box_count(late) == 0, "nothing is delivered before activation");
    xpc_connection_activate(idle);
    check(box_wait(late, 0) == XPC_ERROR_CONNECTION_INVALID, "a cancelled connection says so");
    xpc_release(idle);
    client_stop(client, task);
    service_stop(service);
}

static void test_stalled_client(void)
{
    struct service *service = service_start(true);
    int task = task_create(501, 1501, 20);
    xpc_object_t message = dict_with("n", 1);
    struct xpc_serialized plain = wire(message, 0, 0);
    mach_port_t port = task_copy_send(service->task, endpoint_port(service->endpoint), task);
    mach_port_t inbox;
    double start;

    task_enter(task);
    mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &inbox);
    raw_send(port, inbox, MACH_MSG_TYPE_MAKE_SEND, MESSAGE_ID, plain.data, plain.length, 0);
    (void)box_wait(service->messages, 0);
    task_enter(service->task);
    start = now();
    for (int i = 0; i < 20; i++) {
        xpc_connection_send_message(box_wait(service->peers, 0), message);
    }
    check(now() - start < 3, "a client that never reads holds the service up once, briefly");
    check(box_wait(service->messages, 1) == XPC_ERROR_CONNECTION_INVALID, "and is cut off");
    xpc_serialized_dispose(&plain);
    xpc_release(message);
    task_kill(task);
    service_stop(service);
}

struct load {
    struct service *service;
    int task;
    int wrong;
};

static void *load_thread(void *argument)
{
    struct load *load = argument;

    for (int round = 0; round < 6; round++) {
        struct box *events = box_create();
        struct box *replies = box_create();
        xpc_connection_t client = client_start(load->service, load->task, events);

        for (int i = 0; i < 20; i++) {
            xpc_object_t request = dict_with("n", i);

            load->wrong += ask(client, i) != i;
            xpc_connection_send_message_with_reply(client, request, NULL, ^(xpc_object_t reply) {
              box_put(replies, reply);
            });
            xpc_release(request);
        }
        /* Cancelled with requests under way: each is still answered. */
        client_stop(client, load->task);
        load->wrong += box_wait(replies, 19) == NULL;
        load->wrong += box_wait(events, 0) != XPC_ERROR_CONNECTION_INVALID;
    }
    return NULL;
}

static void test_load(void)
{
    struct service *service = service_start(true);
    struct load loads[4];
    pthread_t threads[4];

    for (int i = 0; i < 4; i++) {
        loads[i] = (struct load){service, task_create(501 + (uint32_t)i, 1501, 20), 0};
        pthread_create(&threads[i], NULL, load_thread, &loads[i]);
    }
    for (int i = 0; i < 4; i++) {
        pthread_join(threads[i], NULL);
        check(loads[i].wrong == 0, "every request is answered under load");
    }
    service_stop(service);
}

/* A process serving `name`: `answer`s requests, records the rest. */
static struct service *named_start_in(int task, const char *name)
{
    struct service *service = calloc(1, sizeof(*service));
    struct box *peers = box_create();
    struct box *messages = box_create();

    service->task = task;
    service->peers = peers;
    service->messages = messages;
    task_enter(service->task);
    service->listener =
        xpc_connection_create_mach_service(name, NULL, XPC_CONNECTION_MACH_SERVICE_LISTENER);
    xpc_connection_set_event_handler(service->listener, ^(xpc_object_t event) {
      box_put(peers, event);
      if (xpc_get_type(event) == XPC_TYPE_CONNECTION) {
          xpc_connection_set_event_handler(event, ^(xpc_object_t message) {
            box_put(messages, message);
            if (xpc_get_type(message) == XPC_TYPE_DICTIONARY &&
                !xpc_dictionary_get_bool(message, "mute")) {
                answer(message);
            }
          });
          xpc_connection_activate(event);
      }
    });
    xpc_connection_activate(service->listener);
    return service;
}

static struct service *named_start(const char *name, uint32_t pid)
{
    return named_start_in(task_create(pid, 0, 0), name);
}

/* The process stops, and launchd has the port again with what is queued in it.
 * Its other rights go in named_die(). */
static void named_stop(struct service *service, const char *name)
{
    struct xpc_connection_state_view {
        pthread_mutex_t lock;
        mach_port_t port;
    } *state = (void *)((struct _xpc_object_s *)service->listener)->u.connection;
    mach_port_t port;

    pthread_mutex_lock(&state->lock);
    port = state->port;
    pthread_mutex_unlock(&state->lock);
    task_stop(service->task);
    launchd_reclaim(service->task, name, port);
}

static void named_finish(struct service *service)
{
    task_kill(service->task);
    task_enter(service->task);
    xpc_connection_cancel(service->listener);
    xpc_release(service->listener);
    free(service);
}

static void named_die(struct service *service, const char *name)
{
    named_stop(service, name);
    named_finish(service);
}

static xpc_connection_t named_client(const char *name, int task, uint64_t flags, struct box *events)
{
    xpc_connection_t client;

    task_enter(task);
    client = xpc_connection_create_mach_service(name, NULL, flags);
    xpc_connection_set_event_handler(client, ^(xpc_object_t event) {
      box_put(events, event);
    });
    xpc_connection_activate(client);
    return client;
}

static void test_mach_service(void)
{
    struct box *events = box_create();
    struct box *unknown_events = box_create();
    struct box *second_events = box_create();
    int task = task_create(501, 1501, 20);
    struct service *service;
    xpc_connection_t client;
    xpc_connection_t unknown;
    xpc_connection_t second;

    launchd_start();
    launchd_add("org.example.echo", false);
    launchd_add("org.example.root", true);
    service = named_start("org.example.echo", 100);
    client = named_client("org.example.echo", task, 0, events);
    check(ask(client, 7) == 7, "a client reaches a service by its name");
    check(xpc_connection_get_pid(client) == 100, "and knows its process");
    check(strcmp(xpc_connection_get_name(client), "org.example.echo") == 0,
          "the connection has the service's name");

    unknown = named_client("org.example.none", task, 0, unknown_events);
    check(box_wait(unknown_events, 0) == XPC_ERROR_CONNECTION_INVALID,
          "a name launchd does not know is an invalid connection");
    client_stop(unknown, task);
    unknown = named_client("org.example.echo", task, XPC_CONNECTION_MACH_SERVICE_PRIVILEGED,
                           unknown_events);
    check(box_wait(unknown_events, 1) == XPC_ERROR_CONNECTION_INVALID,
          "a privileged look-up does not find a user's service");
    client_stop(unknown, task);
    unknown = named_client("org.example.root", task, XPC_CONNECTION_MACH_SERVICE_PRIVILEGED,
                           unknown_events);
    nap();
    check(box_count(unknown_events) == 2, "it finds a privileged one");
    client_stop(unknown, task);

    second =
        named_client("org.example.echo", task, XPC_CONNECTION_MACH_SERVICE_LISTENER, second_events);
    check(box_wait(second_events, 0) == XPC_ERROR_CONNECTION_INVALID,
          "a name being served cannot be taken over");
    client_stop(second, task);
    check(ask(client, 8) == 8, "the service still answers");
    client_stop(client, task);
    named_die(service, "org.example.echo");
    launchd_stop();
}

static void test_service_restarts(void)
{
    static const char name[] = "org.example.echo";
    struct box *events = box_create();
    struct box *replies = box_create();
    int task = task_create(501, 1501, 20);
    xpc_object_t mute = xpc_dictionary_create(NULL, NULL, 0);
    xpc_object_t request = dict_with("n", 3);
    struct service *service;
    struct box *messages;
    xpc_connection_t client;

    xpc_dictionary_set_bool(mute, "mute", true);
    launchd_start();
    launchd_add(name, false);
    service = named_start(name, 100);
    client = named_client(name, task, 0, events);
    check(ask(client, 1) == 1, "the first process answers");

    /* It ends with a request in hand and nothing in the port. */
    messages = service->messages;
    xpc_connection_send_message_with_reply(client, mute, NULL, ^(xpc_object_t reply) {
      box_put(replies, reply);
    });
    check(box_wait(messages, 1) != NULL, "it has the second request");
    named_die(service, name);
    task_enter(task);
    check(box_wait(replies, 0) == XPC_ERROR_CONNECTION_INTERRUPTED,
          "a request the ended process had is interrupted");
    check(box_wait(events, 0) == XPC_ERROR_CONNECTION_INTERRUPTED, "and so is the connection");

    /* Nobody serves the name now: the next request waits for who will. */
    xpc_connection_send_message_with_reply(client, request, NULL, ^(xpc_object_t reply) {
      box_put(replies, reply);
    });
    nap();
    check(box_count(replies) == 1, "a request waits for the next process");
    service = named_start(name, 101);
    task_enter(task);
    {
        xpc_object_t reply = box_wait(replies, 1);

        check(reply != NULL && xpc_get_type(reply) == XPC_TYPE_DICTIONARY &&
                  xpc_dictionary_get_int64(reply, "n") == 3,
              "which answers it");
    }
    check(xpc_connection_get_pid(client) == 101, "the connection knows the new process");

    /* It ends with one request in hand and another still in the port, so the
     * client's inbox never loses its last sender. */
    messages = service->messages;
    xpc_connection_send_message_with_reply(client, mute, NULL, ^(xpc_object_t reply) {
      box_put(replies, reply);
    });
    check(box_wait(messages, 1) != NULL, "the second process has a request");
    named_stop(service, name);
    xpc_connection_send_message_with_reply(client, request, NULL, ^(xpc_object_t reply) {
      box_put(replies, reply);
    });
    named_die(service, name);
    service = named_start(name, 102);
    task_enter(task);
    check(eventually(^bool(void) {
            return box_count(replies) == 4;
          }),
          "both requests end");
    {
        xpc_object_t third = box_wait(replies, 2);
        xpc_object_t fourth = box_wait(replies, 3);
        bool lost_first = third == XPC_ERROR_CONNECTION_INTERRUPTED;
        xpc_object_t answered = lost_first ? fourth : third;

        check(lost_first || fourth == XPC_ERROR_CONNECTION_INTERRUPTED,
              "the one the ended process had is interrupted");
        check(xpc_get_type(answered) == XPC_TYPE_DICTIONARY &&
                  xpc_dictionary_get_int64(answered, "n") == 3,
              "the one still in the port is answered");
    }
    check(box_wait(events, 1) == XPC_ERROR_CONNECTION_INTERRUPTED,
          "the connection was interrupted once more");
    check(ask(client, 9) == 9, "and goes on");
    nap();
    check(box_count(events) == 2, "one event for each process that ended");
    xpc_release(mute);
    xpc_release(request);
    client_stop(client, task);
    named_die(service, name);
    launchd_stop();
}

/* A service that cancels its side of a named connection. */
static void test_service_ends_session(void)
{
    static const char name[] = "org.example.echo";
    struct box *events = box_create();
    int task = task_create(501, 1501, 20);
    struct service *service;
    xpc_connection_t client;

    launchd_start();
    launchd_add(name, false);
    service = named_start(name, 100);
    client = named_client(name, task, 0, events);
    check(ask(client, 1) == 1, "the service answers");
    task_enter(service->task);
    xpc_connection_cancel(box_wait(service->peers, 0));
    task_enter(task);
    check(box_wait(events, 0) == XPC_ERROR_CONNECTION_INTERRUPTED,
          "the client's connection is interrupted, not invalid");
    check(ask(client, 2) == 2, "its next message starts another session");
    task_enter(service->task);
    check(box_wait(service->peers, 1) != NULL &&
              xpc_get_type(box_wait(service->peers, 1)) == XPC_TYPE_CONNECTION,
          "which the service sees as a new peer");
    client_stop(client, task);
    named_die(service, name);
    launchd_stop();
}

struct pipe_server {
    mach_port_t port;
    int task;
    /* Requests to answer; the one after that is dropped. */
    int answers;
};

/* The other end of a pipe, by hand: it answers on the request's reply right. */
static void *pipe_serve(void *argument)
{
    struct pipe_server *server = argument;
    unsigned char buffer[XPC_RECEIVE_BUFFER] __attribute__((aligned(8)));
    mach_msg_header_t *header = (mach_msg_header_t *)(void *)buffer;

    for (int i = 0; i <= server->answers; i++) {
        struct xpc_received received;
        struct xpc_serialized serialized;
        xpc_object_t request;
        unsigned char *reply;

        if (mach_msg(header, XPC_RECEIVE_OPTIONS, 0, sizeof(buffer), server->port, 5000,
                     MACH_PORT_NULL) != MACH_MSG_SUCCESS) {
            break;
        }
        check(MACH_MSGH_BITS_REMOTE(header->msgh_bits) == MACH_MSG_TYPE_PORT_SEND_ONCE,
              "a pipe asks with a send-once right");
        if (i == server->answers || !xpc_message_parse(header, buffer, &received)) {
            mach_msg_destroy(header);
            break;
        }
        request = xpc_deserialize(received.payload + sizeof(received.wire),
                                  received.wire.body_length, received.ports, received.port_count);
        (void)xpc_serialize(request, 0, XPC_MSG_FLAG_REPLY, &serialized);
        reply = xpc_message_build(header->msgh_remote_port, MACH_PORT_NULL, MACH_PORT_NULL,
                                  &serialized, 0);
        ((mach_msg_header_t *)(void *)reply)->msgh_bits =
            (((mach_msg_header_t *)(void *)reply)->msgh_bits & ~0x1fu) |
            MACH_MSG_TYPE_MOVE_SEND_ONCE;
        check(mach_msg((mach_msg_header_t *)(void *)reply, MACH_SEND_MSG,
                       ((mach_msg_header_t *)(void *)reply)->msgh_size, 0, MACH_PORT_NULL, 0,
                       MACH_PORT_NULL) == MACH_MSG_SUCCESS,
              "the answer goes out");
        header->msgh_remote_port = MACH_PORT_NULL;
        free(reply);
        xpc_serialized_dispose(&serialized);
        xpc_release(request);
        mach_msg_destroy(header);
    }
    return NULL;
}

static void test_pipe(void)
{
    static const char name[] = "org.example.pipe";
    int task = task_create(501, 1501, 20);
    struct pipe_server server = {.answers = 3};
    unsigned char *large = calloc(1, 100000);
    xpc_object_t request = dict_with("n", 5);
    xpc_object_t reply = NULL;
    size_t length = 0;
    pthread_t thread;
    xpc_pipe_t pipe;

    launchd_start();
    launchd_add(name, false);
    server.task = task_create(100, 0, 0);
    task_enter(server.task);
    check(bootstrap_check_in(bootstrap_port, name, &server.port) == KERN_SUCCESS, "checks in");
    task_thread_create(&thread, NULL, pipe_serve, &server);

    task_enter(task);
    check(xpc_pipe_create("org.example.none", 0) == NULL, "no pipe to an unknown name");
    check(xpc_pipe_create(name, XPC_PIPE_PRIVILEGED) == NULL, "nor to an unprivileged one");
    pipe = xpc_pipe_create(name, 0);
    check(pipe != NULL, "a pipe to a service");
    check(xpc_pipe_routine(pipe, NULL, &reply) == EINVAL, "a request must be a dictionary");
    check(xpc_pipe_routine(pipe, request, &reply) == 0 && xpc_equal(request, reply),
          "a request and its answer");
    xpc_release(reply);
    xpc_dictionary_set_data(request, "data", large, 100000);
    check(xpc_pipe_routine(pipe, request, &reply) == 0 &&
              xpc_dictionary_get_data(reply, "data", &length) != NULL && length == 100000,
          "a large one, both ways");
    xpc_release(reply);
    check(xpc_pipe_routine(pipe, request, &reply) == 0, "the pipe goes on");
    xpc_release(reply);
    check(xpc_pipe_routine(pipe, request, &reply) == EPIPE && reply == NULL,
          "a dropped request is EPIPE, not a wait without end");
    pthread_join(thread, NULL);

    /* The port goes away altogether. */
    task_enter(server.task);
    mach_port_mod_refs(mach_task_self(), server.port, MACH_PORT_RIGHT_RECEIVE, -1);
    task_enter(task);
    check(xpc_pipe_routine(pipe, request, &reply) == EPIPE, "a dead service is EPIPE");
    xpc_pipe_invalidate(pipe);
    check(xpc_pipe_routine(pipe, request, &reply) == EPIPE, "an invalidated pipe is EPIPE");
    xpc_release(pipe);
    xpc_release(request);
    free(large);
    launchd_stop();
}

/* A connection's listener is no pipe server: it drops the request. */
static void test_pipe_to_listener(void)
{
    static const char name[] = "org.example.echo";
    int task = task_create(501, 1501, 20);
    xpc_object_t request = dict_with("n", 5);
    xpc_object_t reply = NULL;
    struct service *service;
    xpc_pipe_t pipe;

    launchd_start();
    launchd_add(name, false);
    service = named_start(name, 100);
    task_enter(task);
    pipe = xpc_pipe_create(name, 0);
    check(xpc_pipe_routine(pipe, request, &reply) == EPIPE, "a listener does not answer a pipe");
    xpc_release(pipe);
    xpc_release(request);
    named_die(service, name);
    launchd_stop();
}

static void test_bootstrap(void)
{
    char longest[129];
    mach_port_t port = 1;
    int64_t value = 42;
    int64_t old = -1;
    mach_port_t saved_port = bootstrap_port;
    mach_port_t saved_inherited = inherited_bootstrap_port;
    extern void _libxpc_initializer(void);

    bootstrap_port = MACH_PORT_NULL;
    inherited_bootstrap_port = 0x1212;
    _libxpc_initializer();
    check(bootstrap_port == 0x1212, "bootstrap_port comes from TASK_BOOTSTRAP_PORT");
    bootstrap_port = saved_port;
    inherited_bootstrap_port = saved_inherited;

    launchd_start();
    launchd_add("org.example.echo", false);
    task_enter(task_create(501, 1501, 20));
    memset(longest, 'a', sizeof(longest));
    longest[128] = '\0';
    check(bootstrap_look_up(bootstrap_port, longest, &port) == BOOTSTRAP_BAD_COUNT &&
              port == MACH_PORT_NULL,
          "a name of 128 bytes is too long");
    longest[127] = '\0';
    check(bootstrap_look_up(bootstrap_port, longest, &port) == BOOTSTRAP_UNKNOWN_SERVICE,
          "one of 127 is not");
    check(bootstrap_look_up(bootstrap_port, "", &port) == BOOTSTRAP_BAD_COUNT, "an empty name");
    check(bootstrap_look_up(bootstrap_port, NULL, &port) == KERN_INVALID_ARGUMENT, "no name");
    check(bootstrap_look_up(bootstrap_port, "org.example.echo", &port) == KERN_SUCCESS &&
              MACH_PORT_VALID(port),
          "a service");
    check(bootstrap_register(bootstrap_port, (char *)(uintptr_t) "org.example.new", port) ==
              KERN_SUCCESS,
          "a port of one's own under a new name");
    mach_port_deallocate(mach_task_self(), port);
    check(bootstrap_look_up(bootstrap_port, "org.example.new", &port) == KERN_SUCCESS,
          "is found there");
    mach_port_deallocate(mach_task_self(), port);
    check(bootstrap_parent(MACH_PORT_NULL, &port) == KERN_INVALID_ARGUMENT, "no bootstrap port");
    check(bootstrap_parent(bootstrap_port, &port) == KERN_SUCCESS && port == bootstrap_port,
          "the parent");
    check(strcmp(bootstrap_strerror(BOOTSTRAP_UNKNOWN_SERVICE), "Unknown service name") == 0,
          "an error in words");
    check(vproc_swap_integer(NULL, VPROC_GSK_IDLE_TIMEOUT, &value, NULL) == NULL &&
              vproc_swap_integer(NULL, VPROC_GSK_IDLE_TIMEOUT, NULL, &old) == NULL && old == 42,
          "launchd keeps a value");
    port = bootstrap_port;
    check(_vprocmgr_detach_from_console(0) != NULL && bootstrap_port == port,
          "without a background session it stays in its own");
    launchd_add("Background", false);
    check(_vprocmgr_detach_from_console(0) == NULL && bootstrap_port != port &&
              inherited_bootstrap_port == bootstrap_port,
          "and with one its programs start there too");
    mach_port_deallocate(mach_task_self(), bootstrap_port);
    bootstrap_port = MACH_PORT_NULL;
    check(_vprocmgr_detach_from_console(0) == NULL, "without a session there is none to leave");
    bootstrap_port = port;
    launchd_stop();
}

/*
 * A child has its parent's memory and none of its ports. In it, the parent's
 * objects are dead weight: no call on them hangs, sends, or gives back a port
 * name, all of which may by now be the child's own.
 */
static void test_fork(void)
{
    static const char name[] = "org.example.echo";
    struct box *events = box_create();
    int task = task_create(501, 1501, 20);
    struct service *service;
    xpc_connection_t client;
    xpc_connection_t idle;
    xpc_pipe_t pipe;
    xpc_object_t endpoint;
    pid_t child;
    int status = 0;

    launchd_start();
    launchd_add(name, false);
    service = named_start(name, 100);
    endpoint = xpc_endpoint_create(service->listener);
    client = named_client(name, task, 0, events);
    idle = xpc_connection_create_mach_service(name, NULL, 0);
    pipe = xpc_pipe_create(name, 0);
    check(ask(client, 1) == 1, "the service answers the parent");
    model_quiesce(true);
    child = fork();
    if (child == 0) {
        xpc_object_t request = dict_with("n", 1);
        xpc_object_t reply = NULL;
        mach_port_t own[64];
        int fresh;

        alarm(10);
        model_quiesce(false);
        fresh = task_create(502, 1501, 20);
        failures = 0;
        xpc_atfork_child();
        task_enter(fresh);
        for (int i = 0; i < 64; i++) {
            (void)mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &own[i]);
        }
        check(ask(client, 1) == -1, "a child's request on an old connection fails");
        check(xpc_pipe_routine(pipe, request, &reply) == EPIPE, "and on an old pipe");
        check(xpc_connection_create_from_endpoint(endpoint) == NULL, "an old endpoint is no use");
        xpc_release(client);
        xpc_release(idle);
        xpc_release(pipe);
        xpc_release(endpoint);
        for (int i = 0; i < 64; i++) {
            check(task_queued(fresh, own[i]) == 0, "the child's own ports are untouched");
        }
        pipe = xpc_pipe_create(name, 0);
        check(pipe != NULL, "the child can make its own");
        fflush(stdout);
        _exit(failures == 0 ? 0 : 1);
    }
    model_quiesce(false);
    waitpid(child, &status, 0);
    check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "the child is well");
    check(ask(client, 2) == 2, "the parent goes on");
    xpc_release(pipe);
    xpc_release(idle);
    client_stop(client, task);
    task_enter(service->task);
    xpc_release(endpoint);
    named_die(service, name);
    launchd_stop();
}

static bool sandboxed_with(const char *entitlements)
{
    size_t length = strlen(entitlements);
    unsigned char *blob = calloc(1, length + 8);
    pid_t child;
    int status = 0;

    blob[0] = 0xfa;
    blob[1] = 0xde;
    blob[2] = 0x71;
    blob[3] = 0x71;
    blob[6] = (unsigned char)((length + 8) >> 8);
    blob[7] = (unsigned char)(length + 8);
    memcpy(blob + 8, entitlements, length);
    /* The library asks once per process. */
    child = fork();
    if (child == 0) {
        codesign_set(length != 0 ? blob : NULL, length + 8);
        _exit(_xpc_runtime_is_app_sandboxed() ? 1 : 0);
    }
    waitpid(child, &status, 0);
    free(blob);
    check(WIFEXITED(status), "the question is answered");
    return WIFEXITED(status) && WEXITSTATUS(status) == 1;
}

static void test_sandboxed(void)
{
    check(!sandboxed_with(""), "no entitlements");
    check(sandboxed_with("<?xml version=\"1.0\"?><plist version=\"1.0\"><dict>"
                         "<key>com.apple.security.app-sandbox</key><true/></dict></plist>"),
          "an app with the sandbox entitlement");
    check(!sandboxed_with("<plist><dict><key>com.apple.security.app-sandbox</key><false/>"
                          "</dict></plist>"),
          "one that says no");
    check(!sandboxed_with("<plist><array><true/></array></plist>"), "one that makes no sense");
}

/* A program with a service of its own in its bundle, and launchd. */
static void make_program(void)
{
    make_bundle("App.app/Contents/XPCServices/Echo.xpc", "org.example.echo", "");
    set_program("App.app");
    launchd_start();
}

static xpc_connection_t bundle_client(const char *name, int task, struct box *events)
{
    xpc_connection_t client;

    task_enter(task);
    client = xpc_connection_create(name, NULL);
    xpc_connection_set_event_handler(client, ^(xpc_object_t event) {
      box_put(events, event);
    });
    xpc_connection_activate(client);
    return client;
}

/* The instance launchd starts for the client's message. */
static struct service *instance_start(int client, const char *name, uint32_t pid)
{
    check(eventually(^bool(void) {
            return launchd_waiting(client, name) > 0;
          }),
          "a message waits for the service");
    return named_start_in(launchd_spawn(client, name, pid), name);
}

static void ask_later(xpc_connection_t client, int64_t n, bool mute, struct box *replies)
{
    xpc_object_t request = dict_with("n", n);

    xpc_dictionary_set_bool(request, "mute", mute);
    xpc_connection_send_message_with_reply(client, request, NULL, ^(xpc_object_t reply) {
      box_put(replies, reply);
    });
    xpc_release(request);
}

static bool answered(xpc_object_t reply, int64_t n)
{
    return reply != NULL && xpc_get_type(reply) == XPC_TYPE_DICTIONARY &&
           xpc_dictionary_get_int64(reply, "n") == n;
}

static void test_bundle_service(void)
{
    static const char name[] = "org.example.echo";
    struct box *events = box_create();
    struct box *replies = box_create();
    int first = task_create(501, 1501, 20);
    int second = task_create(502, 1501, 20);
    struct service *service;
    struct service *other;
    xpc_connection_t client;
    xpc_connection_t beside;
    xpc_connection_t again;
    char path[1024];

    make_program();
    client = bundle_client(name, first, events);
    snprintf(path, sizeof(path), "%s/App.app/Contents/XPCServices/Echo.xpc", tree());
    check(launchd_path(first, name) != NULL && strcmp(launchd_path(first, name), path) == 0,
          "launchd is told where the bundle is");
    check(strcmp(xpc_connection_get_name(client), name) == 0, "the connection has its name");
    ask_later(client, 1, false, replies);
    service = instance_start(first, name, 100);
    check(answered(box_wait(replies, 0), 1), "the service answers");
    task_enter(first);
    check(xpc_connection_get_pid(client) == 100, "the client knows its process");

    beside = bundle_client(name, second, events);
    ask_later(beside, 2, false, replies);
    nap();
    check(box_count(replies) == 1, "another client's message does not reach it");
    other = instance_start(second, name, 200);
    check(answered(box_wait(replies, 1), 2), "it has an instance of its own");
    task_enter(second);
    check(xpc_connection_get_pid(beside) == 200, "in a process of its own");

    again = bundle_client(name, first, events);
    check(ask(again, 3) == 3 && xpc_connection_get_pid(again) == 100,
          "a client's second connection goes to the same instance");
    check(box_count(events) == 0, "nothing went wrong");
    client_stop(again, first);
    client_stop(client, first);
    client_stop(beside, second);
    named_die(service, name);
    named_die(other, name);
    launchd_stop();
}

static void test_bundle_or_mach_service(void)
{
    static const char name[] = "org.example.echo";
    struct box *events = box_create();
    int task = task_create(501, 1501, 20);
    struct service *service;
    xpc_connection_t client;

    make_program();
    client = named_client(name, task, 0, events);
    check(box_wait(events, 0) == XPC_ERROR_CONNECTION_INVALID && launchd_look_ups() == 0,
          "a connection to a Mach service does not look at bundles");
    client_stop(client, task);
    launchd_add(name, false);
    launchd_add("org.example.system", false);
    service = named_start("org.example.system", 100);
    client = bundle_client("org.example.system", task, events);
    check(ask(client, 1) == 1 && launchd_look_ups() == 0,
          "a name no bundle has is a Mach service's");
    client_stop(client, task);
    client = bundle_client(name, task, events);
    check(launchd_look_ups() == 1 && launchd_path(task, name) != NULL,
          "a bundle's name is the bundle's, whatever the system has");
    client_stop(client, task);
    client = bundle_client("org.example.none", task, events);
    check(box_wait(events, 1) == XPC_ERROR_CONNECTION_INVALID, "nobody's name is invalid");
    client_stop(client, task);
    named_die(service, "org.example.system");
    launchd_stop();
}

/* xpcproxy refuses the bundle after the messages were sent. */
static void test_bundle_refused(void)
{
    static const char name[] = "org.example.echo";
    struct box *events = box_create();
    struct box *replies = box_create();
    int task = task_create(501, 1501, 20);
    xpc_object_t plain = dict_with("n", 9);
    xpc_connection_t client;
    xpc_connection_t idle;
    dispatch_queue_t queue = dispatch_queue_create("refuse", NULL);
    dispatch_block_t work = Block_copy(^{
      (void)eventually(^bool(void) {
        return launchd_waiting(task, name) == 4;
      });
      launchd_refuse(task, name);
    });

    make_program();
    client = bundle_client(name, task, events);
    idle = bundle_client(name, task, box_create());
    ask_later(client, 1, false, replies);
    ask_later(client, 2, false, replies);
    xpc_connection_send_message(client, plain);
    xpc_release(plain);
    dispatch_async_f(queue, work, (dispatch_function_t)(uintptr_t)((void **)work)[2]);
    {
        xpc_object_t request = dict_with("n", 3);
        xpc_object_t reply = xpc_connection_send_message_with_reply_sync(client, request);

        check(reply == XPC_ERROR_CONNECTION_INVALID, "a waiting caller hears that it is invalid");
        xpc_release(reply);
        xpc_release(request);
    }
    check(box_wait(replies, 0) == XPC_ERROR_CONNECTION_INVALID &&
              box_wait(replies, 1) == XPC_ERROR_CONNECTION_INVALID,
          "so do the handlers of requests");
    check(box_wait(events, 0) == XPC_ERROR_CONNECTION_INVALID, "and the connection's");
    usleep(100000);
    check(box_count(events) == 1 && box_count(replies) == 2, "each once, and nothing else");
    check(ask(client, 4) == -1, "later requests fail at once");
    check(ask(idle, 5) == -1, "also those of a connection that had sent nothing");
    client_stop(client, task);
    client_stop(idle, task);
    client = bundle_client(name, task, events);
    check(box_wait(events, 1) == XPC_ERROR_CONNECTION_INVALID, "a refusal is final");
    client_stop(client, task);
    launchd_client_ended(task);
    dispatch_release(queue);
    Block_release(work);
    launchd_stop();
}

static void test_bundle_restarts(void)
{
    static const char name[] = "org.example.echo";
    struct box *events = box_create();
    struct box *replies = box_create();
    int task = task_create(501, 1501, 20);
    struct service *service;
    struct box *messages;
    xpc_connection_t client;

    make_program();
    client = bundle_client(name, task, events);
    ask_later(client, 1, true, replies);
    service = instance_start(task, name, 100);
    messages = service->messages;
    check(box_wait(messages, 0) != NULL, "the service has the request");
    named_die(service, name);
    task_enter(task);
    check(box_wait(replies, 0) == XPC_ERROR_CONNECTION_INTERRUPTED &&
              box_wait(events, 0) == XPC_ERROR_CONNECTION_INTERRUPTED,
          "its end is an interruption");
    check(launchd_waiting(task, name) == 0, "which starts nothing");
    ask_later(client, 2, false, replies);
    service = instance_start(task, name, 101);
    check(answered(box_wait(replies, 1), 2), "the next message starts another");

    /* The bundle is replaced by one that is no good while it runs. */
    task_enter(task);
    ask_later(client, 3, true, replies);
    messages = service->messages;
    check(box_wait(messages, 1) != NULL, "it has a request");
    named_stop(service, name);
    task_enter(task);
    ask_later(client, 4, false, replies);
    launchd_refuse(task, name);
    named_finish(service);
    task_enter(task);
    check(box_wait(replies, 2) != NULL && box_wait(replies, 3) != NULL, "no request is forgotten");
    check(box_wait(events, 1) == XPC_ERROR_CONNECTION_INVALID, "and the connection ends");
    client_stop(client, task);
    launchd_client_ended(task);
    launchd_stop();
}

/* Reads one message as an instance would, and says nothing. */
static uint64_t take_message(mach_port_t port)
{
    unsigned char buffer[XPC_RECEIVE_BUFFER] __attribute__((aligned(8)));
    mach_msg_header_t *header = (mach_msg_header_t *)(void *)buffer;
    struct xpc_received received;
    uint64_t id = 0;

    if (mach_msg(header, XPC_RECEIVE_OPTIONS, 0, sizeof(buffer), port, 5000, MACH_PORT_NULL) ==
        MACH_MSG_SUCCESS) {
        if (xpc_message_parse(header, buffer, &received)) {
            id = received.wire.message_id;
        }
        mach_msg_destroy(header);
    }
    return id;
}

/* The first process ends with a request in hand before it says that it has a
 * session, and another request is in the port. */
static void test_silent_death(void)
{
    static const char name[] = "org.example.echo";
    struct box *events = box_create();
    struct box *replies = box_create();
    int task = task_create(501, 1501, 20);
    int silent = task_create(100, 0, 0);
    unsigned char buffer[XPC_RECEIVE_BUFFER] __attribute__((aligned(8)));
    mach_port_t port = MACH_PORT_NULL;
    struct service *service;
    xpc_connection_t client;

    launchd_start();
    launchd_add(name, false);
    client = named_client(name, task, 0, events);
    ask_later(client, 1, false, replies);
    ask_later(client, 2, false, replies);
    task_enter(silent);
    check(bootstrap_check_in(bootstrap_port, name, &port) == KERN_SUCCESS, "it checks in");
    check(mach_msg((mach_msg_header_t *)(void *)buffer, XPC_RECEIVE_OPTIONS, 0, sizeof(buffer),
                   port, 5000, MACH_PORT_NULL) == MACH_MSG_SUCCESS,
          "and takes a request");
    launchd_reclaim(silent, name, port);
    task_kill(silent);
    service = named_start(name, 101);
    task_enter(task);
    check(eventually(^bool(void) {
            return box_count(replies) == 2;
          }),
          "both requests end");
    {
        xpc_object_t one = box_wait(replies, 0);
        xpc_object_t two = box_wait(replies, 1);

        check((one == XPC_ERROR_CONNECTION_INTERRUPTED && answered(two, 2)) ||
                  (two == XPC_ERROR_CONNECTION_INTERRUPTED && answered(one, 2)),
              "the lost one is interrupted, the other answered");
    }
    check(box_wait(events, 0) == XPC_ERROR_CONNECTION_INTERRUPTED, "the connection hears of it");
    client_stop(client, task);
    named_die(service, name);
    launchd_stop();
}

struct senders {
    xpc_connection_t client;
    int task;
};

static void *send_many(void *argument)
{
    struct senders *senders = argument;

    task_enter(senders->task);
    for (int i = 0; i < 500; i++) {
        xpc_object_t message = dict_with("n", i);

        xpc_connection_send_message(senders->client, message);
        xpc_release(message);
    }
    return NULL;
}

/* A session names the first message it took by number, so the numbers in the
 * port must rise, whichever thread sends. */
static void test_send_order(void)
{
    static const char name[] = "org.example.echo";
    struct senders senders = {.task = task_create(501, 1501, 20)};
    int server = task_create(100, 0, 0);
    mach_port_limits_t limits = {.mpl_qlimit = MACH_PORT_QLIMIT_LARGE};
    mach_port_t port = MACH_PORT_NULL;
    pthread_t threads[4];
    uint64_t last = 0;
    int wrong = 0;

    launchd_start();
    launchd_add(name, false);
    senders.client = named_client(name, senders.task, 0, box_create());
    task_enter(server);
    check(bootstrap_check_in(bootstrap_port, name, &port) == KERN_SUCCESS, "it checks in");
    (void)mach_port_set_attributes(mach_task_self(), port, MACH_PORT_LIMITS_INFO,
                                   (mach_port_info_t)&limits, MACH_PORT_LIMITS_INFO_COUNT);
    for (int i = 0; i < 4; i++) {
        pthread_create(&threads[i], NULL, send_many, &senders);
    }
    for (int i = 0; i < 2000; i++) {
        uint64_t id = take_message(port);

        wrong += id <= last;
        last = id;
    }
    check(wrong == 0, "messages are in the port in the order of their numbers");
    for (int i = 0; i < 4; i++) {
        pthread_join(threads[i], NULL);
    }
    task_kill(server);
    client_stop(senders.client, senders.task);
    launchd_stop();
}

/* A message that never left must not count: the kernel says how many it has
 * seen, and the requests after that are taken to be on their way. */
static void test_unsent(void)
{
    static const char name[] = "org.example.echo";
    struct box *events = box_create();
    struct box *replies = box_create();
    int task = task_create(501, 1501, 20);
    struct service *service;
    struct box *messages;
    xpc_connection_t client;
    xpc_object_t message = dict_with("n", 1);
    bool failed = true;
    int unsent = 0;

    launchd_start();
    launchd_add(name, false);
    service = named_start(name, 100);
    messages = service->messages;
    client = named_client(name, task, 0, events);
    for (long nth = 1; failed; nth++) {
        fail_allocation(nth);
        xpc_connection_send_message(client, message);
        failed = allocation_failed();
        unsent += failed;
    }
    check(unsent != 0, "a message that there is no memory for is not sent");
    ask_later(client, 2, true, replies);
    check(box_wait(messages, 1) != NULL, "the next one is");
    named_die(service, name);
    task_enter(task);
    check(box_wait(replies, 0) == XPC_ERROR_CONNECTION_INTERRUPTED,
          "and is not taken for a later one when the service ends");

    failed = true;
    for (long nth = 1; failed; nth++) {
        xpc_object_t request = dict_with("n", 3);
        int before = box_count(replies);

        fail_allocation(nth);
        xpc_connection_send_message_with_reply(client, request, NULL, ^(xpc_object_t reply) {
          box_put(replies, reply);
        });
        failed = allocation_failed();
        check(!failed || box_wait(replies, before) == XPC_ERROR_CONNECTION_INVALID,
              "a request that there is no memory for is answered all the same");
        xpc_release(request);
    }
    xpc_release(message);
    client_stop(client, task);
    launchd_stop();
}

/* The session's first message finds no room: the client could never tell the
 * answers from those of an earlier process, so it must hear of an end. */
static void test_full_inbox(void)
{
    static const char name[] = "org.example.echo";
    int task = task_create(501, 1501, 20);
    struct service *service;
    xpc_object_t request = dict_with("n", 1);
    struct xpc_serialized plain = wire(request, 1, XPC_MSG_FLAG_REPLY_EXPECTED);
    mach_port_t inbox = MACH_PORT_NULL;
    mach_port_t port = MACH_PORT_NULL;
    mach_port_t previous = MACH_PORT_NULL;
    bool ended = false;

    launchd_start();
    launchd_add(name, false);
    service = named_start(name, 100);
    task_enter(task);
    check(bootstrap_look_up(bootstrap_port, name, &port) == KERN_SUCCESS, "the service is there");
    mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &inbox);
    mach_port_insert_right(mach_task_self(), inbox, inbox, MACH_MSG_TYPE_MAKE_SEND);
    for (int i = 0; i < 5; i++) {
        raw_send(inbox, 0, 0, 7, "full", 4, 0);
    }
    mach_port_deallocate(mach_task_self(), inbox);
    raw_send(port, inbox, MACH_MSG_TYPE_MAKE_SEND, MESSAGE_ID, plain.data, plain.length, 0);
    mach_port_request_notification(mach_task_self(), inbox, MACH_NOTIFY_NO_SENDERS, 2, inbox,
                                   MACH_MSG_TYPE_MAKE_SEND_ONCE, &previous);
    ended = eventually(^bool(void) {
      return task_queued(task, inbox) == 6;
    });
    check(ended, "the service keeps no right to an inbox it could not greet");
    check(box_count(service->messages) == 0, "and does nothing for it");
    xpc_serialized_dispose(&plain);
    xpc_release(request);
    mach_port_deallocate(mach_task_self(), port);
    mach_port_mod_refs(mach_task_self(), inbox, MACH_PORT_RIGHT_RECEIVE, -1);
    named_die(service, name);
    launchd_stop();
}

/* The end of a child that ran xpc_main(): its signal, and the line it wrote. */
static int main_ends(void (*part)(void), char line[1024])
{
    int ends[2];
    int status = 0;
    size_t length = 0;
    ssize_t got;
    pid_t child;

    if (pipe(ends) != 0) {
        abort();
    }
    fflush(stdout);
    child = fork();
    if (child == 0) {
        alarm(10);
        dup2(ends[1], STDERR_FILENO);
        part();
        _exit(3);
    }
    close(ends[1]);
    while ((got = read(ends[0], line + length, 1023 - length)) > 0) {
        length += (size_t)got;
    }
    line[length] = '\0';
    close(ends[0]);
    waitpid(child, &status, 0);
    return WIFSIGNALED(status) ? WTERMSIG(status) : -WEXITSTATUS(status);
}

static void no_handler_call(xpc_connection_t peer)
{
    (void)peer;
    _exit(4);
}

static void main_unnamed(void)
{
    unsetenv("XPC_SERVICE_NAME");
    xpc_main(no_handler_call);
}

static void main_refused(void)
{
    launchd_start();
    task_enter(task_create(100, 1501, 20));
    setenv("XPC_SERVICE_NAME", "org.example.none", 1);
    xpc_main(no_handler_call);
}

static void main_without_run_loop(void)
{
    set_program("Loop.xpc");
    launchd_start();
    launchd_add("org.example.loop", false);
    setenv("XPC_SERVICE_NAME", "org.example.loop", 1);
    xpc_main(no_handler_call);
}

static int main_client;
static int main_peers;
static int loop_runs;

static void echo_message(xpc_object_t message)
{
    if (xpc_get_type(message) == XPC_TYPE_DICTIONARY) {
        answer(message);
    }
}

static void accept_peer(xpc_connection_t peer)
{
    check(on_main_queue(), "the handler runs on the main queue");
    check(xpc_get_type(peer) == XPC_TYPE_CONNECTION, "it gets a connection");
    __atomic_add_fetch(&main_peers, 1, __ATOMIC_ACQ_REL);
    xpc_connection_set_event_handler(peer, ^(xpc_object_t message) {
      echo_message(message);
    });
    xpc_connection_resume(peer);
}

/* The client of the program under test; ends the process with the verdict. */
static void *main_clients(void *argument)
{
    const char *name = argument;
    struct box *events = box_create();
    xpc_connection_t one = bundle_client(name, main_client, events);
    xpc_connection_t two = bundle_client(name, main_client, events);

    check(ask(one, 1) == 1 && ask(two, 2) == 2 && ask(one, 3) == 3, "the service answers");
    check(__atomic_load_n(&main_peers, __ATOMIC_ACQUIRE) == 2,
          "the handler was called once for each connection");
    if (strcmp(name, "org.example.loop") == 0) {
        check(__atomic_load_n(&loop_runs, __ATOMIC_ACQUIRE) == 2, "a run loop goes on for ever");
    }
    fflush(stdout);
    _exit(failures == 0 ? 0 : 1);
}

/* A run loop that ends once: xpc_main() must start it again. */
static void run_loop(void)
{
    if (__atomic_add_fetch(&loop_runs, 1, __ATOMIC_ACQ_REL) == 1) {
        return;
    }
    main_queue_run();
    for (;;) {
        pause();
    }
}

static void main_serves(void)
{
    static char name[] = "org.example.echo";
    pthread_t thread;
    int runner;

    make_program();
    failures = 0;
    main_client = task_create(501, 1501, 20);
    task_enter(main_client);
    xpc_release(xpc_connection_create(name, NULL));
    runner = launchd_spawn(main_client, name, 100);
    pthread_create(&thread, NULL, main_clients, name);
    task_enter(runner);
    setenv("XPC_SERVICE_NAME", name, 1);
    xpc_main(accept_peer);
}

static void main_serves_on_run_loop(void)
{
    static char name[] = "org.example.loop";
    pthread_t thread;

    launchd_start();
    launchd_add(name, false);
    failures = 0;
    main_client = task_create(501, 1501, 20);
    task_enter(task_create(100, 1501, 20));
    set_program("Loop.xpc");
    core_foundation_set(run_loop);
    pthread_create(&thread, NULL, main_clients, name);
    setenv("XPC_SERVICE_NAME", name, 1);
    xpc_main(accept_peer);
}

static void main_ignores_peer(xpc_connection_t peer)
{
    (void)peer;
    __atomic_add_fetch(&main_peers, 1, __ATOMIC_ACQ_REL);
}

static void *main_waits(void *argument)
{
    struct box *replies = box_create();
    xpc_connection_t client = bundle_client(argument, main_client, box_create());

    ask_later(client, 1, false, replies);
    check(eventually(^bool(void) {
            return __atomic_load_n(&main_peers, __ATOMIC_ACQUIRE) == 1;
          }),
          "the handler sees the connection");
    usleep(50000);
    check(box_count(replies) == 0,
          "a connection that nobody resumes hears nothing and ends nothing");
    fflush(stdout);
    _exit(failures == 0 ? 0 : 1);
}

static void main_forgets_peer(void)
{
    static char name[] = "org.example.echo";
    pthread_t thread;

    launchd_start();
    launchd_add(name, false);
    failures = 0;
    main_client = task_create(501, 1501, 20);
    task_enter(task_create(100, 1501, 20));
    program_set("/usr/libexec/exampled");
    pthread_create(&thread, NULL, main_waits, name);
    setenv("XPC_SERVICE_NAME", name, 1);
    xpc_main(main_ignores_peer);
}

static void test_main(void)
{
    char line[1024];
    int end;

    make_bundle("Loop.xpc", "org.example.loop",
                "<key>XPCService</key><dict><key>RunLoopType</key><string>NSRunLoop</string>"
                "</dict>");
    check(main_ends(main_unnamed, line) == SIGABRT &&
              strcmp(line, "xpc_main: XPC_SERVICE_NAME is not set: launchd did not start this "
                           "program\n") == 0,
          "a program nobody named says so and aborts");
    check(main_ends(main_refused, line) == SIGABRT &&
              strcmp(line, "xpc_main: org.example.none: launchd refused the check-in: Unknown "
                           "service name\n") == 0,
          "so does one whose name launchd refuses");
    check(main_ends(main_without_run_loop, line) == SIGABRT &&
              strcmp(line, "xpc_main: org.example.loop: RunLoopType is NSRunLoop, but "
                           "CoreFoundation is not loaded\n") == 0,
          "and one that wants a run loop and has none");
    end = main_ends(main_serves, line);
    check(end == 0, "a service in a bundle runs on the main queue");
    if (end != 0) {
        printf("  %d: %s\n", end, line);
    }
    check(main_ends(main_serves_on_run_loop, line) == 0, "or in a run loop");
    check(main_ends(main_forgets_peer, line) == 0, "a peer waits until it is resumed");
}

static const struct {
    const char *name;
    void (*run)(void);
} cases[] = {
    {"identity", test_identity},
    {"async_replies", test_async_replies},
    {"large", test_large},
    {"service_dies", test_service_dies},
    {"service_cancels_peer", test_service_cancels_peer},
    {"service_cancels_listener", test_service_cancels_listener},
    {"dead_endpoint", test_dead_endpoint},
    {"client_dies", test_client_dies},
    {"requests_both_ways", test_requests_both_ways},
    {"forward", test_forward},
    {"payload_pages", test_payload_pages},
    {"hijack", test_hijack},
    {"exec", test_exec},
    {"malformed", test_malformed},
    {"corrupted", test_corrupted},
    {"endpoints_in_messages", test_endpoints_in_messages},
    {"suspend", test_suspend},
    {"unactivated", test_unactivated},
    {"stalled_client", test_stalled_client},
    {"load", test_load},
    {"mach_service", test_mach_service},
    {"service_restarts", test_service_restarts},
    {"service_ends_session", test_service_ends_session},
    {"pipe", test_pipe},
    {"pipe_to_listener", test_pipe_to_listener},
    {"bootstrap", test_bootstrap},
    {"fork", test_fork},
    {"sandboxed", test_sandboxed},
    {"bundle_service", test_bundle_service},
    {"bundle_or_mach_service", test_bundle_or_mach_service},
    {"bundle_refused", test_bundle_refused},
    {"bundle_restarts", test_bundle_restarts},
    {"silent_death", test_silent_death},
    {"send_order", test_send_order},
    {"unsent", test_unsent},
    {"full_inbox", test_full_inbox},
    {"main", test_main},
    {"scan", test_scan},
    {"scan_order", test_scan_order},
    {"scan_odd_files", test_scan_odd_files},
    {"scan_large", test_scan_large},
    {"scan_frameworks", test_scan_frameworks},
    {"scan_allocations", test_scan_allocations},
    {"scan_images_unnoted", test_scan_images_unnoted},
    {"scan_descriptors", test_scan_descriptors},
    {"scan_threads", test_scan_threads},
    {"scan_initializer", test_scan_initializer},
    {"scan_fork", test_scan_fork},
    {"scan_mutated", test_scan_mutated},
};

static int run_case(void (*run)(void))
{
    alarm(CASE_SECONDS);
    run();
    check(eventually(^bool(void) {
            for (struct box *box = boxes; box != NULL; box = box->next) {
                box_empty(box);
            }
            return dispatch_live() == 0 && blocks_live() == 0;
          }),
          "no queue, semaphore or block is left");
    check(eventually(^bool(void) {
            for (int task = 0; task < 64; task++) {
                if (task_names(task) != 0) {
                    return false;
                }
            }
            return true;
          }),
          "no port name is left in any task");
    fflush(stdout);
    return failures == 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
    enum { CASES = sizeof(cases) / sizeof(cases[0]) };
    pid_t children[CASES] = {0};
    size_t next = 0;
    int running = 0;
    int passed = 0;
    int failed = 0;

    while (next < CASES || running != 0) {
        pid_t child;
        int status = 0;

        if (next < CASES && running < CASES_AT_ONCE) {
            if (argc <= 2 || strcmp(argv[2], cases[next].name) == 0) {
                fflush(stdout);
                children[next] = fork();
                if (children[next] == 0) {
                    exit(run_case(cases[next].run));
                }
                running++;
            }
            next++;
            continue;
        }
        child = wait(&status);
        running--;
        if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
            passed++;
            continue;
        }
        failed++;
        for (size_t i = 0; i < CASES; i++) {
            if (children[i] == child) {
                printf("FAIL: %s%s\n", cases[i].name,
                       !WIFSIGNALED(status)          ? ""
                       : WTERMSIG(status) == SIGALRM ? " (hung)"
                                                     : " (crashed)");
            }
        }
    }
    printf("libxpc_behaviour%s: %d passed, %d failed\n", argc > 1 ? argv[1] : "", passed, failed);
    return failed == 0 && passed != 0 ? 0 : 1;
}
