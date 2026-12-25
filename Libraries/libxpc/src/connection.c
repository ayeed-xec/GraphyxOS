// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <mach/notify.h>
#include <unistd.h>

#include "internal.h"

#define XPC_RECEIVE_POLL_MS 50
#define XPC_MESSAGE_ID 0x58504331u
#define XPC_MAX_PORTS 32
#define XPC_RECEIVE_BUFFER 8192
/* A longer payload travels out of line, so a message always fits the buffer. */
#define XPC_INLINE_MAX 4096
/* How long a listener's side waits for a client that does not read. */
#define XPC_PEER_SEND_TIMEOUT_MS 1000

/* Where the kernel puts the sender's identity in an audit token. */
#define XPC_TOKEN_EUID 1
#define XPC_TOKEN_EGID 2
#define XPC_TOKEN_PID 5
#define XPC_TOKEN_PIDVERSION 7

struct xpc_conn_message {
    xpc_object_t message;
    struct xpc_conn_message *next;
};

struct xpc_pending_reply {
    uint64_t message_id;
    dispatch_queue_t queue;
    xpc_handler_t handler;
    dispatch_semaphore_t semaphore;
    xpc_object_t reply;
    struct xpc_pending_reply *next;
};

/*
 * A listener and a client each own a receive right and a thread that reads it.
 * A peer, the listener's side of one client, has neither: the listener's
 * thread reads for all its peers and tells them apart by the send right to the
 * client's inbox that every message carries.
 */
struct xpc_connection_state {
    pthread_mutex_t lock;
    mach_port_t port;
    /* The closed inbox: a reference on its dead name, so that a sender still
     * holding the number cannot name some later right. */
    mach_port_t retired_port;
    mach_port_t peer_port;
    int has_thread;
    int cancelled;
    int active;
    int suspended;
    int is_listener;
    int is_peer;
    int has_token;
    audit_token_t token;
    char *name;
    pid_t pid;
    uid_t euid;
    gid_t egid;
    xpc_handler_t handler;
    dispatch_queue_t queue;
    void *context;
    xpc_finalizer_t finalizer;
    struct xpc_conn_message *queue_head;
    struct xpc_conn_message *queue_tail;
    int draining;
    int invalid_due;
    int finished;
    struct xpc_pending_reply *pending;
    xpc_connection_t *peers;
    size_t peer_count;
    size_t peer_capacity;
    char *invalidation_reason;
};

struct xpc_delivery {
    xpc_handler_t handler;
    xpc_object_t event;
};

enum xpc_invalidation {
    XPC_CANCELLED_HERE,
    XPC_CLOSED_BY_REMOTE,
};

static void connection_invalidate(xpc_connection_t connection, enum xpc_invalidation cause);

static struct xpc_connection_state *connection_state(xpc_connection_t connection)
{
    struct _xpc_object_s *object = connection;

    if (object == NULL || object->type != &_xpc_type_connection) {
        return NULL;
    }
    return object->u.connection;
}

static void delivery_invoke(void *context)
{
    struct xpc_delivery *delivery = context;

    delivery->handler(delivery->event);
    Block_release(delivery->handler);
    xpc_release(delivery->event);
    free(delivery);
}

static void handler_invoke(void *context)
{
    dispatch_block_t block = context;

    block();
    Block_release(block);
}

/* Runs `handler` with `event` on `queue`. Consumes the handler and the event. */
static void delivery_send(xpc_handler_t handler, xpc_object_t event, dispatch_queue_t queue)
{
    struct xpc_delivery *delivery = malloc(sizeof(*delivery));

    if (delivery == NULL) {
        Block_release(handler);
        xpc_release(event);
        return;
    }
    delivery->handler = handler;
    delivery->event = event;
    dispatch_async_f(queue, delivery, delivery_invoke);
}

static xpc_connection_t connection_alloc(dispatch_queue_t target_queue)
{
    struct _xpc_object_s *object = xpc_object_alloc(&_xpc_type_connection);
    struct xpc_connection_state *state;

    if (object == NULL) {
        return NULL;
    }
    state = calloc(1, sizeof(*state));
    if (state == NULL) {
        free(object);
        return NULL;
    }
    /* Always a serial queue of its own, so events stay in order whatever the
     * target queue is and no handler runs on the receive thread. */
    state->queue = dispatch_queue_create("xpc.connection", DISPATCH_QUEUE_SERIAL);
    if (state->queue == NULL) {
        free(state);
        free(object);
        return NULL;
    }
    if (target_queue != NULL) {
        dispatch_set_target_queue(state->queue, target_queue);
    }
    pthread_mutex_init(&state->lock, NULL);
    state->port = MACH_PORT_NULL;
    state->retired_port = MACH_PORT_NULL;
    state->peer_port = MACH_PORT_NULL;
    state->suspended = 1;
    /* Nobody yet: an unknown remote must not look like root or like us. */
    state->pid = 0;
    state->euid = (uid_t)-1;
    state->egid = (gid_t)-1;
    object->u.connection = state;
    return object;
}

static int connection_open_inbox(struct xpc_connection_state *state)
{
    mach_port_limits_t limits = {.mpl_qlimit = MACH_PORT_QLIMIT_LARGE};
    mach_port_t port = MACH_PORT_NULL;

    if (mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port) != KERN_SUCCESS) {
        return -1;
    }
    (void)mach_port_set_attributes(mach_task_self(), port, MACH_PORT_LIMITS_INFO,
                                   (mach_port_info_t)&limits, MACH_PORT_LIMITS_INFO_COUNT);
    state->port = port;
    return 0;
}

/* Called with the lock held, or by the last owner. */
static void connection_close_inbox(struct xpc_connection_state *state)
{
    mach_port_t port = state->port;

    if (port == MACH_PORT_NULL) {
        return;
    }
    state->port = MACH_PORT_NULL;
    if (mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND) ==
        KERN_SUCCESS) {
        state->retired_port = port;
    }
    mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1);
}

static int connection_deliverable(const struct xpc_connection_state *state)
{
    return state->active && state->suspended == 0 && state->handler != NULL &&
           (state->queue_head != NULL || state->invalid_due);
}

/* Hands queued events to the handler, one at a time, on the connection's queue. */
static void connection_drain(void *context)
{
    xpc_connection_t connection = context;
    struct xpc_connection_state *state = connection_state(connection);

    for (;;) {
        struct xpc_conn_message *queued;
        struct _xpc_object_s *event;
        xpc_handler_t handler;
        xpc_handler_t last = NULL;

        pthread_mutex_lock(&state->lock);
        if (!connection_deliverable(state)) {
            state->draining = 0;
            pthread_mutex_unlock(&state->lock);
            break;
        }
        handler = Block_copy(state->handler);
        queued = state->queue_head;
        if (queued != NULL) {
            state->queue_head = queued->next;
            if (state->queue_head == NULL) {
                state->queue_tail = NULL;
            }
            event = queued->message;
        }
        else {
            /* The last event: the handler goes, and what it captured. */
            event = xpc_retain(XPC_ERROR_CONNECTION_INVALID);
            state->invalid_due = 0;
            state->finished = 1;
            last = state->handler;
            state->handler = NULL;
        }
        pthread_mutex_unlock(&state->lock);

        free(queued);
        if (event->type == &_xpc_type_dictionary) {
            /* Bound only now: a queued message must not keep its own
             * connection alive. */
            event->reply_connection = xpc_retain(connection);
        }
        handler(event);
        Block_release(handler);
        if (last != NULL) {
            Block_release(last);
        }
        xpc_release(event);
    }
    xpc_release(connection);
}

/* Called with the lock held. */
static void connection_schedule(xpc_connection_t connection, struct xpc_connection_state *state)
{
    if (state->draining || !connection_deliverable(state)) {
        return;
    }
    state->draining = 1;
    dispatch_async_f(state->queue, xpc_retain(connection), connection_drain);
}

/* Consumes the event. */
static void connection_enqueue(xpc_connection_t connection, xpc_object_t event)
{
    struct xpc_connection_state *state = connection_state(connection);
    struct xpc_conn_message *queued = malloc(sizeof(*queued));

    if (queued == NULL) {
        xpc_release(event);
        return;
    }
    queued->message = event;
    queued->next = NULL;
    pthread_mutex_lock(&state->lock);
    if (state->cancelled) {
        pthread_mutex_unlock(&state->lock);
        free(queued);
        xpc_release(event);
        return;
    }
    if (state->queue_tail != NULL) {
        state->queue_tail->next = queued;
    }
    else {
        state->queue_head = queued;
    }
    state->queue_tail = queued;
    connection_schedule(connection, state);
    pthread_mutex_unlock(&state->lock);
}

static void message_list_free(struct xpc_conn_message *queued)
{
    while (queued != NULL) {
        struct xpc_conn_message *next = queued->next;

        xpc_release(queued->message);
        free(queued);
        queued = next;
    }
}

static mach_msg_return_t mach_send(mach_port_t remote, mach_port_t inbox,
                                   const struct xpc_serialized *serialized,
                                   mach_msg_timeout_t timeout)
{
    int complex = serialized->port_count != 0 || serialized->length > XPC_INLINE_MAX;
    size_t total = sizeof(mach_msg_header_t);
    mach_msg_header_t *header;
    unsigned char *buffer;
    mach_msg_return_t kr;

    if (complex) {
        total += sizeof(mach_msg_body_t) + sizeof(mach_msg_ool_descriptor_t) +
                 serialized->port_count * sizeof(mach_msg_port_descriptor_t);
    }
    else {
        total += serialized->length;
    }
    total = (total + 7) & ~(size_t)7;
    buffer = calloc(1, total);
    if (buffer == NULL) {
        return MACH_SEND_NO_BUFFER;
    }
    header = (mach_msg_header_t *)(void *)buffer;
    header->msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND,
                                       inbox != MACH_PORT_NULL ? MACH_MSG_TYPE_MAKE_SEND : 0);
    header->msgh_size = (mach_msg_size_t)total;
    header->msgh_remote_port = remote;
    header->msgh_local_port = inbox;
    header->msgh_id = (mach_msg_id_t)XPC_MESSAGE_ID;
    if (complex) {
        unsigned char *cursor = buffer + sizeof(*header);
        mach_msg_body_t body = {.msgh_descriptor_count =
                                    1 + (mach_msg_size_t)serialized->port_count};
        mach_msg_ool_descriptor_t ool;

        header->msgh_bits |= MACH_MSGH_BITS_COMPLEX;
        memcpy(cursor, &body, sizeof(body));
        cursor += sizeof(body);
        memset(&ool, 0, sizeof(ool));
        ool.address = serialized->data;
        ool.size = (mach_msg_size_t)serialized->length;
        ool.deallocate = FALSE;
        ool.copy = MACH_MSG_VIRTUAL_COPY;
        ool.type = MACH_MSG_OOL_DESCRIPTOR;
        memcpy(cursor, &ool, sizeof(ool));
        cursor += sizeof(ool);
        for (size_t i = 0; i < serialized->port_count; i++) {
            mach_msg_port_descriptor_t port;

            memset(&port, 0, sizeof(port));
            port.name = serialized->ports[i];
            port.disposition = MACH_MSG_TYPE_COPY_SEND;
            port.type = MACH_MSG_PORT_DESCRIPTOR;
            memcpy(cursor, &port, sizeof(port));
            cursor += sizeof(port);
        }
    }
    else {
        memcpy(buffer + sizeof(*header), serialized->data, serialized->length);
    }
    kr =
        mach_msg(header, MACH_SEND_MSG | (timeout != MACH_MSG_TIMEOUT_NONE ? MACH_SEND_TIMEOUT : 0),
                 (mach_msg_size_t)total, 0, MACH_PORT_NULL, timeout, MACH_PORT_NULL);
    if (kr == MACH_SEND_TIMED_OUT) {
        /* The kernel handed the message back, with references of its own. */
        mach_msg_destroy(header);
    }
    free(buffer);
    return kr;
}

/* Sends one message; false when it did not leave. */
static bool connection_transmit(xpc_connection_t connection, xpc_object_t message,
                                uint64_t message_id, uint16_t flags)
{
    struct xpc_connection_state *state = connection_state(connection);
    struct xpc_serialized serialized;
    int closing = (flags & XPC_MSG_FLAG_CLOSE) != 0;
    mach_msg_return_t kr;
    mach_port_t remote;
    mach_port_t inbox;

    pthread_mutex_lock(&state->lock);
    remote = state->cancelled && !closing ? MACH_PORT_NULL : state->peer_port;
    inbox = state->port;
    pthread_mutex_unlock(&state->lock);
    if (remote == MACH_PORT_NULL || !xpc_serialize(message, message_id, flags, &serialized)) {
        return false;
    }
    if (serialized.port_count > XPC_MAX_PORTS) {
        xpc_serialized_dispose(&serialized);
        return false;
    }
    if (closing) {
        kr = mach_send(remote, inbox, &serialized, 1);
    }
    else {
        kr = mach_send(remote, inbox, &serialized,
                       state->is_peer ? XPC_PEER_SEND_TIMEOUT_MS : MACH_MSG_TIMEOUT_NONE);
    }
    xpc_serialized_dispose(&serialized);
    if (kr == MACH_MSG_SUCCESS) {
        return true;
    }
    if (!closing && (kr == MACH_SEND_TIMED_OUT || kr == MACH_SEND_INVALID_DEST)) {
        connection_invalidate(connection, kr == MACH_SEND_INVALID_DEST ? XPC_CLOSED_BY_REMOTE
                                                                       : XPC_CANCELLED_HERE);
    }
    return false;
}

/* Takes the request with this id off the connection; NULL if it is gone. */
static struct xpc_pending_reply *pending_take(struct xpc_connection_state *state,
                                              uint64_t message_id)
{
    struct xpc_pending_reply **cursor;
    struct xpc_pending_reply *pending;

    pthread_mutex_lock(&state->lock);
    cursor = &state->pending;
    while (*cursor != NULL && (*cursor)->message_id != message_id) {
        cursor = &(*cursor)->next;
    }
    pending = *cursor;
    if (pending != NULL) {
        *cursor = pending->next;
        pending->next = NULL;
    }
    pthread_mutex_unlock(&state->lock);
    return pending;
}

/* Answers a request taken off its connection. Consumes the reply. */
static void pending_complete(struct xpc_pending_reply *pending, xpc_object_t reply)
{
    if (pending->semaphore != NULL) {
        /* The waiting thread owns and frees the request. */
        pending->reply = reply;
        dispatch_semaphore_signal(pending->semaphore);
        return;
    }
    delivery_send(pending->handler, reply, pending->queue);
    dispatch_release(pending->queue);
    free(pending);
}

static void pending_list_fail(struct xpc_pending_reply *pending)
{
    while (pending != NULL) {
        struct xpc_pending_reply *next = pending->next;

        pending_complete(pending, xpc_retain(XPC_ERROR_CONNECTION_INVALID));
        pending = next;
    }
}

/*
 * Ends the connection, once. Events already received are dropped when this
 * side cancelled and still delivered when the remote closed; the handler's
 * last event is XPC_ERROR_CONNECTION_INVALID either way.
 */
static void connection_invalidate(xpc_connection_t connection, enum xpc_invalidation cause)
{
    struct xpc_connection_state *state = connection_state(connection);
    struct xpc_conn_message *dropped = NULL;
    struct xpc_pending_reply *pending;
    xpc_connection_t *peers;
    size_t peer_count;

    pthread_mutex_lock(&state->lock);
    if (state->cancelled) {
        pthread_mutex_unlock(&state->lock);
        return;
    }
    state->cancelled = 1;
    state->invalid_due = 1;
    state->invalidation_reason = xpc_strdup("Connection invalid");
    if (cause == XPC_CANCELLED_HERE) {
        dropped = state->queue_head;
        state->queue_head = NULL;
        state->queue_tail = NULL;
    }
    pending = state->pending;
    state->pending = NULL;
    peers = state->peers;
    peer_count = state->peer_count;
    state->peers = NULL;
    state->peer_count = 0;
    state->peer_capacity = 0;
    for (size_t i = 0; i < peer_count; i++) {
        /* No notice about a client may arrive once the inbox closes: it would
         * be lost, and with it the name reference it carries. */
        mach_port_t armed = MACH_PORT_NULL;

        (void)mach_port_request_notification(
            mach_task_self(), connection_state(peers[i])->peer_port, MACH_NOTIFY_DEAD_NAME, 0,
            MACH_PORT_NULL, MACH_MSG_TYPE_MAKE_SEND_ONCE, &armed);
        if (armed != MACH_PORT_NULL) {
            mach_port_deallocate(mach_task_self(), armed);
        }
    }
    if (!state->has_thread) {
        connection_close_inbox(state);
    }
    connection_schedule(connection, state);
    pthread_mutex_unlock(&state->lock);

    message_list_free(dropped);
    pending_list_fail(pending);
    for (size_t i = 0; i < peer_count; i++) {
        connection_invalidate(peers[i], XPC_CANCELLED_HERE);
        xpc_release(peers[i]);
    }
    free(peers);
    if (state->is_peer && cause == XPC_CANCELLED_HERE) {
        /* The listener's port stays open, so the client has to be told. */
        (void)connection_transmit(connection, NULL, 0, XPC_MSG_FLAG_CLOSE);
    }
}

/* One received message, taken apart. */
struct xpc_received {
    const unsigned char *payload;
    size_t payload_length;
    mach_port_t ports[XPC_MAX_PORTS];
    size_t port_count;
    struct xpc_wire_header wire;
};

/*
 * Accepts the two shapes mach_send() makes: a payload after the header, or one
 * out-of-line payload followed by send rights. Takes nothing from the message.
 */
static bool message_parse(const mach_msg_header_t *header, const unsigned char *buffer,
                          struct xpc_received *received)
{
    size_t offset = sizeof(*header);

    memset(received, 0, sizeof(*received));
    if ((header->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0) {
        received->payload = buffer + offset;
        received->payload_length = header->msgh_size - offset;
    }
    else {
        mach_msg_body_t body;
        mach_msg_ool_descriptor_t ool;

        if (header->msgh_size < offset + sizeof(body) + sizeof(ool)) {
            return false;
        }
        memcpy(&body, buffer + offset, sizeof(body));
        offset += sizeof(body);
        memcpy(&ool, buffer + offset, sizeof(ool));
        offset += sizeof(ool);
        if (body.msgh_descriptor_count == 0 || body.msgh_descriptor_count > 1 + XPC_MAX_PORTS ||
            ool.type != MACH_MSG_OOL_DESCRIPTOR) {
            return false;
        }
        received->payload = ool.address;
        received->payload_length = ool.size;
        received->port_count = body.msgh_descriptor_count - 1;
        if (header->msgh_size <
            offset + received->port_count * sizeof(mach_msg_port_descriptor_t)) {
            return false;
        }
        for (size_t i = 0; i < received->port_count; i++) {
            mach_msg_port_descriptor_t port;

            memcpy(&port, buffer + offset, sizeof(port));
            offset += sizeof(port);
            if (port.type != MACH_MSG_PORT_DESCRIPTOR ||
                port.disposition != MACH_MSG_TYPE_PORT_SEND) {
                return false;
            }
            received->ports[i] = port.name;
        }
    }
    if (received->payload == NULL || received->payload_length < sizeof(received->wire)) {
        return false;
    }
    memcpy(&received->wire, received->payload, sizeof(received->wire));
    return received->wire.magic == XPC_WIRE_MAGIC && received->wire.version == XPC_WIRE_VERSION &&
           received->wire.port_count == received->port_count &&
           received->wire.body_length <= received->payload_length - sizeof(received->wire);
}

/*
 * A connection belongs to the first process heard on it. Returns false for a
 * message from any other, which holds a right it was not given for this.
 */
static bool connection_admit(struct xpc_connection_state *state, const audit_token_t *token)
{
    bool admitted;

    pthread_mutex_lock(&state->lock);
    admitted = !state->has_token ||
               (state->token.val[XPC_TOKEN_PID] == token->val[XPC_TOKEN_PID] &&
                state->token.val[XPC_TOKEN_PIDVERSION] == token->val[XPC_TOKEN_PIDVERSION]);
    if (admitted) {
        state->has_token = 1;
        state->token = *token;
        state->pid = (pid_t)token->val[XPC_TOKEN_PID];
        state->euid = (uid_t)token->val[XPC_TOKEN_EUID];
        state->egid = (gid_t)token->val[XPC_TOKEN_EGID];
    }
    pthread_mutex_unlock(&state->lock);
    return admitted;
}

/* The peer whose client's inbox is `port`, retained, or NULL. */
static xpc_connection_t listener_find_peer(struct xpc_connection_state *state, mach_port_t port,
                                           bool forget)
{
    xpc_connection_t peer = NULL;

    pthread_mutex_lock(&state->lock);
    for (size_t i = 0; i < state->peer_count; i++) {
        if (connection_state(state->peers[i])->peer_port != port) {
            continue;
        }
        peer = state->peers[i];
        if (forget) {
            /* The list's reference becomes the caller's. */
            state->peers[i] = state->peers[--state->peer_count];
        }
        else {
            xpc_retain(peer);
        }
        break;
    }
    pthread_mutex_unlock(&state->lock);
    return peer;
}

/* A new peer for the client whose inbox is `port`, retained, or NULL. Takes
 * the send right either way. */
static xpc_connection_t listener_add_peer(xpc_connection_t listener, mach_port_t port,
                                          const audit_token_t *token)
{
    struct xpc_connection_state *state = connection_state(listener);
    xpc_connection_t peer = connection_alloc(NULL);
    struct xpc_connection_state *peer_state;
    mach_port_t previous = MACH_PORT_NULL;
    bool added = false;

    if (peer == NULL) {
        mach_port_deallocate(mach_task_self(), port);
        return NULL;
    }
    peer_state = connection_state(peer);
    peer_state->is_peer = 1;
    peer_state->peer_port = port;
    (void)connection_admit(peer_state, token);

    pthread_mutex_lock(&state->lock);
    if (!state->cancelled) {
        if (state->peer_count == state->peer_capacity) {
            size_t capacity = state->peer_capacity ? state->peer_capacity * 2 : 8;
            xpc_connection_t *peers = realloc(state->peers, capacity * sizeof(*peers));

            if (peers != NULL) {
                state->peers = peers;
                state->peer_capacity = capacity;
            }
        }
        /* Fails when the client is gone already: then there is no peer. */
        if (state->peer_count < state->peer_capacity &&
            mach_port_request_notification(mach_task_self(), port, MACH_NOTIFY_DEAD_NAME, 0,
                                           state->port, MACH_MSG_TYPE_MAKE_SEND_ONCE,
                                           &previous) == KERN_SUCCESS) {
            state->peers[state->peer_count++] = xpc_retain(peer);
            added = true;
        }
    }
    pthread_mutex_unlock(&state->lock);
    if (previous != MACH_PORT_NULL) {
        mach_port_deallocate(mach_task_self(), previous);
    }
    if (!added) {
        xpc_release(peer);
        return NULL;
    }
    connection_enqueue(listener, xpc_retain(peer));
    return peer;
}

static void connection_accept(xpc_connection_t connection, const struct xpc_wire_header *wire,
                              xpc_object_t message)
{
    if ((wire->flags & XPC_MSG_FLAG_REPLY) != 0) {
        struct xpc_pending_reply *pending =
            pending_take(connection_state(connection), wire->message_id);

        if (pending != NULL) {
            pending_complete(pending, message);
        }
        else {
            xpc_release(message);
        }
        return;
    }
    if ((wire->flags & XPC_MSG_FLAG_REPLY_EXPECTED) != 0) {
        ((struct _xpc_object_s *)message)->reply_message_id = wire->message_id;
    }
    connection_enqueue(connection, message);
}

static bool token_is_kernel(const audit_token_t *token)
{
    static const audit_token_t kernel_token;

    return memcmp(token, &kernel_token, sizeof(kernel_token)) == 0;
}

static void connection_process_notification(xpc_connection_t connection,
                                            const mach_msg_header_t *header,
                                            const unsigned char *buffer)
{
    struct xpc_connection_state *state = connection_state(connection);

    if (header->msgh_id == MACH_NOTIFY_DEAD_NAME) {
        mach_port_name_t name = MACH_PORT_NULL;
        size_t offset = offsetof(mach_dead_name_notification_t, not_port);

        if (header->msgh_size < offset + sizeof(name)) {
            return;
        }
        memcpy(&name, buffer + offset, sizeof(name));
        if (state->is_listener) {
            xpc_connection_t peer = listener_find_peer(state, name, true);

            if (peer != NULL) {
                connection_invalidate(peer, XPC_CLOSED_BY_REMOTE);
                xpc_release(peer);
            }
        }
        /* The notification carries a reference on the name. */
        mach_port_deallocate(mach_task_self(), name);
    }
    else if (header->msgh_id == MACH_NOTIFY_NO_SENDERS && !state->is_listener) {
        /* Nobody is left who could answer or send us anything. */
        connection_invalidate(connection, XPC_CLOSED_BY_REMOTE);
    }
}

/* Leaves in the message what it did not take, for mach_msg_destroy(). */
static void connection_process_message(xpc_connection_t connection, mach_msg_header_t *header,
                                       unsigned char *buffer, const audit_token_t *token)
{
    struct xpc_connection_state *state = connection_state(connection);
    struct xpc_received received;
    xpc_connection_t peer = NULL;
    xpc_object_t message;

    if (token_is_kernel(token)) {
        connection_process_notification(connection, header, buffer);
        return;
    }
    if (header->msgh_id != (mach_msg_id_t)XPC_MESSAGE_ID ||
        !message_parse(header, buffer, &received)) {
        return;
    }
    if (state->is_listener) {
        if (!MACH_PORT_VALID(header->msgh_remote_port) ||
            MACH_MSGH_BITS_REMOTE(header->msgh_bits) != MACH_MSG_TYPE_PORT_SEND) {
            return;
        }
        peer = listener_find_peer(state, header->msgh_remote_port, false);
        if (peer != NULL && !connection_admit(connection_state(peer), token)) {
            xpc_release(peer);
            return;
        }
    }
    else {
        if (!connection_admit(state, token)) {
            return;
        }
        if ((received.wire.flags & XPC_MSG_FLAG_CLOSE) != 0) {
            connection_invalidate(connection, XPC_CLOSED_BY_REMOTE);
            return;
        }
    }
    message = xpc_deserialize(received.payload + sizeof(received.wire), received.wire.body_length,
                              received.ports, received.port_count);
    if (message == NULL || xpc_get_type(message) != XPC_TYPE_DICTIONARY) {
        xpc_release(message);
        xpc_release(peer);
        return;
    }
    if (!state->is_listener) {
        connection_accept(connection, &received.wire, message);
        return;
    }
    if (peer == NULL) {
        peer = listener_add_peer(connection, header->msgh_remote_port, token);
        header->msgh_remote_port = MACH_PORT_NULL;
    }
    else {
        int cancelled;

        pthread_mutex_lock(&connection_state(peer)->lock);
        cancelled = connection_state(peer)->cancelled;
        pthread_mutex_unlock(&connection_state(peer)->lock);
        if (cancelled) {
            /* It has not seen the first notice, or its inbox was full. */
            (void)connection_transmit(peer, NULL, 0, XPC_MSG_FLAG_CLOSE);
        }
    }
    if (peer == NULL) {
        xpc_release(message);
        return;
    }
    connection_accept(peer, &received.wire, message);
    xpc_release(peer);
}

#define XPC_RECEIVE_OPTIONS                                                                        \
    (MACH_RCV_MSG | MACH_RCV_TIMEOUT | MACH_RCV_TRAILER_TYPE(MACH_MSG_TRAILER_FORMAT_0) |          \
     MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT))

/* The kernel's record of who sent a received message, or NULL. */
static const audit_token_t *message_sender(const mach_msg_header_t *header,
                                           const unsigned char *buffer,
                                           mach_msg_audit_trailer_t *trailer)
{
    size_t end = (header->msgh_size + 3u) & ~(size_t)3;

    if (header->msgh_size < sizeof(*header) || end + sizeof(*trailer) > XPC_RECEIVE_BUFFER) {
        return NULL;
    }
    memcpy(trailer, buffer + end, sizeof(*trailer));
    if (trailer->msgh_trailer_type != MACH_MSG_TRAILER_FORMAT_0 ||
        trailer->msgh_trailer_size < sizeof(*trailer)) {
        return NULL;
    }
    return &trailer->msgh_audit;
}

/*
 * Reads out an ended listener's inbox, for the names in the notices already
 * there. Bounded, since clients may still be sending.
 */
static void listener_drain(xpc_connection_t listener, unsigned char *buffer)
{
    struct xpc_connection_state *state = connection_state(listener);
    mach_msg_header_t *header = (mach_msg_header_t *)(void *)buffer;

    for (unsigned int i = 0; i < 4 * MACH_PORT_QLIMIT_LARGE; i++) {
        mach_msg_audit_trailer_t trailer;
        const audit_token_t *sender;
        mach_msg_return_t kr = mach_msg(header, XPC_RECEIVE_OPTIONS, 0, XPC_RECEIVE_BUFFER,
                                        state->port, 0, MACH_PORT_NULL);

        if (kr == MACH_RCV_TOO_LARGE || kr == MACH_RCV_INTERRUPTED) {
            continue;
        }
        if (kr != MACH_MSG_SUCCESS) {
            return;
        }
        sender = message_sender(header, buffer, &trailer);
        if (sender != NULL && token_is_kernel(sender)) {
            /* Its peer is off the list already; this frees the name. */
            connection_process_notification(listener, header, buffer);
        }
        mach_msg_destroy(header);
    }
}

static void *connection_thread(void *argument)
{
    xpc_connection_t connection = argument;
    struct xpc_connection_state *state = connection_state(connection);
    unsigned char buffer[XPC_RECEIVE_BUFFER] __attribute__((aligned(8)));

    for (;;) {
        mach_msg_header_t *header = (mach_msg_header_t *)(void *)buffer;
        mach_msg_audit_trailer_t trailer;
        mach_msg_return_t kr;
        mach_port_t port;
        const audit_token_t *sender;
        int cancelled;

        pthread_mutex_lock(&state->lock);
        cancelled = state->cancelled;
        port = state->port;
        pthread_mutex_unlock(&state->lock);
        if (cancelled) {
            break;
        }
        memset(buffer, 0, sizeof(buffer));
        kr = mach_msg(header, XPC_RECEIVE_OPTIONS, 0, sizeof(buffer), port, XPC_RECEIVE_POLL_MS,
                      MACH_PORT_NULL);
        if (kr == MACH_RCV_INVALID_NAME || kr == MACH_RCV_PORT_DIED ||
            kr == MACH_RCV_PORT_CHANGED || kr == MACH_RCV_IN_SET) {
            break;
        }
        if (kr != MACH_MSG_SUCCESS) {
            /* Nothing came, or a message that could not be received, such as
             * one over the buffer's size: that costs its sender, not us. */
            continue;
        }
        sender = message_sender(header, buffer, &trailer);
        if (sender != NULL) {
            connection_process_message(connection, header, buffer, sender);
        }
        mach_msg_destroy(header);
    }
    connection_invalidate(connection, XPC_CLOSED_BY_REMOTE);
    if (state->is_listener) {
        listener_drain(connection, buffer);
    }
    pthread_mutex_lock(&state->lock);
    connection_close_inbox(state);
    pthread_mutex_unlock(&state->lock);
    xpc_release(connection);
    return NULL;
}

static void connection_start(xpc_connection_t connection)
{
    struct xpc_connection_state *state = connection_state(connection);
    bool failed = false;

    pthread_mutex_lock(&state->lock);
    state->active = 1;
    if (state->port != MACH_PORT_NULL && !state->has_thread && !state->cancelled) {
        pthread_t thread;

        xpc_retain(connection);
        if (pthread_create(&thread, NULL, connection_thread, connection) == 0) {
            state->has_thread = 1;
            pthread_detach(thread);
        }
        else {
            failed = true;
        }
    }
    connection_schedule(connection, state);
    pthread_mutex_unlock(&state->lock);
    if (failed) {
        connection_invalidate(connection, XPC_CLOSED_BY_REMOTE);
        xpc_release(connection);
    }
}

xpc_connection_t xpc_connection_create(const char *name, dispatch_queue_t target_queue)
{
    xpc_connection_t connection;
    struct xpc_connection_state *state;

    if (name != NULL) {
        return NULL;
    }
    connection = connection_alloc(target_queue);
    if (connection == NULL) {
        return NULL;
    }
    state = connection_state(connection);
    state->is_listener = 1;
    if (connection_open_inbox(state) != 0) {
        xpc_release(connection);
        return NULL;
    }
    return connection;
}

xpc_connection_t xpc_connection_create_from_endpoint(xpc_endpoint_t endpoint)
{
    struct _xpc_object_s *endpoint_object = endpoint;
    mach_port_t previous = MACH_PORT_NULL;
    xpc_connection_t connection;
    struct xpc_connection_state *state;
    kern_return_t kr;

    if (endpoint_object == NULL || endpoint_object->type != &_xpc_type_endpoint ||
        !MACH_PORT_VALID(endpoint_object->u.endpoint.port)) {
        return NULL;
    }
    connection = connection_alloc(NULL);
    if (connection == NULL) {
        return NULL;
    }
    state = connection_state(connection);
    if (connection_open_inbox(state) != 0) {
        xpc_release(connection);
        return NULL;
    }
    /* From the first message on, the listener's side holds the only rights to
     * the inbox, so the kernel reports when it closes, however it ends. */
    kr = mach_port_request_notification(mach_task_self(), state->port, MACH_NOTIFY_NO_SENDERS, 1,
                                        state->port, MACH_MSG_TYPE_MAKE_SEND_ONCE, &previous);
    if (kr == KERN_SUCCESS) {
        kr = mach_port_mod_refs(mach_task_self(), endpoint_object->u.endpoint.port,
                                MACH_PORT_RIGHT_SEND, 1);
    }
    if (kr != KERN_SUCCESS) {
        xpc_release(connection);
        return NULL;
    }
    state->peer_port = endpoint_object->u.endpoint.port;
    return connection;
}

xpc_endpoint_t xpc_endpoint_create(xpc_connection_t connection)
{
    struct xpc_connection_state *state = connection_state(connection);
    struct _xpc_object_s *endpoint;
    kern_return_t kr = KERN_FAILURE;

    if (state == NULL || !state->is_listener) {
        return NULL;
    }
    endpoint = xpc_object_alloc(&_xpc_type_endpoint);
    if (endpoint == NULL) {
        return NULL;
    }
    pthread_mutex_lock(&state->lock);
    if (state->port != MACH_PORT_NULL && !state->cancelled) {
        kr = mach_port_insert_right(mach_task_self(), state->port, state->port,
                                    MACH_MSG_TYPE_MAKE_SEND);
        if (kr == KERN_SUCCESS) {
            endpoint->u.endpoint.port = state->port;
        }
    }
    pthread_mutex_unlock(&state->lock);
    if (kr != KERN_SUCCESS) {
        xpc_release(endpoint);
        return NULL;
    }
    return endpoint;
}

const char *xpc_connection_get_name(xpc_connection_t connection)
{
    struct xpc_connection_state *state = connection_state(connection);

    return state != NULL ? state->name : NULL;
}

pid_t xpc_connection_get_pid(xpc_connection_t connection)
{
    struct xpc_connection_state *state = connection_state(connection);
    pid_t pid;

    if (state == NULL) {
        return 0;
    }
    pthread_mutex_lock(&state->lock);
    pid = state->pid;
    pthread_mutex_unlock(&state->lock);
    return pid;
}

uid_t xpc_connection_get_euid(xpc_connection_t connection)
{
    struct xpc_connection_state *state = connection_state(connection);
    uid_t euid;

    if (state == NULL) {
        return (uid_t)-1;
    }
    pthread_mutex_lock(&state->lock);
    euid = state->euid;
    pthread_mutex_unlock(&state->lock);
    return euid;
}

gid_t xpc_connection_get_egid(xpc_connection_t connection)
{
    struct xpc_connection_state *state = connection_state(connection);
    gid_t egid;

    if (state == NULL) {
        return (gid_t)-1;
    }
    pthread_mutex_lock(&state->lock);
    egid = state->egid;
    pthread_mutex_unlock(&state->lock);
    return egid;
}

void xpc_connection_set_event_handler(xpc_connection_t connection, xpc_handler_t handler)
{
    struct xpc_connection_state *state = connection_state(connection);
    xpc_handler_t copy = NULL;
    xpc_handler_t old = NULL;

    if (state == NULL) {
        return;
    }
    if (handler != NULL) {
        copy = Block_copy(handler);
    }
    pthread_mutex_lock(&state->lock);
    if (state->finished) {
        /* No event will come any more. */
        old = copy;
    }
    else {
        old = state->handler;
        state->handler = copy;
        connection_schedule(connection, state);
    }
    pthread_mutex_unlock(&state->lock);
    if (old != NULL) {
        Block_release(old);
    }
}

void xpc_connection_set_target_queue(xpc_connection_t connection, dispatch_queue_t target_queue)
{
    struct xpc_connection_state *state = connection_state(connection);

    if (state != NULL) {
        dispatch_set_target_queue(state->queue, target_queue);
    }
}

void xpc_connection_set_context(xpc_connection_t connection, void *context)
{
    struct xpc_connection_state *state = connection_state(connection);

    if (state == NULL) {
        return;
    }
    pthread_mutex_lock(&state->lock);
    state->context = context;
    pthread_mutex_unlock(&state->lock);
}

void *xpc_connection_get_context(xpc_connection_t connection)
{
    struct xpc_connection_state *state = connection_state(connection);
    void *context;

    if (state == NULL) {
        return NULL;
    }
    pthread_mutex_lock(&state->lock);
    context = state->context;
    pthread_mutex_unlock(&state->lock);
    return context;
}

void xpc_connection_set_finalizer_f(xpc_connection_t connection, xpc_finalizer_t finalizer)
{
    struct xpc_connection_state *state = connection_state(connection);

    if (state == NULL) {
        return;
    }
    pthread_mutex_lock(&state->lock);
    state->finalizer = finalizer;
    pthread_mutex_unlock(&state->lock);
}

void xpc_connection_resume(xpc_connection_t connection)
{
    struct xpc_connection_state *state = connection_state(connection);
    int start;

    if (state == NULL) {
        return;
    }
    pthread_mutex_lock(&state->lock);
    if (state->suspended > 0) {
        state->suspended--;
    }
    start = state->suspended == 0;
    pthread_mutex_unlock(&state->lock);
    if (start) {
        connection_start(connection);
    }
}

void xpc_connection_activate(xpc_connection_t connection)
{
    struct xpc_connection_state *state = connection_state(connection);

    if (state == NULL) {
        return;
    }
    pthread_mutex_lock(&state->lock);
    state->suspended = 0;
    pthread_mutex_unlock(&state->lock);
    connection_start(connection);
}

void xpc_connection_suspend(xpc_connection_t connection)
{
    struct xpc_connection_state *state = connection_state(connection);

    if (state == NULL) {
        return;
    }
    pthread_mutex_lock(&state->lock);
    if (state->suspended < 0x10000) {
        state->suspended++;
    }
    pthread_mutex_unlock(&state->lock);
}

void xpc_connection_cancel(xpc_connection_t connection)
{
    if (connection_state(connection) != NULL) {
        connection_invalidate(connection, XPC_CANCELLED_HERE);
    }
}

void xpc_connection_send_message(xpc_connection_t connection, xpc_object_t message)
{
    struct _xpc_object_s *dict = message;

    if (dict == NULL || dict->type != &_xpc_type_dictionary) {
        return;
    }
    if ((dict->message_flags & XPC_MSG_FLAG_REPLY) != 0) {
        (void)connection_transmit(dict->reply_connection, message, dict->reply_message_id,
                                  XPC_MSG_FLAG_REPLY);
        return;
    }
    if (connection_state(connection) != NULL) {
        (void)connection_transmit(connection, message, 0, 0);
    }
}

static uint64_t next_message_id(void)
{
    static volatile uint64_t counter = 0;

    return __atomic_add_fetch(&counter, 1, __ATOMIC_RELAXED);
}

/*
 * Registers the request, then sends it. When the message does not leave, the
 * request is answered with XPC_ERROR_CONNECTION_INVALID, by whoever takes it
 * off the connection first: here, or the thread that ended the connection.
 */
static void connection_request(xpc_connection_t connection, struct xpc_pending_reply *pending,
                               xpc_object_t message)
{
    struct xpc_connection_state *state = connection_state(connection);
    uint64_t message_id = next_message_id();
    bool usable = message != NULL && xpc_get_type(message) == XPC_TYPE_DICTIONARY;

    pending->message_id = message_id;
    pthread_mutex_lock(&state->lock);
    /* A thread that waits needs somebody to read the answer. */
    usable = usable && !state->cancelled && state->peer_port != MACH_PORT_NULL &&
             (pending->semaphore == NULL || state->is_peer || state->has_thread);
    if (usable) {
        pending->next = state->pending;
        state->pending = pending;
    }
    pthread_mutex_unlock(&state->lock);
    if (!usable) {
        pending_complete(pending, xpc_retain(XPC_ERROR_CONNECTION_INVALID));
        return;
    }
    /* From here on `pending` may already be gone. */
    if (!connection_transmit(connection, message, message_id, XPC_MSG_FLAG_REPLY_EXPECTED)) {
        pending = pending_take(state, message_id);
        if (pending != NULL) {
            pending_complete(pending, xpc_retain(XPC_ERROR_CONNECTION_INVALID));
        }
    }
}

void xpc_connection_send_message_with_reply(xpc_connection_t connection, xpc_object_t message,
                                            dispatch_queue_t reply_queue, xpc_handler_t handler)
{
    struct xpc_connection_state *state = connection_state(connection);
    struct xpc_pending_reply *pending;

    if (handler == NULL || state == NULL) {
        return;
    }
    pending = calloc(1, sizeof(*pending));
    if (pending == NULL) {
        return;
    }
    pending->handler = Block_copy(handler);
    pending->queue = reply_queue != NULL ? reply_queue : state->queue;
    dispatch_retain(pending->queue);
    connection_request(connection, pending, message);
}

xpc_object_t xpc_connection_send_message_with_reply_sync(xpc_connection_t connection,
                                                         xpc_object_t message)
{
    struct xpc_pending_reply *pending;
    xpc_object_t reply;

    if (connection_state(connection) == NULL) {
        return xpc_retain(XPC_ERROR_CONNECTION_INVALID);
    }
    pending = calloc(1, sizeof(*pending));
    if (pending == NULL) {
        return xpc_retain(XPC_ERROR_CONNECTION_INVALID);
    }
    pending->semaphore = dispatch_semaphore_create(0);
    if (pending->semaphore == NULL) {
        free(pending);
        return xpc_retain(XPC_ERROR_CONNECTION_INVALID);
    }
    connection_request(connection, pending, message);
    dispatch_semaphore_wait(pending->semaphore, DISPATCH_TIME_FOREVER);
    reply = pending->reply;
    dispatch_release(pending->semaphore);
    free(pending);
    return reply;
}

void xpc_connection_send_barrier(xpc_connection_t connection, dispatch_block_t barrier)
{
    struct xpc_connection_state *state = connection_state(connection);

    if (state == NULL || barrier == NULL) {
        return;
    }
    dispatch_async_f(state->queue, Block_copy(barrier), handler_invoke);
}

char *xpc_connection_copy_invalidation_reason(xpc_connection_t connection)
{
    struct xpc_connection_state *state = connection_state(connection);
    char *reason = NULL;

    if (state == NULL) {
        return NULL;
    }
    pthread_mutex_lock(&state->lock);
    if (state->invalidation_reason != NULL) {
        reason = xpc_strdup(state->invalidation_reason);
    }
    pthread_mutex_unlock(&state->lock);
    return reason;
}

/* The last reference is gone: no thread, queued work or peer list has one. */
void xpc_connection_dispose(xpc_object_t object)
{
    struct _xpc_object_s *o = object;
    struct xpc_connection_state *state = o->u.connection;

    if (state == NULL) {
        return;
    }
    connection_close_inbox(state);
    if (state->retired_port != MACH_PORT_NULL) {
        mach_port_deallocate(mach_task_self(), state->retired_port);
    }
    if (state->peer_port != MACH_PORT_NULL) {
        mach_port_deallocate(mach_task_self(), state->peer_port);
    }
    message_list_free(state->queue_head);
    pending_list_fail(state->pending);
    if (state->handler != NULL) {
        Block_release(state->handler);
    }
    if (state->finalizer != NULL) {
        state->finalizer(state->context);
    }
    dispatch_release(state->queue);
    free(state->name);
    free(state->invalidation_reason);
    free(state->peers);
    pthread_mutex_destroy(&state->lock);
    free(state);
    o->u.connection = NULL;
}
