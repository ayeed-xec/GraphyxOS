// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include <errno.h>
#include <unistd.h>

#include "internal.h"

#define XPC_RECEIVE_POLL_MS 50
#define XPC_MESSAGE_ID 0x58504331u
#define XPC_MAX_RECEIVED_PORTS 32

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

struct xpc_connection_state {
    pthread_mutex_t lock;
    mach_port_t port;
    mach_port_t send_port;
    mach_port_t peer_port;
    pthread_t thread;
    int has_thread;
    int cancelled;
    int active;
    int suspended;
    int is_listener;
    char *name;
    pid_t pid;
    uid_t euid;
    gid_t egid;
    xpc_handler_t handler;
    dispatch_queue_t target_queue;
    void *context;
    xpc_finalizer_t finalizer;
    struct xpc_conn_message *queue_head;
    struct xpc_conn_message *queue_tail;
    struct xpc_pending_reply *pending;
    xpc_object_t listener;
    xpc_connection_t *peers;
    size_t peer_count;
    size_t peer_capacity;
    char *invalidation_reason;
};

struct xpc_delivery {
    xpc_handler_t handler;
    xpc_object_t event;
};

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

static void delivery_send(xpc_handler_t handler, xpc_object_t event, dispatch_queue_t queue)
{
    if (handler == NULL) {
        xpc_release(event);
        return;
    }
    if (event == NULL) {
        Block_release(handler);
        return;
    }
    if (queue == NULL) {
        handler(event);
        xpc_release(event);
        Block_release(handler);
        return;
    }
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

static void close_receive_port(mach_port_t port)
{
    if (port == MACH_PORT_NULL) {
        return;
    }
    mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_SEND, -1);
    mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1);
}

static xpc_connection_t connection_alloc(dispatch_queue_t target_queue, int is_listener)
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
    pthread_mutex_init(&state->lock, NULL);
    state->port = MACH_PORT_NULL;
    state->send_port = MACH_PORT_NULL;
    state->peer_port = MACH_PORT_NULL;
    state->is_listener = is_listener;
    state->suspended = 1;
    state->pid = getpid();
    state->euid = geteuid();
    state->egid = getegid();
    if (target_queue != NULL) {
        dispatch_retain(target_queue);
        state->target_queue = target_queue;
    }
    object->u.connection = state;
    return object;
}

static int connection_open_inbox(struct xpc_connection_state *state)
{
    mach_port_t port = MACH_PORT_NULL;
    kern_return_t kr;

    kr = mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port);
    if (kr != KERN_SUCCESS) {
        return -1;
    }
    kr = mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND);
    if (kr != KERN_SUCCESS) {
        close_receive_port(port);
        return -1;
    }
    state->port = port;
    state->send_port = port;
    return 0;
}

static void connection_flush(xpc_connection_t connection)
{
    struct xpc_connection_state *state = connection_state(connection);

    if (state == NULL) {
        return;
    }
    for (;;) {
        struct xpc_conn_message *queued;
        xpc_handler_t handler;
        dispatch_queue_t queue = NULL;

        pthread_mutex_lock(&state->lock);
        if (!state->active || state->handler == NULL || state->cancelled ||
            state->queue_head == NULL) {
            pthread_mutex_unlock(&state->lock);
            break;
        }
        queued = state->queue_head;
        state->queue_head = queued->next;
        if (state->queue_head == NULL) {
            state->queue_tail = NULL;
        }
        handler = Block_copy(state->handler);
        if (state->target_queue != NULL) {
            dispatch_retain(state->target_queue);
            queue = state->target_queue;
        }
        pthread_mutex_unlock(&state->lock);

        delivery_send(handler, queued->message, queue);
        if (queue != NULL) {
            dispatch_release(queue);
        }
        free(queued);
    }
}

static void connection_enqueue(xpc_connection_t connection, xpc_object_t event)
{
    struct xpc_connection_state *state = connection_state(connection);
    struct xpc_conn_message *queued;

    if (state == NULL) {
        xpc_release(event);
        return;
    }
    queued = malloc(sizeof(*queued));
    if (queued == NULL) {
        xpc_release(event);
        return;
    }
    queued->message = event;
    queued->next = NULL;
    pthread_mutex_lock(&state->lock);
    if (state->queue_tail != NULL) {
        state->queue_tail->next = queued;
    }
    else {
        state->queue_head = queued;
    }
    state->queue_tail = queued;
    pthread_mutex_unlock(&state->lock);
    connection_flush(connection);
}

static mach_msg_return_t mach_send(mach_port_t remote, mach_port_t reply, const mach_port_t *ports,
                                   size_t port_count, const void *payload, size_t payload_length)
{
    mach_msg_return_t kr;
    mach_msg_header_t *header;
    mach_msg_option_t local_disposition = reply != MACH_PORT_NULL ? MACH_MSG_TYPE_COPY_SEND : 0;
    size_t total;

    if (remote == MACH_PORT_NULL) {
        return MACH_SEND_INVALID_DEST;
    }
    if (port_count == 0) {
        unsigned char *buffer;

        total = (sizeof(mach_msg_header_t) + payload_length + 7) & ~(size_t)7;
        buffer = calloc(1, total);
        if (buffer == NULL) {
            return MACH_SEND_NO_BUFFER;
        }
        header = (mach_msg_header_t *)buffer;
        header->msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, local_disposition);
        header->msgh_size = (mach_msg_size_t)total;
        header->msgh_remote_port = remote;
        header->msgh_local_port = reply;
        header->msgh_id = XPC_MESSAGE_ID;
        memcpy(buffer + sizeof(mach_msg_header_t), payload, payload_length);
        kr = mach_msg(header, MACH_SEND_MSG, (mach_msg_size_t)total, 0, MACH_PORT_NULL,
                      MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
        free(buffer);
        return kr;
    }
    unsigned char *buffer;
    mach_msg_body_t *body;
    unsigned char *descriptors;
    mach_msg_ool_descriptor_t ool;
    size_t raw_size = sizeof(mach_msg_header_t) + sizeof(mach_msg_body_t) +
                      sizeof(mach_msg_ool_descriptor_t) +
                      port_count * sizeof(mach_msg_port_descriptor_t);

    total = (raw_size + 7) & ~(size_t)7;
    buffer = calloc(1, total);
    if (buffer == NULL) {
        return MACH_SEND_NO_BUFFER;
    }
    header = (mach_msg_header_t *)buffer;
    header->msgh_bits =
        MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, local_disposition) | MACH_MSGH_BITS_COMPLEX;
    header->msgh_size = (mach_msg_size_t)total;
    header->msgh_remote_port = remote;
    header->msgh_local_port = reply;
    header->msgh_id = XPC_MESSAGE_ID;
    body = (mach_msg_body_t *)(header + 1);
    body->msgh_descriptor_count = 1 + (mach_msg_size_t)port_count;
    descriptors = (unsigned char *)(body + 1);
    memset(&ool, 0, sizeof(ool));
    ool.address = (void *)payload;
    ool.size = (mach_msg_size_t)payload_length;
    ool.deallocate = FALSE;
    ool.copy = MACH_MSG_VIRTUAL_COPY;
    ool.type = MACH_MSG_OOL_DESCRIPTOR;
    memcpy(descriptors, &ool, sizeof(ool));
    descriptors += sizeof(ool);
    for (size_t i = 0; i < port_count; i++) {
        mach_msg_port_descriptor_t port;
        memset(&port, 0, sizeof(port));
        port.name = ports[i];
        port.disposition = MACH_MSG_TYPE_COPY_SEND;
        port.type = MACH_MSG_PORT_DESCRIPTOR;
        memcpy(descriptors, &port, sizeof(port));
        descriptors += sizeof(port);
    }
    kr = mach_msg(header, MACH_SEND_MSG, (mach_msg_size_t)total, 0, MACH_PORT_NULL,
                  MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
    free(buffer);
    return kr;
}

void xpc_connection_send_internal(xpc_connection_t connection, xpc_object_t message,
                                  uint64_t message_id, uint32_t flags)
{
    struct xpc_connection_state *state = connection_state(connection);
    struct xpc_serialized serialized;
    mach_port_t remote;
    mach_port_t reply;

    if (state == NULL) {
        return;
    }
    pthread_mutex_lock(&state->lock);
    if (state->cancelled) {
        pthread_mutex_unlock(&state->lock);
        return;
    }
    remote = state->peer_port;
    reply = state->send_port;
    pthread_mutex_unlock(&state->lock);
    if (remote == MACH_PORT_NULL) {
        return;
    }
    if (!xpc_serialize(message, message_id, flags, &serialized)) {
        return;
    }
    mach_send(remote, reply, serialized.ports, serialized.port_count, serialized.data,
              serialized.length);
    xpc_serialized_dispose(&serialized);
}

static void pending_dispose(struct xpc_pending_reply *pending)
{
    if (pending->handler != NULL) {
        Block_release(pending->handler);
    }
    if (pending->queue != NULL) {
        dispatch_release(pending->queue);
    }
    if (pending->semaphore != NULL) {
        dispatch_release(pending->semaphore);
    }
    free(pending);
}

static void connection_fail_requests(struct xpc_pending_reply *pending)
{
    while (pending != NULL) {
        struct xpc_pending_reply *next = pending->next;
        if (pending->semaphore != NULL) {
            pending->reply = xpc_retain(XPC_ERROR_CONNECTION_INVALID);
            dispatch_semaphore_signal(pending->semaphore);
        }
        else {
            delivery_send(pending->handler, xpc_retain(XPC_ERROR_CONNECTION_INVALID),
                          pending->queue);
            pending->handler = NULL;
            pending->queue = NULL;
            pending_dispose(pending);
        }
        pending = next;
    }
}

static uint64_t connection_process_message(xpc_connection_t connection, mach_msg_header_t *header,
                                           unsigned char *buffer)
{
    struct xpc_connection_state *state = connection_state(connection);
    mach_port_t sender_right = header->msgh_remote_port;
    mach_port_t ports[XPC_MAX_RECEIVED_PORTS];
    size_t port_count = 0;
    const unsigned char *payload = NULL;
    size_t payload_length = 0;
    unsigned char *ool_address = NULL;
    struct xpc_wire_header wire;
    xpc_object_t message = NULL;
    uint64_t message_id = 0;
    uint32_t flags = 0;

    if ((header->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0) {
        if (header->msgh_size > sizeof(mach_msg_header_t)) {
            payload = buffer + sizeof(mach_msg_header_t);
            payload_length = header->msgh_size - sizeof(mach_msg_header_t);
        }
    }
    else {
        uint32_t descriptor_count = 0;
        size_t offset = sizeof(mach_msg_header_t);
        memcpy(&descriptor_count, buffer + offset, sizeof(descriptor_count));
        offset += sizeof(mach_msg_body_t);
        for (uint32_t i = 0; i < descriptor_count; i++) {
            if (offset + 12 > header->msgh_size) {
                break;
            }
            uint8_t type = buffer[offset + 11];
            if (type == MACH_MSG_OOL_DESCRIPTOR) {
                mach_msg_ool_descriptor_t ool;
                if (offset + sizeof(ool) > header->msgh_size) {
                    break;
                }
                memcpy(&ool, buffer + offset, sizeof(ool));
                ool_address = ool.address;
                payload = ool.address;
                payload_length = ool.size;
                offset += sizeof(ool);
            }
            else if (type == MACH_MSG_PORT_DESCRIPTOR) {
                mach_msg_port_descriptor_t port;
                memcpy(&port, buffer + offset, sizeof(port));
                if (port_count < XPC_MAX_RECEIVED_PORTS) {
                    ports[port_count++] = port.name;
                }
                else if (port.name != MACH_PORT_NULL) {
                    mach_port_deallocate(mach_task_self(), port.name);
                }
                offset += sizeof(port);
            }
            else {
                break;
            }
        }
    }
    if (payload != NULL && payload_length >= sizeof(wire)) {
        memcpy(&wire, payload, sizeof(wire));
        if (wire.magic == XPC_WIRE_MAGIC && wire.version == XPC_WIRE_VERSION &&
            wire.port_count == port_count && wire.body_length <= payload_length - sizeof(wire)) {
            message = xpc_deserialize(payload + sizeof(wire), wire.body_length, ports, port_count);
            message_id = wire.message_id;
            flags = wire.flags;
        }
    }
    if (ool_address != NULL) {
        vm_deallocate(mach_task_self(), (vm_address_t)ool_address, payload_length);
    }
    for (size_t i = 0; i < port_count; i++) {
        if (ports[i] != MACH_PORT_NULL) {
            mach_port_deallocate(mach_task_self(), ports[i]);
        }
    }
    if (message == NULL) {
        if (sender_right != MACH_PORT_NULL) {
            mach_port_deallocate(mach_task_self(), sender_right);
        }
        return 0;
    }
    if (state->is_listener) {
        xpc_connection_t peer = NULL;

        pthread_mutex_lock(&state->lock);
        for (size_t i = 0; i < state->peer_count; i++) {
            struct xpc_connection_state *peer_state =
                ((struct _xpc_object_s *)state->peers[i])->u.connection;
            if (peer_state->peer_port == sender_right) {
                peer = state->peers[i];
                break;
            }
        }
        if (peer != NULL) {
            xpc_retain(peer);
            pthread_mutex_unlock(&state->lock);
            mach_port_deallocate(mach_task_self(), sender_right);
        }
        else {
            pthread_mutex_unlock(&state->lock);
            peer = connection_alloc(NULL, 0);
            if (peer == NULL) {
                mach_port_deallocate(mach_task_self(), sender_right);
                xpc_release(message);
                return 0;
            }
            struct xpc_connection_state *peer_state = ((struct _xpc_object_s *)peer)->u.connection;
            peer_state->peer_port = sender_right;
            peer_state->pid = wire.pid;
            peer_state->euid = wire.euid;
            peer_state->egid = wire.egid;
            peer_state->listener = xpc_retain(connection);
            pthread_mutex_lock(&state->lock);
            if (state->cancelled) {
                pthread_mutex_unlock(&state->lock);
                xpc_release(peer);
                xpc_release(message);
                return 0;
            }
            if (state->peer_count == state->peer_capacity) {
                size_t capacity = state->peer_capacity ? state->peer_capacity * 2 : 8;
                xpc_connection_t *peers = realloc(state->peers, capacity * sizeof(*peers));
                if (peers == NULL) {
                    pthread_mutex_unlock(&state->lock);
                    xpc_release(peer);
                    xpc_release(message);
                    return 0;
                }
                state->peers = peers;
                state->peer_capacity = capacity;
            }
            xpc_retain(peer);
            state->peers[state->peer_count++] = peer;
            pthread_mutex_unlock(&state->lock);
            connection_enqueue(connection, xpc_retain(peer));
        }
        ((struct _xpc_object_s *)message)->reply_connection = xpc_retain(peer);
        ((struct _xpc_object_s *)message)->reply_message_id =
            (flags & XPC_MSG_FLAG_REPLY_EXPECTED) ? message_id : 0;
        connection_enqueue(peer, message);
        xpc_release(peer);
        return 0;
    }
    if (sender_right != MACH_PORT_NULL) {
        mach_port_deallocate(mach_task_self(), sender_right);
    }
    if (message_id != 0) {
        struct xpc_pending_reply *pending = NULL;
        pthread_mutex_lock(&state->lock);
        struct xpc_pending_reply **cursor = &state->pending;
        while (*cursor != NULL) {
            if ((*cursor)->message_id == message_id) {
                pending = *cursor;
                *cursor = pending->next;
                pending->next = NULL;
                break;
            }
            cursor = &(*cursor)->next;
        }
        pthread_mutex_unlock(&state->lock);
        if (pending != NULL) {
            if (pending->semaphore != NULL) {
                pending->reply = message;
                dispatch_semaphore_signal(pending->semaphore);
                return 0;
            }
            delivery_send(pending->handler, message, pending->queue);
            pending_dispose(pending);
            return 0;
        }
    }
    pthread_mutex_lock(&state->lock);
    state->pid = wire.pid;
    state->euid = wire.euid;
    state->egid = wire.egid;
    pthread_mutex_unlock(&state->lock);
    ((struct _xpc_object_s *)message)->reply_connection = xpc_retain(connection);
    ((struct _xpc_object_s *)message)->reply_message_id =
        (flags & XPC_MSG_FLAG_REPLY_EXPECTED) ? message_id : 0;
    connection_enqueue(connection, message);
    return 0;
}

static void *connection_thread(void *argument)
{
    xpc_connection_t connection = argument;
    struct xpc_connection_state *state = connection_state(connection);
    unsigned char buffer[8192] __attribute__((aligned(8)));

    for (;;) {
        mach_msg_return_t kr;
        mach_msg_header_t *header;
        int cancelled;
        mach_port_t port;

        pthread_mutex_lock(&state->lock);
        cancelled = state->cancelled;
        port = state->port;
        pthread_mutex_unlock(&state->lock);
        if (cancelled || port == MACH_PORT_NULL) {
            break;
        }
        memset(buffer, 0, sizeof(buffer));
        header = (mach_msg_header_t *)buffer;
        header->msgh_size = sizeof(buffer);
        kr = mach_msg(header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(buffer), port,
                      XPC_RECEIVE_POLL_MS, MACH_PORT_NULL);
        if (kr == MACH_RCV_TIMED_OUT || kr == MACH_RCV_INTERRUPTED) {
            continue;
        }
        if (kr != MACH_MSG_SUCCESS) {
            break;
        }
        connection_process_message(connection, header, buffer);
    }
    pthread_mutex_lock(&state->lock);
    mach_port_t own_port = state->port;
    state->port = MACH_PORT_NULL;
    state->send_port = MACH_PORT_NULL;
    pthread_mutex_unlock(&state->lock);
    close_receive_port(own_port);
    xpc_release(connection);
    return NULL;
}

static void connection_start(xpc_connection_t connection)
{
    struct xpc_connection_state *state = connection_state(connection);

    pthread_mutex_lock(&state->lock);
    if (!state->active && !state->cancelled) {
        state->active = 1;
        if (state->port != MACH_PORT_NULL && !state->has_thread) {
            state->has_thread = 1;
            xpc_retain(connection);
            if (pthread_create(&state->thread, NULL, connection_thread, connection) != 0) {
                state->has_thread = 0;
                xpc_release(connection);
            }
            else {
                pthread_detach(state->thread);
            }
        }
    }
    pthread_mutex_unlock(&state->lock);
    connection_flush(connection);
}

xpc_connection_t xpc_connection_create(const char *name, dispatch_queue_t target_queue)
{
    xpc_connection_t connection;
    struct xpc_connection_state *state;

    if (name != NULL) {
        return NULL;
    }
    connection = connection_alloc(target_queue, 1);
    if (connection == NULL) {
        return NULL;
    }
    state = connection_state(connection);
    if (connection_open_inbox(state) != 0) {
        xpc_release(connection);
        return NULL;
    }
    return connection;
}

xpc_connection_t xpc_connection_create_from_endpoint(xpc_endpoint_t endpoint)
{
    struct _xpc_object_s *endpoint_object = endpoint;
    xpc_connection_t connection;
    struct xpc_connection_state *state;

    if (endpoint_object == NULL || endpoint_object->type != &_xpc_type_endpoint ||
        endpoint_object->u.endpoint.port == MACH_PORT_NULL) {
        return NULL;
    }
    connection = connection_alloc(NULL, 0);
    if (connection == NULL) {
        return NULL;
    }
    state = connection_state(connection);
    if (connection_open_inbox(state) != 0) {
        xpc_release(connection);
        return NULL;
    }
    if (mach_port_mod_refs(mach_task_self(), endpoint_object->u.endpoint.port, MACH_PORT_RIGHT_SEND,
                           1) != KERN_SUCCESS) {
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
    mach_port_t port;

    if (state == NULL || !state->is_listener) {
        return NULL;
    }
    pthread_mutex_lock(&state->lock);
    port = state->port;
    pthread_mutex_unlock(&state->lock);
    if (port == MACH_PORT_NULL) {
        return NULL;
    }
    if (mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_SEND, 1) != KERN_SUCCESS) {
        return NULL;
    }
    endpoint = xpc_object_alloc(&_xpc_type_endpoint);
    if (endpoint == NULL) {
        mach_port_deallocate(mach_task_self(), port);
        return NULL;
    }
    endpoint->u.endpoint.port = port;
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
        return 0;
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
        return 0;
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
    old = state->handler;
    state->handler = copy;
    pthread_mutex_unlock(&state->lock);
    if (old != NULL) {
        Block_release(old);
    }
    connection_flush(connection);
}

void xpc_connection_set_target_queue(xpc_connection_t connection, dispatch_queue_t target_queue)
{
    struct xpc_connection_state *state = connection_state(connection);
    dispatch_queue_t old = NULL;

    if (state == NULL) {
        return;
    }
    if (target_queue != NULL) {
        dispatch_retain(target_queue);
    }
    pthread_mutex_lock(&state->lock);
    old = state->target_queue;
    state->target_queue = target_queue;
    pthread_mutex_unlock(&state->lock);
    if (old != NULL) {
        dispatch_release(old);
    }
    connection_flush(connection);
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

    if (state == NULL) {
        return;
    }
    pthread_mutex_lock(&state->lock);
    if (state->suspended > 0) {
        state->suspended--;
    }
    int start = state->suspended == 0 && !state->active && !state->cancelled;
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
    struct xpc_connection_state *state = connection_state(connection);
    xpc_handler_t handler = NULL;
    dispatch_queue_t queue = NULL;
    xpc_connection_t *peers = NULL;
    size_t peer_count = 0;

    if (state == NULL) {
        return;
    }
    pthread_mutex_lock(&state->lock);
    if (state->cancelled) {
        pthread_mutex_unlock(&state->lock);
        return;
    }
    state->cancelled = 1;
    state->invalidation_reason = xpc_strdup("Connection invalid");
    if (state->handler != NULL && state->active) {
        handler = Block_copy(state->handler);
        if (state->target_queue != NULL) {
            dispatch_retain(state->target_queue);
            queue = state->target_queue;
        }
    }
    if (state->is_listener && state->peer_count > 0) {
        peer_count = state->peer_count;
        peers = malloc(peer_count * sizeof(*peers));
        if (peers != NULL) {
            for (size_t i = 0; i < peer_count; i++) {
                peers[i] = xpc_retain(state->peers[i]);
            }
        }
        else {
            peer_count = 0;
        }
    }
    struct xpc_pending_reply *pending = state->pending;
    state->pending = NULL;
    pthread_mutex_unlock(&state->lock);

    connection_fail_requests(pending);
    if (handler != NULL) {
        delivery_send(handler, xpc_retain(XPC_ERROR_CONNECTION_INVALID), queue);
        if (queue != NULL) {
            dispatch_release(queue);
        }
    }
    for (size_t i = 0; i < peer_count; i++) {
        xpc_connection_cancel(peers[i]);
        xpc_release(peers[i]);
    }
    free(peers);
}

void xpc_connection_send_message(xpc_connection_t connection, xpc_object_t message)
{
    struct _xpc_object_s *dict = message;

    if (dict != NULL && dict->type == &_xpc_type_dictionary && dict->reply_connection != NULL) {
        xpc_connection_send_internal(dict->reply_connection, message, dict->reply_message_id, 0);
        return;
    }
    xpc_connection_send_internal(connection, message, 0, 0);
}

static void connection_reply_invalid(dispatch_queue_t reply_queue, xpc_handler_t handler)
{
    if (handler == NULL) {
        return;
    }
    xpc_handler_t copy = Block_copy(handler);
    dispatch_queue_t queue = NULL;

    if (reply_queue != NULL) {
        dispatch_retain(reply_queue);
        queue = reply_queue;
    }
    delivery_send(copy, xpc_retain(XPC_ERROR_CONNECTION_INVALID), queue);
    if (queue != NULL) {
        dispatch_release(queue);
    }
}

static uint64_t next_message_id(void)
{
    static volatile uint64_t counter = 0;

    return __atomic_add_fetch(&counter, 1, __ATOMIC_RELAXED);
}

static int connection_queue_request(xpc_connection_t connection, struct xpc_pending_reply *pending)
{
    struct xpc_connection_state *state = connection_state(connection);

    if (state == NULL) {
        return -1;
    }
    pthread_mutex_lock(&state->lock);
    if (state->cancelled || state->peer_port == MACH_PORT_NULL) {
        pthread_mutex_unlock(&state->lock);
        return -1;
    }
    pending->next = state->pending;
    state->pending = pending;
    pthread_mutex_unlock(&state->lock);
    return 0;
}

void xpc_connection_send_message_with_reply(xpc_connection_t connection, xpc_object_t message,
                                            dispatch_queue_t reply_queue, xpc_handler_t handler)
{
    struct xpc_pending_reply *pending;

    if (handler == NULL || connection_state(connection) == NULL) {
        return;
    }
    pending = calloc(1, sizeof(*pending));
    if (pending == NULL) {
        return;
    }
    pending->message_id = next_message_id();
    pending->handler = Block_copy(handler);
    if (reply_queue != NULL) {
        dispatch_retain(reply_queue);
        pending->queue = reply_queue;
    }
    if (connection_queue_request(connection, pending) != 0) {
        pending->handler = NULL;
        pending->queue = NULL;
        pending_dispose(pending);
        connection_reply_invalid(reply_queue, handler);
        return;
    }
    xpc_connection_send_internal(connection, message, pending->message_id,
                                 XPC_MSG_FLAG_REPLY_EXPECTED);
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
        return NULL;
    }
    pending->message_id = next_message_id();
    pending->semaphore = dispatch_semaphore_create(0);
    if (pending->semaphore == NULL) {
        free(pending);
        return NULL;
    }
    if (connection_queue_request(connection, pending) != 0) {
        dispatch_semaphore_t semaphore = pending->semaphore;
        free(pending);
        dispatch_release(semaphore);
        return xpc_retain(XPC_ERROR_CONNECTION_INVALID);
    }
    xpc_connection_send_internal(connection, message, pending->message_id,
                                 XPC_MSG_FLAG_REPLY_EXPECTED);
    dispatch_semaphore_wait(pending->semaphore, DISPATCH_TIME_FOREVER);
    reply = pending->reply;
    dispatch_release(pending->semaphore);
    free(pending);
    return reply;
}

void xpc_connection_send_barrier(xpc_connection_t connection, dispatch_block_t barrier)
{
    struct xpc_connection_state *state = connection_state(connection);
    dispatch_queue_t queue = NULL;

    if (state == NULL || barrier == NULL) {
        return;
    }
    pthread_mutex_lock(&state->lock);
    if (state->target_queue != NULL) {
        dispatch_retain(state->target_queue);
        queue = state->target_queue;
    }
    pthread_mutex_unlock(&state->lock);
    if (queue == NULL) {
        barrier();
        return;
    }
    dispatch_async_f(queue, Block_copy(barrier), handler_invoke);
    dispatch_release(queue);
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

void xpc_connection_dispose(xpc_object_t object)
{
    struct _xpc_object_s *o = object;
    struct xpc_connection_state *state = o->u.connection;
    xpc_connection_t listener;
    mach_port_t port;

    if (state == NULL) {
        return;
    }
    port = state->port;
    state->port = MACH_PORT_NULL;
    state->send_port = MACH_PORT_NULL;
    if (port != MACH_PORT_NULL) {
        close_receive_port(port);
    }
    if (state->peer_port != MACH_PORT_NULL) {
        mach_port_deallocate(mach_task_self(), state->peer_port);
        state->peer_port = MACH_PORT_NULL;
    }
    while (state->queue_head != NULL) {
        struct xpc_conn_message *queued = state->queue_head;
        state->queue_head = queued->next;
        xpc_release(queued->message);
        free(queued);
    }
    if (state->handler != NULL) {
        Block_release(state->handler);
    }
    if (state->target_queue != NULL) {
        dispatch_release(state->target_queue);
    }
    if (state->finalizer != NULL) {
        state->finalizer(state->context);
    }
    free(state->name);
    free(state->invalidation_reason);
    listener = state->listener;
    if (listener != NULL) {
        struct xpc_connection_state *listener_state =
            ((struct _xpc_object_s *)listener)->u.connection;
        pthread_mutex_lock(&listener_state->lock);
        for (size_t i = 0; i < listener_state->peer_count; i++) {
            if (listener_state->peers[i] == object) {
                memmove(&listener_state->peers[i], &listener_state->peers[i + 1],
                        (listener_state->peer_count - i - 1) * sizeof(listener_state->peers[0]));
                listener_state->peer_count--;
                break;
            }
        }
        pthread_mutex_unlock(&listener_state->lock);
    }
    free(state->peers);
    pthread_mutex_destroy(&state->lock);
    free(state);
    o->u.connection = NULL;
    if (listener != NULL) {
        xpc_release(listener);
    }
}
