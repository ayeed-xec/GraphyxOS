// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <bootstrap_priv.h>
#include <mach/notify.h>
#include <unistd.h>

#include "internal.h"
#include "message.h"

#define XPC_RECEIVE_POLL_MS 50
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
    /* Its place among the connection's messages; UINT32_MAX until it is sent. */
    uint32_t order;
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
    /*
     * The two ends of a Mach service, whose port outlives the process that
     * serves it. Its client stays usable when that process ends: the event is
     * XPC_ERROR_CONNECTION_INTERRUPTED, and the next message goes to the next
     * process. Messages are counted the way the kernel counts the rights they
     * carry, so that a notice says which of them are lost.
     */
    int is_service;
    uint32_t sent;
    /* Messages up to this one belong to sessions that have ended. */
    uint32_t ended;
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

    if (object == NULL || object->type != &_xpc_type_connection || xpc_object_is_foreign(object)) {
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

/* Every message has one, so that a service can say which came first. */
static uint64_t next_message_id(void)
{
    static volatile uint64_t counter = 0;

    return __atomic_add_fetch(&counter, 1, __ATOMIC_RELAXED);
}

/* Notes a message about to leave, and its request if it is one. */
static void connection_count_sent(struct xpc_connection_state *state, uint64_t message_id)
{
    pthread_mutex_lock(&state->lock);
    state->sent++;
    for (struct xpc_pending_reply *pending = state->pending; message_id != 0 && pending != NULL;
         pending = pending->next) {
        if (pending->message_id == message_id) {
            pending->order = state->sent;
            break;
        }
    }
    pthread_mutex_unlock(&state->lock);
}

/* Sends one message; false when it did not leave. */
static bool connection_transmit(xpc_connection_t connection, xpc_object_t message,
                                uint64_t message_id, uint16_t flags)
{
    struct xpc_connection_state *state = connection_state(connection);
    struct xpc_serialized serialized;
    int closing = (flags & XPC_MSG_FLAG_CLOSE) != 0;
    int notice = closing || (flags & XPC_MSG_FLAG_SESSION) != 0;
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
    connection_count_sent(state, message_id);
    if (notice) {
        kr = xpc_message_send(remote, inbox, &serialized, 1);
    }
    else {
        kr = xpc_message_send(remote, inbox, &serialized,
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

static void pending_list_fail(struct xpc_pending_reply *pending, xpc_object_t error)
{
    while (pending != NULL) {
        struct xpc_pending_reply *next = pending->next;

        pending_complete(pending, xpc_retain(error));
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
    pending_list_fail(pending, XPC_ERROR_CONNECTION_INVALID);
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

/*
 * A session with a Mach service has ended. The connection goes on, without the
 * requests that session took: the first `ended` messages or, if `next_session`
 * is not 0, those older than the message it names. The handler hears of each
 * session's end once.
 */
static void connection_interrupt(xpc_connection_t connection, uint32_t ended, uint64_t next_session)
{
    struct xpc_connection_state *state = connection_state(connection);
    struct xpc_pending_reply *lost = NULL;
    struct xpc_pending_reply **cursor;
    bool heard;

    pthread_mutex_lock(&state->lock);
    heard = next_session == 0 && ended <= state->ended;
    if (ended > state->ended) {
        state->ended = ended;
    }
    state->has_token = 0;
    cursor = &state->pending;
    while (*cursor != NULL) {
        struct xpc_pending_reply *pending = *cursor;

        if (next_session != 0 ? pending->message_id < next_session : pending->order <= ended) {
            *cursor = pending->next;
            pending->next = lost;
            lost = pending;
        }
        else {
            cursor = &pending->next;
        }
    }
    pthread_mutex_unlock(&state->lock);
    pending_list_fail(lost, XPC_ERROR_CONNECTION_INTERRUPTED);
    if (!heard) {
        connection_enqueue(connection, xpc_retain(XPC_ERROR_CONNECTION_INTERRUPTED));
    }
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

/*
 * From the first message on, the other side holds the only rights to the inbox,
 * so the kernel reports when it closes, however it ends: once nobody has one
 * and `messages` of them have been sent.
 */
static kern_return_t connection_watch_inbox(struct xpc_connection_state *state,
                                            mach_port_mscount_t messages)
{
    mach_port_t previous = MACH_PORT_NULL;

    return mach_port_request_notification(mach_task_self(), state->port, MACH_NOTIFY_NO_SENDERS,
                                          messages, state->port, MACH_MSG_TYPE_MAKE_SEND_ONCE,
                                          &previous);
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
    else if (header->msgh_id == MACH_NOTIFY_NO_SENDERS && state->is_service &&
             !state->is_listener) {
        mach_port_mscount_t count = 0;
        size_t offset = offsetof(mach_no_senders_notification_t, not_count);

        if (header->msgh_size < offset + sizeof(count)) {
            return;
        }
        memcpy(&count, buffer + offset, sizeof(count));
        if (connection_watch_inbox(state, count + 1) != KERN_SUCCESS) {
            connection_invalidate(connection, XPC_CLOSED_BY_REMOTE);
            return;
        }
        connection_interrupt(connection, count, 0);
    }
    else if (header->msgh_id == MACH_NOTIFY_NO_SENDERS && !state->is_listener) {
        /* Nobody is left who could answer or send us anything. */
        connection_invalidate(connection, XPC_CLOSED_BY_REMOTE);
    }
}

/* A process of the service has taken the message `first` and those after it. */
static void connection_begin_session(xpc_connection_t connection, const audit_token_t *token,
                                     uint64_t first)
{
    struct xpc_connection_state *state = connection_state(connection);
    bool earlier;

    pthread_mutex_lock(&state->lock);
    earlier = state->has_token;
    pthread_mutex_unlock(&state->lock);
    if (earlier) {
        connection_interrupt(connection, 0, first);
    }
    (void)connection_admit(state, token);
}

/* Leaves in the message what it did not take, for mach_msg_destroy(). */
static void connection_process_message(xpc_connection_t connection, mach_msg_header_t *header,
                                       unsigned char *buffer, const audit_token_t *token)
{
    struct xpc_connection_state *state = connection_state(connection);
    struct xpc_received received;
    xpc_connection_t peer = NULL;
    xpc_object_t message;
    bool begins = false;

    if (token_is_kernel(token)) {
        connection_process_notification(connection, header, buffer);
        return;
    }
    if (header->msgh_id != (mach_msg_id_t)XPC_MESSAGE_ID ||
        !xpc_message_parse(header, buffer, &received)) {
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
        if (state->is_service && (received.wire.flags & XPC_MSG_FLAG_SESSION) != 0) {
            connection_begin_session(connection, token, received.wire.message_id);
            return;
        }
        if (!connection_admit(state, token)) {
            return;
        }
        if ((received.wire.flags & XPC_MSG_FLAG_CLOSE) != 0) {
            if (state->is_service) {
                uint32_t sent;

                pthread_mutex_lock(&state->lock);
                sent = state->sent;
                pthread_mutex_unlock(&state->lock);
                connection_interrupt(connection, sent, 0);
            }
            else {
                connection_invalidate(connection, XPC_CLOSED_BY_REMOTE);
            }
            return;
        }
        if ((received.wire.flags & XPC_MSG_FLAG_SESSION) != 0) {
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
        begins = true;
    }
    else {
        int cancelled;

        pthread_mutex_lock(&connection_state(peer)->lock);
        cancelled = connection_state(peer)->cancelled;
        pthread_mutex_unlock(&connection_state(peer)->lock);
        if (cancelled && state->is_service) {
            /* The client may go on: this message starts another session. */
            xpc_connection_t ended = listener_find_peer(state, header->msgh_remote_port, true);

            xpc_release(ended);
            xpc_release(peer);
            peer = listener_add_peer(connection, header->msgh_remote_port, token);
            header->msgh_remote_port = MACH_PORT_NULL;
            begins = true;
        }
        else if (cancelled) {
            /* It has not seen the first notice, or its inbox was full. */
            (void)connection_transmit(peer, NULL, 0, XPC_MSG_FLAG_CLOSE);
        }
    }
    if (peer == NULL) {
        xpc_release(message);
        return;
    }
    if (begins && state->is_service) {
        (void)connection_transmit(peer, NULL, received.wire.message_id, XPC_MSG_FLAG_SESSION);
    }
    connection_accept(peer, &received.wire, message);
    xpc_release(peer);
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
        sender = xpc_message_sender(header, buffer, &trailer);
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
        sender = xpc_message_sender(header, buffer, &trailer);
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
        return xpc_connection_create_mach_service(name, target_queue, 0);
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

/* The service's port: a listener takes over the receive right launchd holds
 * for the name, a client gets a send right to it. */
static kern_return_t connection_find_service(struct xpc_connection_state *state, uint64_t flags)
{
    mach_port_limits_t limits = {.mpl_qlimit = MACH_PORT_QLIMIT_LARGE};
    kern_return_t kr;

    if (!state->is_listener) {
        return bootstrap_look_up2(bootstrap_port, state->name, &state->peer_port, 0,
                                  (flags & XPC_CONNECTION_MACH_SERVICE_PRIVILEGED) != 0
                                      ? BOOTSTRAP_PRIVILEGED_SERVER
                                      : 0);
    }
    kr = bootstrap_check_in(bootstrap_port, state->name, &state->port);
    if (kr == KERN_SUCCESS) {
        (void)mach_port_set_attributes(mach_task_self(), state->port, MACH_PORT_LIMITS_INFO,
                                       (mach_port_info_t)&limits, MACH_PORT_LIMITS_INFO_COUNT);
    }
    return kr;
}

xpc_connection_t xpc_connection_create_mach_service(const char *name, dispatch_queue_t target_queue,
                                                    uint64_t flags)
{
    xpc_connection_t connection;
    struct xpc_connection_state *state;

    if (name == NULL) {
        return NULL;
    }
    connection = connection_alloc(target_queue);
    if (connection == NULL) {
        return NULL;
    }
    state = connection_state(connection);
    state->is_service = 1;
    state->is_listener = (flags & XPC_CONNECTION_MACH_SERVICE_LISTENER) != 0;
    state->name = xpc_strdup(name);
    if (state->name == NULL || (!state->is_listener && (connection_open_inbox(state) != 0 ||
                                                        connection_watch_inbox(state, 1) != 0))) {
        xpc_release(connection);
        return NULL;
    }
    if (connection_find_service(state, flags) != KERN_SUCCESS) {
        /* The handler hears of it when the connection is activated. */
        connection_invalidate(connection, XPC_CLOSED_BY_REMOTE);
    }
    return connection;
}

xpc_connection_t xpc_connection_create_from_endpoint(xpc_endpoint_t endpoint)
{
    struct _xpc_object_s *endpoint_object = endpoint;
    xpc_connection_t connection;
    struct xpc_connection_state *state;
    kern_return_t kr;

    if (endpoint_object == NULL || endpoint_object->type != &_xpc_type_endpoint ||
        xpc_object_is_foreign(endpoint_object) ||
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
    kr = connection_watch_inbox(state, 1);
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
        (void)connection_transmit(connection, message, next_message_id(), 0);
    }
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
    pending->order = UINT32_MAX;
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
    if (xpc_object_is_foreign(o)) {
        /* The parent's: its port names, queue and waiting threads mean nothing
         * in this process, so only the memory that names none is freed. */
        free(state->name);
        free(state->invalidation_reason);
        free(state->peers);
        free(state);
        o->u.connection = NULL;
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
    pending_list_fail(state->pending, XPC_ERROR_CONNECTION_INVALID);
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
