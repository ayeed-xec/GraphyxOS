// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// One port receives everything. The server has the only right to send to it, given to it in the
// CONNECT, so the kernel's word that there are no senders ends a connection whatever it was that
// ended it, comes behind the last message of it, and is what a new one waits for.

#include "ws_port_client.h"

#include <stdlib.h>
#include <string.h>

#include "../shared/ws_table.h"
#include "ws_port_message.h"

#define CLIENT_QUEUE 256u // messages of the server that wait in the kernel
#define RETRY_FIRST_NS UINT64_C(50000000)
#define RETRY_LAST_NS UINT64_C(5000000000)
#define AGAIN_NS UINT64_C(10000000)    // until what had no room is tried again
#define WORKED_NS UINT64_C(1000000000) // a connection READY for so long was a good one

enum state {
    STATE_IDLE,       // no connection, and nobody can send to us
    STATE_CONNECTING, // CONNECT is sent
    STATE_OPEN,
    STATE_ENDING, // we want no more of it; NO_SENDERS comes
    STATE_NEVER,  // the server speaks another version
};

struct unsent {
    struct ws_link link;
    mach_port_t memory; // a right of its own
    size_t length;
    uint8_t bytes[];
};

// What a run loop received while there was no room.
struct kept {
    struct ws_link link;
    size_t length;
    uint8_t bytes[];
};

struct ws_port_client {
    struct ws_port_client_config config;
    struct ws_client *logic;
    mach_port_t port;
    mach_port_t server; // while STATE_OPEN
    enum state state;
    enum ws_status status;
    bool full;            // the server's port is; SEND_POSSIBLE comes
    struct ws_link queue; // of struct unsent, only while `full`
    uint64_t retry_at;
    uint64_t retry_after; // the next pause, 0 for none
    uint64_t ready_at;    // when this connection became READY, or 0
    size_t held;          // bytes of a message in `in` that the client half had no room for
    const uint8_t *held_at;
    struct ws_link kept; // of struct kept: what came after that
    size_t kept_count;
    bool ended; // NO_SENDERS came after those
    uint64_t again_at;
    union ws_port_buffer in;
    union ws_port_buffer out;
};

// ---- sending ----

static void queue_clear(struct ws_port_client *c)
{
    while (!ws_list_empty(&c->queue)) {
        struct unsent *first = WS_LINK_OWNER(c->queue.next, struct unsent, link);
        ws_list_remove(&first->link);
        ws_port_release(first->memory);
        free(first);
    }
}

static void kept_remove(struct ws_port_client *c, struct kept *kept)
{
    ws_list_remove(&kept->link);
    c->kept_count--;
    free(kept);
}

// Lets the connection go. The client half hears of it with NO_SENDERS, and nothing before.
static void leave(struct ws_port_client *c)
{
    if (c->state != STATE_OPEN && c->state != STATE_CONNECTING)
        return;
    c->state = STATE_ENDING;
    c->full = false;
    c->held = 0;
    while (!ws_list_empty(&c->kept))
        kept_remove(c, WS_LINK_OWNER(c->kept.next, struct kept, link));
    queue_clear(c);
    ws_port_forget(c->server);
    c->server = MACH_PORT_NULL;
}

// `memory` is moved when the result is WS_SEND_OK.
static enum ws_send_result send_one(struct ws_port_client *c, const void *bytes, size_t length,
                                    mach_port_t memory)
{
    mach_msg_size_t size = ws_port_write(&c->out, c->server, bytes, length, memory);
    enum ws_send_result result = ws_port_send(&c->out.header, size);
    if (result != WS_SEND_OK) {
        ws_port_take_right(&c->out.header);
        mach_msg_destroy(&c->out.header);
    }
    return result;
}

static bool queue_add(struct ws_port_client *c, const void *bytes, size_t length,
                      mach_port_t memory)
{
    struct unsent *unsent = malloc(sizeof *unsent + length);
    if (unsent == NULL)
        return false;
    unsent->memory = memory;
    unsent->length = length;
    memcpy(unsent->bytes, bytes, length);
    ws_list_append(&c->queue, &unsent->link);
    return true;
}

static bool client_send(void *context, const void *bytes, size_t length, void *memory)
{
    struct ws_port_client *c = context;
    mach_port_t right = MACH_PORT_NULL;
    if (c->state != STATE_OPEN)
        return false;
    if (memory != NULL) {
        right = ws_port_memory_right(memory);
        if (mach_port_mod_refs(mach_task_self(), right, MACH_PORT_RIGHT_SEND, 1) != KERN_SUCCESS) {
            leave(c);
            return false;
        }
    }
    enum ws_send_result result = c->full ? WS_SEND_FULL : send_one(c, bytes, length, right);
    if (result == WS_SEND_OK)
        return true;
    c->full = true;
    if (result == WS_SEND_FULL && queue_add(c, bytes, length, right))
        return true;
    // Without memory to keep it the order is lost, and with the order the connection.
    ws_port_release(right);
    leave(c);
    return false;
}

static void queue_send(struct ws_port_client *c)
{
    c->full = false;
    while (!ws_list_empty(&c->queue)) {
        struct unsent *first = WS_LINK_OWNER(c->queue.next, struct unsent, link);
        enum ws_send_result result = send_one(c, first->bytes, first->length, first->memory);
        if (result == WS_SEND_FULL) {
            c->full = true;
            return;
        }
        if (result == WS_SEND_GONE) {
            leave(c);
            return;
        }
        ws_list_remove(&first->link);
        free(first);
    }
}

static void client_forget_memory(void *context, void *memory)
{
    (void)context;
    ws_port_memory_release(memory);
}

// ---- connecting ----

static void retry_later(struct ws_port_client *c)
{
    c->retry_at = ws_port_now() + c->retry_after;
    c->retry_after = c->retry_after == 0 ? RETRY_FIRST_NS : c->retry_after * 2;
    if (c->retry_after > RETRY_LAST_NS)
        c->retry_after = RETRY_LAST_NS;
}

static void connect_try(struct ws_port_client *c)
{
    const mach_port_t self = mach_task_self();
    c->status = WS_ERR_OFFLINE;
    mach_port_t service = c->config.service(c->config.context);
    if (!MACH_PORT_VALID(service)) {
        retry_later(c);
        return;
    }
    if (mach_port_insert_right(self, c->port, c->port, MACH_MSG_TYPE_MAKE_SEND) != KERN_SUCCESS) {
        ws_port_release(service);
        retry_later(c);
        return;
    }
    if (!ws_port_watch_senders(c->port, c->port)) {
        ws_port_release(c->port);
        ws_port_release(service);
        retry_later(c);
        return;
    }
    struct ws_port_connect *connect = (struct ws_port_connect *)&c->out;
    *connect = (struct ws_port_connect){
        .header = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND, 0) | MACH_MSGH_BITS_COMPLEX,
                   .msgh_size = sizeof *connect,
                   .msgh_remote_port = service,
                   .msgh_id = WS_PORT_CONNECT_ID},
        .body = {.msgh_descriptor_count = 1},
        .client = {.name = c->port,
                   .disposition = MACH_MSG_TYPE_MOVE_SEND,
                   .type = MACH_MSG_PORT_DESCRIPTOR},
        .version = WS_PORT_VERSION,
    };
    c->state = STATE_CONNECTING;
    // When it is not sent, the right to our port ends here, and NO_SENDERS says so as at any other
    // end.
    if (ws_port_send(&connect->header, sizeof *connect) != WS_SEND_OK)
        mach_msg_destroy(&connect->header);
}

static void connection_accepted(struct ws_port_client *c, mach_msg_header_t *message,
                                const struct ws_port_content *content)
{
    if (c->state != STATE_CONNECTING)
        return;
    c->status = (enum ws_status)content->status;
    if (content->version != WS_PORT_VERSION)
        c->status = WS_ERR_VERSION;
    mach_port_t server = ws_port_take_right(message);
    if (c->status != WS_OK || !ws_port_is_queue(server) || !ws_port_watch_room(server, c->port)) {
        ws_port_forget(server);
        leave(c);
        return;
    }
    c->server = server;
    c->state = STATE_OPEN;
    enum ws_status status = ws_client_connected(c->logic);
    if (status != WS_OK && status != WS_ERR_OFFLINE) {
        c->status = status;
        leave(c);
    }
}

static void connection_ended(struct ws_port_client *c)
{
    const bool worked = c->ready_at != 0 && ws_port_now() - c->ready_at >= WORKED_NS;
    const bool refused = ws_client_state(c->logic) == WS_CLIENT_REFUSED;
    leave(c);
    ws_client_lost(c->logic); // nothing when it had none
    if (c->status == WS_OK)
        c->status = WS_ERR_OFFLINE;
    if (refused || c->status == WS_ERR_VERSION) {
        c->status = WS_ERR_VERSION;
        c->state = STATE_NEVER;
        return;
    }
    c->state = STATE_IDLE;
    // At once after a connection that worked; else a server or a program with a fault would keep
    // both busy.
    if (worked)
        c->retry_after = 0;
    c->ready_at = 0;
    retry_later(c);
}

// ---- receiving ----

// false: the client half has no room.
static bool hand_on(struct ws_port_client *c, const uint8_t *bytes, size_t length)
{
    enum ws_status status = ws_client_receive(c->logic, bytes, length);
    c->held = 0;
    if (status == WS_ERR_NO_MEMORY || status == WS_ERR_LIMIT) {
        c->held = length;
        c->held_at = bytes;
        c->again_at = ws_port_now() + AGAIN_NS;
        return false;
    }
    if (status != WS_OK)
        leave(c);
    else if (c->ready_at == 0 && ws_client_state(c->logic) == WS_CLIENT_READY)
        c->ready_at = ws_port_now();
    return true;
}

static bool waiting(const struct ws_port_client *c)
{
    return c->held != 0 || !ws_list_empty(&c->kept) || c->ended;
}

// The first thing that waits. false: still no room for it.
static bool waiting_turn(struct ws_port_client *c)
{
    if (c->held != 0)
        return hand_on(c, c->held_at, c->held);
    if (!ws_list_empty(&c->kept)) {
        struct kept *first = WS_LINK_OWNER(c->kept.next, struct kept, link);
        const size_t length = first->length;
        memcpy(c->in.bytes, first->bytes, length);
        kept_remove(c, first);
        return hand_on(c, c->in.bytes, length);
    }
    c->ended = false;
    connection_ended(c);
    return true;
}

// Without memory to keep it, or with as many as a port would have, the connection is lost.
static void keep(struct ws_port_client *c, const uint8_t *bytes, size_t length)
{
    struct kept *kept = c->kept_count < CLIENT_QUEUE ? malloc(sizeof *kept + length) : NULL;
    if (kept == NULL) {
        leave(c);
        return;
    }
    kept->length = length;
    memcpy(kept->bytes, bytes, length);
    ws_list_append(&c->kept, &kept->link);
    c->kept_count++;
}

static bool message_read(struct ws_port_client *c, mach_msg_header_t *message)
{
    const struct ws_port_content content = ws_port_read(message);
    bool room = true;
    switch (content.kind) {
    case WS_PORT_ACCEPT:
        connection_accepted(c, message, &content);
        break;
    case WS_PORT_MESSAGE:
        if (c->state != STATE_OPEN)
            break;
        if (waiting(c))
            keep(c, content.bytes, content.length);
        else
            room = hand_on(c, content.bytes, content.length);
        break;
    case WS_PORT_NO_SENDERS: // behind all messages; the other notices wait for none
        if (waiting(c))
            c->ended = true;
        else
            connection_ended(c);
        break;
    case WS_PORT_SEND_POSSIBLE:
        if (c->state != STATE_OPEN || content.name != c->server)
            break; // of a connection before
        if (ws_port_watch_room(c->server, c->port))
            queue_send(c);
        else
            leave(c);
        break;
    default: // WS_PORT_DEAD_NAME: NO_SENDERS comes, for the server lets both go
        break;
    }
    return room;
}

bool ws_port_client_turn(struct ws_port_client *client)
{
    if (waiting(client))
        return waiting_turn(client);
    if (client->state == STATE_IDLE && ws_port_now() >= client->retry_at)
        connect_try(client);
    mach_msg_header_t *message = &client->in.header;
    mach_msg_return_t result = mach_msg(message, WS_PORT_RECEIVE_OPTIONS | MACH_RCV_TIMEOUT, 0,
                                        sizeof client->in, client->port, 0, MACH_PORT_NULL);
    switch (result & ~MACH_MSG_MASK) {
    case MACH_MSG_SUCCESS: {
        // What is held stays in `in`, and has no rights.
        bool room = message_read(client, message);
        mach_msg_destroy(message);
        return room;
    }
    case MACH_RCV_TOO_LARGE: // not from our server
        return true;
    case MACH_RCV_BODY_ERROR: // no room for the right in an ACCEPT
        mach_msg_destroy(message);
        leave(client);
        return true;
    default:
        return false;
    }
}

bool ws_port_client_take(struct ws_port_client *client, mach_msg_header_t *message)
{
    while (waiting(client) && waiting_turn(client)) // there may be room by now
        ;
    // A longer one is not from our server.
    const bool room = message->msgh_size > sizeof client->in || message_read(client, message);
    mach_msg_destroy(message);
    if (!room) { // what is held must not stay in the run loop's memory
        memcpy(client->in.bytes, client->held_at, client->held);
        client->held_at = client->in.bytes;
    }
    return !waiting(client);
}

// ---- the whole ----

struct ws_port_client *ws_port_client_create(const struct ws_port_client_config *config)
{
    struct ws_port_client *c = calloc(1, sizeof *c);
    if (c == NULL)
        return NULL;
    c->config = *config;
    c->status = WS_ERR_OFFLINE;
    c->retry_at = ws_port_now();
    ws_list_init(&c->queue);
    ws_list_init(&c->kept);
    mach_port_options_t options = {.flags = MPO_CONTEXT_AS_GUARD | MPO_QLIMIT,
                                   .mpl = {.mpl_qlimit = CLIENT_QUEUE}};
    c->logic = ws_client_create(&(struct ws_client_host){c, client_send, client_forget_memory});
    if (c->logic == NULL ||
        mach_port_construct(mach_task_self(), &options, (mach_port_context_t)(uintptr_t)c,
                            &c->port) != KERN_SUCCESS) {
        ws_client_destroy(c->logic);
        free(c);
        return NULL;
    }
    return c;
}

void ws_port_client_destroy(struct ws_port_client *client)
{
    if (client == NULL)
        return;
    leave(client);
    ws_client_destroy(client->logic);
    mach_port_destruct(mach_task_self(), client->port, 0, (mach_port_context_t)(uintptr_t)client);
    free(client);
}

struct ws_client *ws_port_client_logic(struct ws_port_client *client)
{
    return client->logic;
}

mach_port_t ws_port_client_port(const struct ws_port_client *client)
{
    return client->port;
}

uint64_t ws_port_client_wake_time(const struct ws_port_client *client)
{
    if (waiting(client))
        return client->again_at;
    return client->state == STATE_IDLE ? client->retry_at : 0;
}

enum ws_status ws_port_client_status(const struct ws_port_client *client)
{
    return client->status;
}
