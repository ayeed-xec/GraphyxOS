/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Runs Libraries/libxpc between simulated tasks (mach.c) and checks what
 * Docs/spec/libxpc.md says about connections. Every case runs in a process of
 * its own with a time limit, so a hang or a crash fails that case only, and
 * ends by checking that no port name, queue or block is left.
 */

#include "internal.h"
#include "model.h"

#include <mach/notify.h>
#include <signal.h>
#include <stdio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CASE_SECONDS 60
#define CASES_AT_ONCE 4
#define MESSAGE_ID 0x58504331

static int failures;

static void check(bool ok, const char *what)
{
    if (!ok) {
        failures++;
        printf("  FAIL: %s\n", what);
    }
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
 * until the case ends, since a last event may still be on its way. */
struct box {
    struct box *next;
    int tasks[1024];
    pthread_mutex_t lock;
    pthread_cond_t changed;
    xpc_object_t events[1024];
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
    box->tasks[box->count] = task_current();
    box->events[box->count++] = xpc_retain(event);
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
    size_t length = 0;

    if (reply == NULL) {
        return;
    }
    (void)xpc_dictionary_get_data(event, "data", &length);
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
    int task = task_create(501, 1501, 20);
    xpc_connection_t client = client_start(service, task, events);
    xpc_object_t request = dict_with("n", 1);
    xpc_object_t reply;

    check(xpc_connection_get_euid(client) == (uid_t)-1 &&
              xpc_connection_get_egid(client) == (gid_t)-1 && xpc_connection_get_pid(client) == 0,
          "an unheard remote is nobody, not root and not the caller");
    check(xpc_connection_get_euid(NULL) == (uid_t)-1, "no connection is not root");
    reply = xpc_connection_send_message_with_reply_sync(client, request);
    check(xpc_dictionary_get_int64(reply, "pid") == 501 &&
              (uid_t)xpc_dictionary_get_int64(reply, "euid") == 1501 &&
              xpc_dictionary_get_int64(reply, "egid") == 20,
          "the service sees the client's kernel identity");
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
    unsigned char *buffer = calloc(1, sizeof(mach_msg_header_t) + length);
    mach_msg_header_t *header = (mach_msg_header_t *)(void *)buffer;

    header->msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, inbox_disposition) | bits;
    header->msgh_size = (mach_msg_size_t)(sizeof(*header) + length);
    header->msgh_remote_port = to;
    header->msgh_local_port = inbox;
    header->msgh_id = id;
    if (length != 0) {
        memcpy(header + 1, body, length);
    }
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
    {"hijack", test_hijack},
    {"exec", test_exec},
    {"malformed", test_malformed},
    {"corrupted", test_corrupted},
    {"endpoints_in_messages", test_endpoints_in_messages},
    {"suspend", test_suspend},
    {"unactivated", test_unactivated},
    {"stalled_client", test_stalled_client},
    {"load", test_load},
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
