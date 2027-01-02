/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * fseventsd: reads the kernel's file events and gives each client those of its directories
 * (Docs/spec/coreservices.md, "File events"). One thread reads the device; this one does all
 * the rest, and waits for messages only.
 */

#include "alloc.h"
#include "device.h"
#include "map.h"
#include "protocol.h"
#include "reader.h"
#include "saved.h"
#include "streams.h"

#include <errno.h>
#include <fcntl.h>
#include <servers/bootstrap.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/kauth.h>
#include <time.h>
#include <unistd.h>

#define TURN_BUFFERS 16     /* that are dealt with between two messages */
#define SAVE_AGAIN 10000000 /* microseconds after the disk refused a number */
#define WAIT_MAX 3600000000ULL
#define FLUSH_MAX 1000000 /* an event that the kernel cannot describe never comes */

/* A client's stream: the port that stands for it here, and the one where its events go. */
struct connection {
    struct map_node node; /* key: the name of control */
    struct stream *stream;
    mach_port_name_t control;
    mach_port_name_t events;
    /* A flush that waits until the events from before it are read from the kernel. */
    struct connection *next_flush, **link_flush; /* NULL: none waits */
    uint64_t flush_time;                         /* of the last of those events */
    uint64_t flush_by;
    struct client flush_client;
    mach_port_name_t flush_replies[FLUSH_WAITERS]; /* a ring */
    unsigned flush_next;
};

static struct {
    mach_port_name_t set, service, wake;
    _Atomic bool woken;
    struct map connections;
    struct streams streams;
    struct ids ids;
    uint64_t save_at;
    struct connection *flushes;
    /* Whose rights this thread has, when known is true; else it has the daemon's own. */
    struct client as;
    bool known;
    bool assumed; /* they are not the process's */
} D;

static void *take(void *context, size_t size)
{
    (void)context;
    return malloc(size);
}

static void *resize(void *context, void *memory, size_t size)
{
    (void)context;
    return realloc(memory, size);
}

static void give(void *context, void *memory)
{
    (void)context;
    free(memory);
}

static const struct alloc memory = {NULL, take, resize, give};

static uint64_t now_us(void)
{
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000;
}

static void fail(const char *what, int code)
{
    fprintf(stderr, "fseventsd: %s: %#x\n", what, (unsigned)code);
    exit(EXIT_FAILURE);
}

static void drop_send(mach_port_name_t name)
{
    if (name != MACH_PORT_NULL) {
        (void)mach_port_deallocate(mach_task_self(), name);
    }
}

/* ---- a client's rights ---- */

/*
 * For this thread only. The header discourages it because libraries do not know of it; nothing
 * but faccessat and mach_msg is called in between, and the kernel judges by the client's rights.
 */
static int set_identity(uid_t user, gid_t group)
{
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    return pthread_setugid_np(user, group);
#pragma clang diagnostic pop
}

static void be_root(void)
{
    if (D.assumed && set_identity(KAUTH_UID_NONE, KAUTH_GID_NONE) != 0) {
        fail("root's rights", errno); /* to go on as somebody else is no choice */
    }
    D.assumed = false;
    D.known = false;
}

static bool be(const struct client *client)
{
    uid_t user;
    gid_t group;

    if (D.known && D.as.uid == client->uid && D.as.gid == client->gid) {
        return true;
    }
    be_root();
    if (set_identity(client->uid, client->gid) != 0) {
        return false;
    }
    /* For a client with the rights of the daemon the kernel changes nothing, and then there is
     * nothing to give back (kern_settid). */
    D.assumed = pthread_getugid_np(&user, &group) == 0;
    D.known = true;
    D.as = *client;
    return true;
}

static enum sight look(void *context, const struct client *client, const char *directory, bool list)
{
    (void)context;
    if (!be(client)) {
        return SIGHT_NO;
    }
    if (faccessat(AT_FDCWD, directory, list ? R_OK | X_OK : X_OK, AT_EACCESS) == 0) {
        return SIGHT_YES;
    }
    return errno == ENOENT || errno == ENOTDIR ? SIGHT_GONE : SIGHT_NO;
}

/* ---- messages to clients ---- */

static bool send_now(mach_msg_header_t *head)
{
    const mach_msg_return_t result =
        mach_msg(head, MACH_SEND_MSG | MACH_SEND_TIMEOUT, head->msgh_size, 0, MACH_PORT_NULL, 0,
                 MACH_PORT_NULL);

    if (result == MACH_MSG_SUCCESS) {
        return true;
    }
    if (result == MACH_SEND_TIMED_OUT || result == MACH_SEND_INTERRUPTED) {
        /* The message came back, mostly with new rights and new memory in it. */
        if (MACH_MSGH_BITS_REMOTE(head->msgh_bits) != MACH_MSG_TYPE_COPY_SEND) {
            mach_msg_destroy(head);
        }
    }
    return false;
}

static bool send_batch(void *context, void *port, const void *bytes, size_t length)
{
    const struct connection *const connection = port;
    struct batch_message message = {
        .head = {.msgh_bits =
                     MACH_MSGH_BITS_SET(MACH_MSG_TYPE_COPY_SEND, 0, 0, MACH_MSGH_BITS_COMPLEX),
                 .msgh_size = sizeof(message),
                 .msgh_remote_port = connection->events,
                 .msgh_id = MESSAGE_BATCH},
        .body = {1},
        .batch = {.address = (void *)(uintptr_t)bytes,
                  .size = (mach_msg_size_t)length,
                  .copy = MACH_MSG_PHYSICAL_COPY,
                  .type = MACH_MSG_OOL_DESCRIPTOR},
    };

    (void)context;
    return send_now(&message.head);
}

static void send_number(mach_port_name_t reply, mach_msg_id_t what, uint64_t number)
{
    struct number_message message = {
        .head = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND_ONCE, 0),
                 .msgh_size = sizeof(message),
                 .msgh_remote_port = reply,
                 .msgh_id = what},
        .number = number,
    };

    if (reply != MACH_PORT_NULL) {
        (void)send_now(&message.head);
    }
}

static void send_flushed(void *context, void *port, uint64_t sequence)
{
    struct connection *const connection = port;

    (void)context;
    for (unsigned i = 0; i < FLUSH_WAITERS; i++) {
        send_number(connection->flush_replies[i], MESSAGE_FLUSHED, sequence);
        connection->flush_replies[i] = MACH_PORT_NULL;
    }
}

static uint64_t latest_event(void *context)
{
    (void)context;
    return reader_latest();
}

static const struct stream_ops operations = {
    .look = look, .latest = latest_event, .send = send_batch, .flushed = send_flushed};

/* ---- connections ---- */

static mach_port_name_t make_port(mach_port_context_t context)
{
    mach_port_options_t options = {.flags = MPO_CONTEXT_AS_GUARD | MPO_STRICT | MPO_QLIMIT,
                                   .mpl = {MACH_PORT_QLIMIT_BASIC}};
    mach_port_name_t port = MACH_PORT_NULL;

    if (mach_port_construct(mach_task_self(), &options, context, &port) != KERN_SUCCESS) {
        return MACH_PORT_NULL;
    }
    if (mach_port_insert_member(mach_task_self(), port, D.set) != KERN_SUCCESS) {
        (void)mach_port_destruct(mach_task_self(), port, 0, context);
        return MACH_PORT_NULL;
    }
    return port;
}

static struct connection *connection_of(mach_port_name_t control)
{
    return MAP_ENTRY(map_first(&D.connections, control), struct connection, node);
}

static void end_flush(struct connection *connection)
{
    if (connection->link_flush == NULL) {
        return;
    }
    *connection->link_flush = connection->next_flush;
    if (connection->next_flush != NULL) {
        connection->next_flush->link_flush = connection->link_flush;
    }
    connection->link_flush = NULL;
}

/*
 * The kernel keeps an event for some milliseconds before the reader gets it (EVENT_DELAY_IN_MS),
 * and a flush is to be for everything that happened before it.
 */
static void begin_flush(struct connection *connection, const struct client *client,
                        mach_port_name_t reply)
{
    end_flush(connection);
    if (reply != MACH_PORT_NULL) {
        drop_send(connection->flush_replies[connection->flush_next]);
        connection->flush_replies[connection->flush_next] = reply;
        connection->flush_next = (connection->flush_next + 1) % FLUSH_WAITERS;
    }
    connection->flush_client = *client;
    connection->flush_time = reader_latest();
    connection->flush_by = now_us() + FLUSH_MAX;
    connection->next_flush = D.flushes;
    connection->link_flush = &D.flushes;
    if (D.flushes != NULL) {
        D.flushes->link_flush = &connection->next_flush;
    }
    D.flushes = connection;
}

/* Hands those on whose events are there. Returns when to look again. */
static uint64_t run_flushes(bool all)
{
    const uint64_t now = D.flushes == NULL ? 0 : now_us();
    uint64_t next = UINT64_MAX;
    struct connection *after;

    for (struct connection *c = D.flushes; c != NULL; c = after) {
        after = c->next_flush;
        if (all || c->flush_time <= D.streams.read_time || c->flush_by <= now) {
            end_flush(c);
            stream_flush(&D.streams, c->stream, &c->flush_client);
        }
        else if (c->flush_by < next) {
            next = c->flush_by;
        }
    }
    return next;
}

static void connection_end(struct connection *connection)
{
    end_flush(connection);
    map_remove(&D.connections, &connection->node);
    stream_remove(&D.streams, connection->stream);
    drop_send(connection->events);
    for (unsigned i = 0; i < FLUSH_WAITERS; i++) {
        drop_send(connection->flush_replies[i]);
    }
    (void)mach_port_destruct(mach_task_self(), connection->control, 0,
                             (mach_port_context_t)connection);
    free(connection);
}

/* The daemon hears of it when the last right of the client's is gone. */
static bool ask_for_end(mach_port_name_t control)
{
    mach_port_t previous = MACH_PORT_NULL;

    return mach_port_request_notification(mach_task_self(), control, MACH_NOTIFY_NO_SENDERS, 1,
                                          control, MACH_MSG_TYPE_MAKE_SEND_ONCE,
                                          &previous) == KERN_SUCCESS;
}

/* On success the right in message->events is the connection's. */
static int connect_client(const struct client *client, const struct open_message *message,
                          struct connection **out, uint64_t *session)
{
    struct wire_request head;
    const char *paths;
    struct connection *connection;
    int error;

    if (!wire_read_request(message->request.address, message->request.size, &head, &paths)) {
        return EINVAL;
    }
    *session = head.session;
    connection = malloc(sizeof(*connection));
    if (connection == NULL) {
        return ENOMEM;
    }
    memset(connection, 0, sizeof(*connection));
    connection->events = message->events.name;
    connection->control = make_port((mach_port_context_t)connection);
    if (connection->control == MACH_PORT_NULL) {
        free(connection);
        return ENOMEM;
    }
    error = stream_add(&D.streams, client, &head, paths, connection, now_us(), &connection->stream);
    if (error != 0) {
        (void)mach_port_destruct(mach_task_self(), connection->control, 0,
                                 (mach_port_context_t)connection);
        free(connection);
        return error;
    }
    map_insert(&D.connections, &memory, &connection->node, connection->control);
    *out = connection;
    return 0;
}

static void drain(unsigned buffers);

static void handle_open(struct open_message *message, const struct client *client)
{
    struct connection *connection = NULL;
    struct opened_message reply = {
        .head = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND_ONCE, 0),
                 .msgh_size = sizeof(reply),
                 .msgh_remote_port = message->head.msgh_remote_port,
                 .msgh_id = MESSAGE_OPENED},
        .body = {1},
        .stream = {.disposition = MACH_MSG_TYPE_MAKE_SEND, .type = MACH_MSG_PORT_DESCRIPTOR},
    };

    /* What the reader has is older than the stream. */
    drain(READER_BUFFERS);
    reply.error = connect_client(client, message, &connection, &reply.session);
    reply.latest = D.ids.next - 1;
    reply.head.msgh_bits |= MACH_MSGH_BITS_COMPLEX;
    message->head.msgh_remote_port = MACH_PORT_NULL;
    if (reply.head.msgh_remote_port == MACH_PORT_NULL) {
        reply.head.msgh_remote_port = message->events.name;
        reply.head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0) | MACH_MSGH_BITS_COMPLEX;
    }
    if (connection != NULL) {
        message->events.name = MACH_PORT_NULL;
        reply.stream.name = connection->control;
    }
    /* A reply that is not taken drops its right, and then the connection ends like any other. */
    (void)send_now(&reply.head);
    if (connection != NULL && !ask_for_end(connection->control)) {
        connection_end(connection);
    }
}

/* ---- messages from clients ---- */

union inbox {
    mach_msg_header_t head;
    struct open_message open;
    struct number_message number;
    /* A message and its trailer; what is larger is refused by the kernel. */
    unsigned char bytes[256];
};

static bool is_open(const struct open_message *message)
{
    return message->head.msgh_size == sizeof(*message) &&
           (message->head.msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0 &&
           message->body.msgh_descriptor_count == 2 &&
           /* Only a send-once right: a send right may name an object of the kernel (ADR-418). */
           (message->head.msgh_remote_port == MACH_PORT_NULL ||
            MACH_MSGH_BITS_REMOTE(message->head.msgh_bits) == MACH_MSG_TYPE_MOVE_SEND_ONCE) &&
           message->events.type == MACH_MSG_PORT_DESCRIPTOR &&
           message->events.disposition == MACH_MSG_TYPE_MOVE_SEND &&
           MACH_PORT_VALID(message->events.name) &&
           message->request.type == MACH_MSG_OOL_DESCRIPTOR;
}

/* Only ANSWER never asks for a reply; whoever does gives a send-once right. */
static bool is_number(const struct number_message *message)
{
    const mach_port_name_t reply = message->head.msgh_remote_port;

    return message->head.msgh_size == sizeof(*message) &&
           (message->head.msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0 &&
           (reply == MACH_PORT_NULL ||
            (message->head.msgh_id != MESSAGE_ANSWER && reply != MACH_PORT_DEAD &&
             MACH_MSGH_BITS_REMOTE(message->head.msgh_bits) == MACH_MSG_TYPE_MOVE_SEND_ONCE));
}

static void handle(union inbox *in)
{
    const mach_msg_audit_trailer_t *const trailer =
        (const void *)(in->bytes + round_msg(in->head.msgh_size));
    const struct client client = {
        /* As audit_token_to_pid and its like take them. */
        .pid = (pid_t)trailer->msgh_audit.val[5],
        .uid = trailer->msgh_audit.val[1],
        .gid = trailer->msgh_audit.val[2],
    };
    struct connection *connection;

    if (in->head.msgh_local_port == D.wake) {
        /* The ring is looked at after every message. */
    }
    else if (in->head.msgh_local_port == D.service) {
        if (in->head.msgh_id == MESSAGE_OPEN && is_open(&in->open)) {
            handle_open(&in->open, &client);
        }
        else if (in->head.msgh_id == MESSAGE_CURRENT && is_number(&in->number)) {
            drain(READER_BUFFERS);
            send_number(in->head.msgh_remote_port, MESSAGE_CURRENT, D.ids.next - 1);
            in->head.msgh_remote_port = MACH_PORT_NULL;
        }
    }
    else if ((connection = connection_of(in->head.msgh_local_port)) != NULL) {
        /* A client may say itself that it is gone; that ends its own stream only. */
        if (in->head.msgh_id == MACH_NOTIFY_NO_SENDERS) {
            connection_end(connection);
        }
        else if (in->head.msgh_id == MESSAGE_ANSWER && is_number(&in->number)) {
            (void)stream_answer(connection->stream, &client, in->number.number);
        }
        else if (in->head.msgh_id == MESSAGE_FLUSH && is_number(&in->number)) {
            begin_flush(connection, &client, in->head.msgh_remote_port);
            in->head.msgh_remote_port = MACH_PORT_NULL;
        }
        else if (in->head.msgh_id == MESSAGE_PUSH && is_number(&in->number)) {
            drain(READER_BUFFERS);
            send_number(in->head.msgh_remote_port, MESSAGE_PUSHED,
                        stream_latest(connection->stream));
            in->head.msgh_remote_port = MACH_PORT_NULL;
            begin_flush(connection, &client, MACH_PORT_NULL);
        }
    }
    mach_msg_destroy(&in->head);
}

/* ---- events ---- */

/* On the reader's thread. One message is enough however much there is to read. */
static void wake(void)
{
    mach_msg_header_t message = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND_ONCE, 0),
                                 .msgh_size = sizeof(message),
                                 .msgh_remote_port = D.wake};

    if (!atomic_exchange(&D.woken, true)) {
        (void)mach_msg(&message, MACH_SEND_MSG, sizeof(message), 0, MACH_PORT_NULL, 0,
                       MACH_PORT_NULL);
    }
}

static void drain(unsigned buffers)
{
    const uint64_t now = now_us();
    const void *records;
    uint64_t latest = D.streams.read_time;
    bool lost = false, more;
    size_t length;

    atomic_store(&D.woken, false);
    while (buffers > 0 && (records = reader_take(&length, &more)) != NULL) {
        enum device_result result;
        struct device_event event;
        size_t at = 0;

        while ((result = device_next(records, length, &at, &event)) == DEVICE_EVENT) {
            if (event.type == DEVICE_DROPPED) {
                streams_dropped(&D.streams);
                lost = true;
            }
            latest = event.time > latest ? event.time : latest;
            streams_event(&D.streams, &event, now);
        }
        if (result == DEVICE_MALFORMED) {
            streams_dropped(&D.streams);
            lost = true;
        }
        /* Two processors may have put their events in the queue in another order than that of
         * their times, so the queue must have been empty once. */
        if (!more) {
            D.streams.read_time = latest;
        }
        reader_done();
        buffers--;
    }
    if (reader_dropped()) {
        streams_dropped(&D.streams);
        lost = true;
    }
    if (lost) {
        /* Every stream says now that something may be missing, and that is an answer too. */
        (void)run_flushes(true);
    }
    if (buffers == 0) {
        wake();
    }
}

static void save_ids(void)
{
    const uint64_t end = ids_wanted(&D.ids);

    if (end == 0 || now_us() < D.save_at) {
        return;
    }
    if (saved_write(end) == 0) {
        ids_reserved(&D.ids, end);
    }
    else {
        /* A system volume that cannot be written: the numbers go on in memory. */
        D.save_at = now_us() + SAVE_AGAIN;
    }
}

static void start(void)
{
    kern_return_t result;
    int error;

    result = mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_PORT_SET, &D.set);
    if (result != KERN_SUCCESS) {
        fail("port set", result);
    }
    D.wake = make_port(0);
    if (D.wake == MACH_PORT_NULL) {
        fail("port", 0);
    }
    (void)ids_start(&D.ids, saved_read(), (uint64_t)time(NULL));
    save_ids();
    error = streams_init(&D.streams, &memory, &operations, &D.ids);
    if (error == 0) {
        error = reader_start(wake);
    }
    if (error != 0) {
        fail("/dev/fsevents", error);
    }
    /* Last, so that nobody gets an answer before events are seen. */
    result = bootstrap_check_in(bootstrap_port, FSEVENTS_SERVICE, &D.service);
    if (result == KERN_SUCCESS) {
        result = mach_port_insert_member(mach_task_self(), D.service, D.set);
    }
    if (result != KERN_SUCCESS) {
        fail(FSEVENTS_SERVICE, result);
    }
}

int main(void)
{
    start();
    for (;;) {
        const uint64_t flush = run_flushes(false);
        uint64_t due = streams_run(&D.streams, now_us());
        uint64_t now, wait;
        union inbox in;
        mach_msg_return_t result;

        be_root();
        due = flush < due ? flush : due;
        now = now_us();
        wait = due <= now ? 0 : due - now;
        wait = wait < WAIT_MAX ? wait : WAIT_MAX;
        result = mach_msg(
            &in.head,
            MACH_RCV_MSG | MACH_RCV_TIMEOUT | MACH_RCV_TRAILER_TYPE(MACH_MSG_TRAILER_FORMAT_0) |
                MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT),
            0, sizeof(in), D.set, (mach_msg_timeout_t)((wait + 999) / 1000), MACH_PORT_NULL);
        if (result == MACH_MSG_SUCCESS) {
            handle(&in);
        }
        else if (result != MACH_RCV_TIMED_OUT && result != MACH_RCV_INTERRUPTED &&
                 result != MACH_RCV_TOO_LARGE) {
            fail("receive", result);
        }
        drain(TURN_BUFFERS);
        save_ids();
    }
}
