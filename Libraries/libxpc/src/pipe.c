// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * Pipes: a request and its answer in the calling thread, with no queue, no
 * thread and no inbox. The answer comes back on the thread's own reply port,
 * the only kind the kernel lets a platform program use for this.
 */

#include <bootstrap_priv.h>
#include <mach/notify.h>
#include <xpc/private.h>

#include "message.h"

extern mach_port_t mig_get_reply_port(void);
extern void mig_dealloc_reply_port(mach_port_t port);

struct xpc_pipe_state {
    pthread_mutex_t lock;
    /* MACH_PORT_NULL once the pipe is invalid. */
    mach_port_t port;
    bool inside; /* XPC_PIPE_INSIDE */
};

static struct xpc_pipe_state *pipe_state(xpc_pipe_t pipe)
{
    struct _xpc_object_s *object = pipe;

    if (object == NULL || object->type != &xpc_type_pipe || xpc_object_is_foreign(object)) {
        return NULL;
    }
    return object->u.pipe;
}

/* A pipe without a port yet. */
static struct _xpc_object_s *pipe_alloc(uint64_t flags)
{
    struct _xpc_object_s *pipe = xpc_object_alloc(&xpc_type_pipe);
    struct xpc_pipe_state *state = calloc(1, sizeof(*state));

    if (pipe == NULL || state == NULL) {
        free(pipe);
        free(state);
        return NULL;
    }
    pthread_mutex_init(&state->lock, NULL);
    state->inside = (flags & XPC_PIPE_INSIDE) != 0;
    pipe->u.pipe = state;
    return pipe;
}

xpc_pipe_t xpc_pipe_create_from_port(mach_port_t port, uint64_t flags)
{
    struct _xpc_object_s *pipe = MACH_PORT_VALID(port) ? pipe_alloc(flags) : NULL;

    if (pipe == NULL) {
        return NULL;
    }
    if (mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_SEND, 1) != KERN_SUCCESS) {
        xpc_release(pipe);
        return NULL;
    }
    pipe->u.pipe->port = port;
    return pipe;
}

xpc_pipe_t xpc_pipe_create(const char *name, uint64_t flags)
{
    struct _xpc_object_s *pipe = name != NULL ? pipe_alloc(flags) : NULL;

    if (pipe == NULL) {
        return NULL;
    }
    /* XPC_PIPE_PROPAGATE_QOS and XPC_PIPE_USE_SYNC_IPC_OVERRIDE ask for what
     * the kernel does for every message with a reply port. */
    if (bootstrap_look_up2(bootstrap_port, name, &pipe->u.pipe->port, 0,
                           (flags & XPC_PIPE_PRIVILEGED) != 0 ? BOOTSTRAP_PRIVILEGED_SERVER : 0) !=
        KERN_SUCCESS) {
        xpc_release(pipe);
        return NULL;
    }
    return pipe;
}

void xpc_pipe_invalidate(xpc_pipe_t pipe)
{
    struct xpc_pipe_state *state = pipe_state(pipe);
    mach_port_t port;

    if (state == NULL) {
        return;
    }
    pthread_mutex_lock(&state->lock);
    port = state->port;
    state->port = MACH_PORT_NULL;
    pthread_mutex_unlock(&state->lock);
    if (port != MACH_PORT_NULL) {
        mach_port_deallocate(mach_task_self(), port);
    }
}

void xpc_pipe_dispose(xpc_object_t object)
{
    struct xpc_pipe_state *state = ((struct _xpc_object_s *)object)->u.pipe;

    xpc_pipe_invalidate(object);
    if (!xpc_object_is_foreign(object)) {
        pthread_mutex_destroy(&state->lock);
    }
    free(state);
}

/* The answer in a received message, or NULL if it is not one. */
static xpc_object_t reply_decode(const mach_msg_header_t *header, const unsigned char *buffer)
{
    struct xpc_received received;
    xpc_object_t reply;

    if (header->msgh_id != (mach_msg_id_t)XPC_MESSAGE_ID ||
        !xpc_message_parse(header, buffer, &received) ||
        (received.wire.flags & XPC_MSG_FLAG_REPLY) == 0) {
        return NULL;
    }
    reply = xpc_deserialize(received.payload + sizeof(received.wire), received.wire.body_length,
                            received.ports, received.port_count);
    if (reply != NULL && xpc_get_type(reply) != XPC_TYPE_DICTIONARY) {
        xpc_release(reply);
        return NULL;
    }
    return reply;
}

/* One send and receive. `service` stays the caller's. */
static int pipe_exchange(mach_port_t service, const struct xpc_serialized *request,
                         xpc_object_t *reply)
{
    mach_port_t reply_port = mig_get_reply_port();
    unsigned char *buffer =
        xpc_message_build(service, reply_port, MACH_PORT_NULL, request, XPC_RECEIVE_BUFFER);
    mach_msg_header_t *header = (mach_msg_header_t *)(void *)buffer;
    mach_msg_return_t kr;
    int error = 0;

    if (buffer == NULL) {
        return ENOMEM;
    }
    kr = mach_msg(header, MACH_SEND_MSG | MACH_RCV_MSG, header->msgh_size, XPC_RECEIVE_BUFFER,
                  reply_port, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
    if (kr == MACH_SEND_INVALID_DEST) {
        error = EPIPE;
    }
    else if (kr != MACH_MSG_SUCCESS) {
        /* An answer may still come: no later request may take it for its own. */
        mig_dealloc_reply_port(reply_port);
        error = EIO;
    }
    else {
        if (header->msgh_id == MACH_NOTIFY_SEND_ONCE) {
            /* The service dropped the request, or ended with it. */
            error = EPIPE;
        }
        else {
            *reply = reply_decode(header, buffer);
            error = *reply != NULL ? 0 : EBADMSG;
        }
        mach_msg_destroy(header);
    }
    free(buffer);
    return error;
}

int xpc_pipe_routine(xpc_pipe_t pipe, xpc_object_t message, xpc_object_t *reply)
{
    struct xpc_pipe_state *state = pipe_state(pipe);
    struct xpc_serialized request;
    mach_port_t port;
    int error;

    if (reply == NULL) {
        return EINVAL;
    }
    *reply = NULL;
    if (message == NULL || xpc_get_type(message) != XPC_TYPE_DICTIONARY) {
        return EINVAL;
    }
    if (state == NULL) {
        return EPIPE;
    }
    if (!xpc_serialize(message, 0, XPC_MSG_FLAG_REPLY_EXPECTED, &request)) {
        return EINVAL;
    }
    /* A reference of our own, so that invalidating the pipe meanwhile cannot
     * turn the name into another right. */
    pthread_mutex_lock(&state->lock);
    port = state->port;
    if (port != MACH_PORT_NULL &&
        mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_SEND, 1) != KERN_SUCCESS) {
        port = MACH_PORT_NULL;
    }
    pthread_mutex_unlock(&state->lock);
    if (port == MACH_PORT_NULL) {
        xpc_serialized_dispose(&request);
        return EPIPE;
    }
    request.inside = state->inside;
    error = request.port_count > (state->inside ? 0 : XPC_MAX_PORTS)
                ? EINVAL
                : pipe_exchange(port, &request, reply);
    mach_port_deallocate(mach_task_self(), port);
    xpc_serialized_dispose(&request);
    return error;
}
