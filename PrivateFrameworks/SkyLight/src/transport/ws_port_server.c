// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How it holds together:
//
//   - a connection has one port of ours, on which everything about it arrives: its messages, and
//     what the kernel says of its end and of room for more. So a message always finds its
//     connection by the port it came to, and with the port all of that is gone;
//   - a connection ends in one place, connection_end, which is never reached from within a call
//     of ws_server. Whatever else finds that one must go puts it into `ending`;
//   - each message is destroyed where it was received. What is kept was taken out before.

#include "ws_port_server.h"

#include <mach/mach_time.h>
#include <mach/mk_timer.h>
#include <stdlib.h>
#include <sys/sysctl.h>

#include "../shared/ws_table.h"
#include "ws_port_iosurface.h"
#include "ws_port_memory.h"

#define CONNECTION_QUEUE 16u // messages of a client that wait in the kernel
#define SOURCE_TURNS_MAX 64  // messages of sources before a client has its turn again

// What the transport counts for a process.
struct program {
    uint32_t version; // of its pid, the table's key
    uint32_t connections;
    uint64_t mapped;
};

struct surface {
    uint32_t number; // the table's key
    struct ws_port_mapping mapping;
};

struct connection {
    mach_port_name_t port; // the table's key: where we receive
    mach_port_t client;    // where it receives
    struct client *entry;  // in the other table
    struct ws_link link;   // in the server's `ending` while `ending`
    bool ending;
    struct ws_program_id id;
    struct program *program;
    struct ws_table surfaces;
};

// To find a connection by the number ws_server has for it.
struct client {
    ws_client_id id; // the table's key
    struct connection *connection;
};

struct source {
    mach_port_t port;
    void (*ready)(void *context, mach_msg_header_t *message);
    void *context;
};

struct ws_port_server {
    struct ws_server *logic;
    struct ws_port_server_host host;
    void (*seal)(void *context, const uint8_t *bytes, size_t length,
                 uint8_t out[WS_WIRE_TOKEN_SIZE]);
    mach_port_t service;
    uint64_t mapped_max;
    bool (*admits)(uint32_t user);

    // Port sets: everything, what is looked at between two messages, and input.
    mach_port_t all;
    mach_port_t urgent;
    mach_port_t input;
    mach_port_t timer;
    uint64_t timer_time; // what it is set to, 0 for nothing

    struct source sources[WS_PORT_SOURCES_MAX];
    size_t source_count;

    struct ws_table connections;
    struct ws_table clients;
    struct ws_table programs;
    struct ws_table iosurfaces;
    struct ws_link ending;

    // While an ADD_SURFACE is received: the right that came with it.
    mach_port_t offered;

    union ws_port_buffer in;
    union ws_port_buffer out;
    union { // of a source, which may have something to say while `in` is in use
        mach_msg_header_t header;
        uint8_t bytes[WS_PORT_SOURCE_BYTES_MAX];
    } notice;
};

static void connection_leave(struct ws_port_server *s, struct connection *c)
{
    if (!c->ending)
        ws_list_append(&s->ending, &c->link);
    c->ending = true;
}

static struct connection *connection_of(const struct ws_port_server *s, ws_client_id id)
{
    const struct client *client = ws_table_find(&s->clients, id);
    return client == NULL ? NULL : client->connection;
}

// ---- what ws_server calls ----

static enum ws_send_result host_send(void *context, ws_client_id client, const void *bytes,
                                     size_t length)
{
    struct ws_port_server *s = context;
    struct connection *c = connection_of(s, client);
    if (c == NULL || c->ending)
        return WS_SEND_GONE;
    mach_msg_size_t size = ws_port_write(&s->out, c->client, bytes, length, MACH_PORT_NULL);
    enum ws_send_result result = ws_port_send(&s->out.header, size);
    if (result != WS_SEND_OK)
        mach_msg_destroy(&s->out.header);
    if (result == WS_SEND_GONE)
        connection_leave(s, c);
    return result;
}

static void host_replaced(void *context, ws_client_id client)
{
    struct ws_port_server *s = context;
    connection_leave(s, connection_of(s, client));
}

static bool host_map_surface(void *context, ws_client_id client, const struct ws_surface_info *info,
                             struct ws_image *out)
{
    struct ws_port_server *s = context;
    struct connection *c = connection_of(s, client);
    const uint64_t bytes = (uint64_t)info->height * info->row_bytes;
    const uint64_t whole = ws_port_mapping_size(bytes);
    if (c == NULL)
        return false;
    const uint64_t left = s->mapped_max - c->program->mapped;
    if (whole == 0 || whole > left)
        return false;
    struct surface *surface = calloc(1, sizeof *surface);
    if (surface == NULL || !ws_table_reserve(&c->surfaces, 1) ||
        (!ws_port_map(s->offered, bytes, &surface->mapping) &&
         !ws_port_iosurface_map(&s->iosurfaces, s->offered, info, left, &surface->mapping))) {
        free(surface);
        return false;
    }
    surface->number = info->surface;
    ws_table_add(&c->surfaces, surface);
    c->program->mapped += surface->mapping.size;
    *out = (struct ws_image){.pixels = (void *)(uintptr_t)surface->mapping.pixels,
                             .width = info->width,
                             .height = info->height,
                             .row_bytes = info->row_bytes};
    return true;
}

static void surface_end(struct ws_port_server *s, struct connection *c, struct surface *surface)
{
    if (surface->mapping.iosurface != 0)
        ws_port_iosurface_unmap(&s->iosurfaces, &surface->mapping);
    else
        ws_port_unmap(&surface->mapping);
    c->program->mapped -= surface->mapping.size;
    ws_table_remove(&c->surfaces, surface);
    free(surface);
}

static void host_unmap_surface(void *context, ws_client_id client, uint32_t number)
{
    struct connection *c = connection_of(context, client);
    struct surface *surface = c == NULL ? NULL : ws_table_find(&c->surfaces, number);
    if (surface != NULL)
        surface_end(context, c, surface);
}

static bool host_begin_frame(void *context, uint32_t display, struct ws_image *out, uint32_t *age)
{
    struct ws_port_server *s = context;
    return s->host.begin_frame(s->host.context, display, out, age);
}

static void host_end_frame(void *context, uint32_t display, uint64_t vsync_ns,
                           const struct ws_region *drawn)
{
    struct ws_port_server *s = context;
    s->host.end_frame(s->host.context, display, vsync_ns, drawn);
}

static void host_seal(void *context, const uint8_t *bytes, size_t length,
                      uint8_t out[WS_WIRE_TOKEN_SIZE])
{
    struct ws_port_server *s = context;
    s->seal(s->host.context, bytes, length, out);
}

// ---- sources ----

static void source_message(struct ws_port_server *s, mach_msg_header_t *message)
{
    if (message->msgh_local_port == s->timer) {
        s->timer_time = 0;
        return;
    }
    for (size_t i = 0; i < s->source_count; i++) {
        if (s->sources[i].port == message->msgh_local_port)
            s->sources[i].ready(s->sources[i].context, message);
    }
}

static bool sources_take(struct ws_port_server *s, mach_port_t set)
{
    for (int i = 0; i < SOURCE_TURNS_MAX; i++) {
        mach_msg_return_t result =
            mach_msg(&s->notice.header, WS_PORT_RECEIVE_OPTIONS | MACH_RCV_TIMEOUT, 0,
                     sizeof s->notice, set, 0, MACH_PORT_NULL);
        if (result == MACH_RCV_TOO_LARGE)
            continue; // the kernel dropped it
        if (result != MACH_MSG_SUCCESS)
            return i > 0;
        source_message(s, &s->notice.header);
        mach_msg_destroy(&s->notice.header);
    }
    return true;
}

static void host_during_frame(void *context)
{
    struct ws_port_server *s = context;
    sources_take(s, s->input);
}

bool ws_port_server_add_source(struct ws_port_server *server, mach_port_t port,
                               enum ws_port_source kind,
                               void (*ready)(void *context, mach_msg_header_t *message),
                               void *context)
{
    const mach_port_t self = mach_task_self();
    if (server->source_count == WS_PORT_SOURCES_MAX)
        return false;
    // Before the port is in a set, for a message may be there already.
    server->sources[server->source_count++] = (struct source){port, ready, context};
    if (mach_port_insert_member(self, port, server->all) == KERN_SUCCESS &&
        mach_port_insert_member(self, port, server->urgent) == KERN_SUCCESS &&
        (kind != WS_PORT_SOURCE_INPUT ||
         mach_port_insert_member(self, port, server->input) == KERN_SUCCESS))
        return true;
    mach_port_extract_member(self, port, server->all);
    mach_port_extract_member(self, port, server->urgent);
    server->source_count--;
    return false;
}

void ws_port_server_remove_source(struct ws_port_server *server, mach_port_t port)
{
    const mach_port_t self = mach_task_self();
    size_t i = 0;
    while (i < server->source_count && server->sources[i].port != port)
        i++;
    if (i == server->source_count)
        return;
    mach_port_extract_member(self, port, server->all);
    mach_port_extract_member(self, port, server->urgent);
    mach_port_extract_member(self, port, server->input);
    server->sources[i] = server->sources[--server->source_count];
}

// ---- connections ----

static struct program *program_join(struct ws_port_server *s, uint32_t version)
{
    struct program *program = ws_table_find(&s->programs, version);
    if (program == NULL) {
        if (!ws_table_reserve(&s->programs, 1))
            return NULL;
        program = calloc(1, sizeof *program);
        if (program == NULL)
            return NULL;
        program->version = version;
        ws_table_add(&s->programs, program);
    }
    program->connections++;
    return program;
}

static void program_leave(struct ws_port_server *s, struct program *program)
{
    if (--program->connections > 0)
        return;
    ws_table_remove(&s->programs, program);
    free(program);
}

// Works for a connection that is made in part, too: what is null was not made.
static void connection_end(struct ws_port_server *s, struct connection *c)
{
    if (c->ending)
        ws_list_remove(&c->link);
    c->ending = true; // nothing is sent any more
    if (c->entry != NULL) {
        if (s->logic != NULL)
            ws_server_disconnect(s->logic, c->entry->id, ws_port_now());
        ws_table_remove(&s->clients, c->entry);
        free(c->entry);
    }
    while (c->surfaces.count > 0) // none, for ws_server gave them back
        surface_end(s, c, c->surfaces.items[c->surfaces.count - 1]);
    free(c->surfaces.items);
    if (c->port != MACH_PORT_NULL) {
        ws_table_remove(&s->connections, c);
        // First this one: then no notification about the other can come any more.
        mach_port_destruct(mach_task_self(), c->port, 0, (mach_port_context_t)(uintptr_t)c);
    }
    ws_port_forget(c->client);
    if (c->program != NULL)
        program_leave(s, c->program);
    free(c);
}

static void endings_do(struct ws_port_server *s)
{
    while (!ws_list_empty(&s->ending))
        connection_end(s, WS_LINK_OWNER(s->ending.next, struct connection, link));
}

// Tells a client what became of its CONNECT, with a right to `connection` when that is not null.
// The right is moved. false: the client did not get it.
static bool accept_send(struct ws_port_server *s, mach_port_t client, mach_port_t connection,
                        enum ws_status status)
{
    struct ws_port_accept *accept = (struct ws_port_accept *)&s->out;
    *accept = (struct ws_port_accept){
        .header = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0) | MACH_MSGH_BITS_COMPLEX,
                   .msgh_size = sizeof *accept,
                   .msgh_remote_port = client,
                   .msgh_id = WS_PORT_ACCEPT_ID},
        .body = {.msgh_descriptor_count = 1},
        .server = {.name = connection,
                   .disposition = MACH_MSG_TYPE_MOVE_SEND,
                   .type = MACH_MSG_PORT_DESCRIPTOR},
        .version = WS_PORT_VERSION,
        .status = (uint32_t)status,
    };
    if (ws_port_send(&accept->header, sizeof *accept) == WS_SEND_OK)
        return true;
    mach_msg_destroy(&accept->header);
    return false;
}

// Makes our port of a connection, with one right to send to it, and puts it where it is found.
static bool connection_port(struct ws_port_server *s, struct connection *c)
{
    const mach_port_t self = mach_task_self();
    mach_port_options_t options = {.flags =
                                       MPO_CONTEXT_AS_GUARD | MPO_QLIMIT | MPO_INSERT_SEND_RIGHT,
                                   .mpl = {.mpl_qlimit = CONNECTION_QUEUE}};
    mach_port_name_t port = MACH_PORT_NULL;
    if (!ws_table_reserve(&s->connections, 1) ||
        mach_port_construct(self, &options, (mach_port_context_t)(uintptr_t)c, &port) !=
            KERN_SUCCESS)
        return false;
    c->port = port;
    ws_table_add(&s->connections, c);
    return true;
}

// `client` is taken over.
static void connection_begin(struct ws_port_server *s, const struct ws_port_content *content,
                             mach_port_t client)
{
    if (!s->admits(content->sender.user)) {
        accept_send(s, client, MACH_PORT_NULL, WS_ERR_NOT_OWNER);
        ws_port_release(client);
        return;
    }
    enum ws_status status = WS_ERR_NO_MEMORY;
    ws_client_id id = 0;
    struct connection *c = calloc(1, sizeof *c);
    if (c == NULL) {
        accept_send(s, client, MACH_PORT_NULL, status);
        ws_port_release(client);
        return;
    }
    c->client = client;
    c->id = content->sender;
    struct client *entry = calloc(1, sizeof *entry);
    if (entry == NULL || !ws_table_reserve(&s->clients, 1))
        goto refuse;
    c->program = program_join(s, c->id.version);
    if (c->program == NULL)
        goto refuse;
    if (content->version != WS_PORT_VERSION)
        status = WS_ERR_VERSION;
    else
        status = ws_server_connect(s->logic, c->id, &id);
    if (status != WS_OK)
        goto refuse;
    entry->id = id;
    entry->connection = c;
    c->entry = entry;
    ws_table_add(&s->clients, entry);
    entry = NULL;
    status = WS_ERR_NO_MEMORY;
    if (!connection_port(s, c))
        goto refuse;
    mach_port_t right = c->port;
    if (mach_port_insert_member(mach_task_self(), c->port, s->all) == KERN_SUCCESS &&
        ws_port_watch_senders(c->port, c->port) && ws_port_watch_room(c->client, c->port)) {
        // From here on the end of the last right to c->port ends the connection.
        if (!accept_send(s, client, right, WS_OK))
            connection_end(s, c);
        return;
    }
    ws_port_release(right);
refuse:
    accept_send(s, client, MACH_PORT_NULL, status);
    free(entry);
    connection_end(s, c);
}

static void service_message(struct ws_port_server *s, mach_msg_header_t *message)
{
    const struct ws_port_content content = ws_port_read(message);
    if (content.kind != WS_PORT_CONNECT)
        return;
    mach_port_t client = ws_port_take_right(message);
    if (ws_port_is_queue(client))
        connection_begin(s, &content, client);
    else
        ws_port_release(client);
}

static bool same_program(const struct ws_program_id *a, const struct ws_program_id *b)
{
    return a->pid == b->pid && a->version == b->version;
}

static void connection_message(struct ws_port_server *s, struct connection *c,
                               mach_msg_header_t *message)
{
    const struct ws_port_content content = ws_port_read(message);
    bool ok = false;
    switch (content.kind) {
    case WS_PORT_MESSAGE:
        // A right that ws_server does not ask for in this call stays in the message and is
        // destroyed with it, as is one that it had mapped.
        s->offered = (message->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0
                         ? ((const struct ws_port_surface *)message)->memory.name
                         : MACH_PORT_NULL;
        ok = same_program(&content.sender, &c->id) &&
             ws_server_receive(s->logic, c->entry->id, content.bytes, content.length,
                               ws_port_now()) == WS_OK;
        s->offered = MACH_PORT_NULL;
        break;
    case WS_PORT_SEND_POSSIBLE:
        ok = ws_port_watch_room(c->client, c->port);
        if (ok)
            ws_server_writable(s->logic, c->entry->id);
        break;
    case WS_PORT_OTHER_NOTICE:
        ok = true;
        break;
    default: // WS_PORT_NO_SENDERS and WS_PORT_DEAD_NAME: the client let go
        break;
    }
    if (!ok)
        connection_leave(s, c);
}

// ---- the loop ----

static void timer_set(struct ws_port_server *s)
{
    uint64_t time = ws_server_wake_time(s->logic);
    if (time == 0 || time == s->timer_time)
        return; // one that comes for nothing does no harm
    s->timer_time = time;
    // A frame has a few ms, so the kernel may not put it off to save a wake-up.
    mk_timer_arm_leeway(s->timer, MK_TIMER_CRITICAL, ws_port_ticks(time), 0);
}

static bool compose_due(struct ws_port_server *s)
{
    uint64_t now = ws_port_now();
    uint64_t time = ws_server_wake_time(s->logic);
    if (time == 0 || time > now)
        return false;
    ws_server_compose(s->logic, now); // what fails is owed, and asked for again
    return true;
}

// One message of whoever's turn it is.
static bool message_take(struct ws_port_server *s, bool wait)
{
    mach_msg_header_t *message = &s->in.header;
    mach_msg_return_t result = mach_msg(message,
                                        WS_PORT_RECEIVE_OPTIONS | MACH_RCV_LARGE |
                                            MACH_RCV_LARGE_IDENTITY | (wait ? 0 : MACH_RCV_TIMEOUT),
                                        0, sizeof s->in, s->all, 0, MACH_PORT_NULL);
    struct connection *c;
    switch (result & ~MACH_MSG_MASK) {
    case MACH_MSG_SUCCESS:
        c = ws_table_find(&s->connections, message->msgh_local_port);
        if (c != NULL)
            connection_message(s, c, message);
        else if (message->msgh_local_port == s->service)
            service_message(s, message);
        else
            source_message(s, message);
        mach_msg_destroy(message);
        return true;
    case MACH_RCV_TOO_LARGE:
        // It is still in its queue, and only where it is was written.
        c = ws_table_find(&s->connections, message->msgh_local_port);
        if (c != NULL)
            connection_leave(s, c);
        else // without MACH_RCV_LARGE the kernel drops it
            mach_msg(message, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof *message,
                     message->msgh_local_port, 0, MACH_PORT_NULL);
        return true;
    case MACH_RCV_BODY_ERROR:
        // No room for a right or for memory in it. The rest of it is here.
        c = ws_table_find(&s->connections, message->msgh_local_port);
        if (c != NULL)
            connection_leave(s, c);
        mach_msg_destroy(message);
        return true;
    case MACH_RCV_HEADER_ERROR:
        return true;
    default:
        return false;
    }
}

bool ws_port_server_turn(struct ws_port_server *server, bool wait)
{
    bool done = sources_take(server, server->urgent);
    done = compose_due(server) || done;
    endings_do(server);
    timer_set(server);
    done = message_take(server, wait && !done) || done;
    endings_do(server);
    return done;
}

// ---- the whole ----

static mach_port_t set_create(void)
{
    mach_port_t set = MACH_PORT_NULL;
    return mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_PORT_SET, &set) == KERN_SUCCESS
               ? set
               : MACH_PORT_NULL;
}

static void set_destroy(mach_port_t set)
{
    if (set != MACH_PORT_NULL)
        mach_port_mod_refs(mach_task_self(), set, MACH_PORT_RIGHT_PORT_SET, -1);
}

static uint64_t half_of_memory(void)
{
    uint64_t bytes = 0;
    size_t size = sizeof bytes;
    if (sysctlbyname("hw.memsize", &bytes, &size, NULL, 0) != 0)
        return 0;
    return bytes / 2;
}

struct ws_port_server *ws_port_server_create(const struct ws_port_server_config *config,
                                             const struct ws_port_server_host *host)
{
    const mach_port_t self = mach_task_self();
    if (host->begin_frame == NULL || host->end_frame == NULL || config->server.seal == NULL ||
        config->admits == NULL)
        return NULL;
    struct ws_port_server *s = calloc(1, sizeof *s);
    if (s == NULL)
        return NULL;
    s->host = *host;
    s->seal = config->server.seal;
    s->service = config->service;
    s->admits = config->admits;
    s->mapped_max = config->mapped_max != 0 ? config->mapped_max : half_of_memory();
    ws_list_init(&s->ending);
    struct ws_server_config logic = config->server;
    logic.seal = host_seal;
    s->logic = ws_server_create(&logic, &(struct ws_server_host){
                                            .context = s,
                                            .send = host_send,
                                            .replaced = host_replaced,
                                            .map_surface = host_map_surface,
                                            .unmap_surface = host_unmap_surface,
                                            .begin_frame = host_begin_frame,
                                            .end_frame = host_end_frame,
                                            .during_frame = host_during_frame,
                                        });
    s->all = set_create();
    s->urgent = set_create();
    s->input = set_create();
    s->timer = mk_timer_create();
    if (s->logic == NULL || s->all == MACH_PORT_NULL || s->urgent == MACH_PORT_NULL ||
        s->input == MACH_PORT_NULL || s->timer == MACH_PORT_NULL ||
        mach_port_insert_member(self, s->timer, s->all) != KERN_SUCCESS ||
        mach_port_insert_member(self, s->timer, s->urgent) != KERN_SUCCESS ||
        mach_port_insert_member(self, s->service, s->all) != KERN_SUCCESS) {
        ws_port_server_destroy(s);
        return NULL;
    }
    return s;
}

void ws_port_server_destroy(struct ws_port_server *server)
{
    if (server == NULL)
        return;
    while (server->connections.count > 0)
        connection_end(server, server->connections.items[server->connections.count - 1]);
    ws_server_destroy(server->logic);
    if (server->timer != MACH_PORT_NULL)
        mk_timer_destroy(server->timer);
    set_destroy(server->input);
    set_destroy(server->urgent);
    set_destroy(server->all); // the ports in it that are the caller's stay
    free(server->connections.items);
    free(server->clients.items);
    free(server->programs.items);
    free(server->iosurfaces.items);
    free(server);
}

struct ws_server *ws_port_server_logic(struct ws_port_server *server)
{
    return server->logic;
}

struct ws_port_server_counts ws_port_server_count(const struct ws_port_server *server)
{
    struct ws_port_server_counts counts = {.connections = server->connections.count,
                                           .programs = server->programs.count};
    for (size_t i = 0; i < server->connections.count; i++)
        counts.surfaces +=
            ((const struct connection *)server->connections.items[i])->surfaces.count;
    for (size_t i = 0; i < server->programs.count; i++)
        counts.mapped += ((const struct program *)server->programs.items[i])->mapped;
    return counts;
}
