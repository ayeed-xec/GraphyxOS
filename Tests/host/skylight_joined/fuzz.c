// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Two programs that do anything they may, joined to the real server, while its allocations and
// theirs fail, ports are full, connections break or go stale, and the server dies. In the end the
// server must have what each program wished, by a plain model kept here.
//   fuzz [sessions] [first]

#include "machine.h"
#include "ws_client.h"

#define PROGRAMS 2u
#define WINDOWS 8u
#define SURFACES 8u
#define STEPS 1200
#define WIRE_MAX 4096u

struct message {
    uint8_t *bytes;
    size_t length;
    void *memory;
};

struct wire {
    struct message messages[WIRE_MAX];
    size_t first;
    size_t count;
};

struct wished_surface {
    uint32_t number; // 0 for none
    uint32_t width;
    uint32_t height;
};

struct wished_window {
    ws_window_id id; // 0 for none
    uint32_t surface;
};

static struct program {
    uint32_t pid;
    struct ws_client *client;
    struct peer *peer;  // NULL without a connection
    struct peer *stale; // the server does not know yet that this one is gone
    struct wire out;
    struct wire in;
    struct wished_window windows[WINDOWS];
    ws_window_id former;         // one that it destroyed
    ws_window_id order[WINDOWS]; // on screen, front to back
    size_t order_count;
    struct wished_surface surfaces[SURFACES];
    struct ws_cursor cursor;
    uint32_t create;                         // a CREATE_WINDOW without its answer
    uint32_t commits[WS_CLIENT_COMMITS_MAX]; // without their end
    size_t commit_count;
    // By the notices read.
    bool active;
    uint32_t downs;
    uint32_t keys;
    ws_window_id entered;
} P[PROGRAMS];

static uint64_t state;
static bool failing;
static size_t refusals;
static size_t losses;

static uint32_t any(uint32_t below)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)(state >> 32) % below;
}

// ---- wires ----

static void wire_put(struct wire *wire, const void *bytes, size_t length, void *memory)
{
    uint8_t *copy = __real_malloc(length);
    if (copy == NULL || wire->count == WIRE_MAX)
        abort();
    memcpy(copy, bytes, length);
    wire->messages[(wire->first + wire->count++) % WIRE_MAX] =
        (struct message){copy, length, memory};
}

static void wire_drop(struct wire *wire)
{
    free(wire->messages[wire->first].bytes);
    wire->first = (wire->first + 1) % WIRE_MAX;
    wire->count--;
}

static bool client_send(void *context, const void *bytes, size_t length, void *memory)
{
    struct program *p = context;
    wire_put(&p->out, bytes, length, memory);
    return true;
}

// Until the session ends the server may read any memory it was given.
static void *forgotten[STEPS * 2];
static size_t forgotten_count;

static void client_forget(void *context, void *memory)
{
    (void)context;
    forgotten[forgotten_count++] = memory;
}

static void server_wire(void *context, const void *bytes, size_t length)
{
    struct program *p = context;
    wire_put(&p->in, bytes, length, NULL);
}

static void nobody(void *context, const void *bytes, size_t length)
{
    (void)context;
    (void)bytes;
    (void)length;
}

static void program_connect(struct program *p)
{
    p->peer = peer_connect(p->pid);
    p->peer->wire = server_wire;
    p->peer->wire_context = p;
    CHECK(ws_client_connected(p->client) == WS_OK);
}

static void program_lose(struct program *p)
{
    while (p->out.count > 0)
        wire_drop(&p->out);
    while (p->in.count > 0)
        wire_drop(&p->in);
    ws_client_lost(p->client);
    p->peer = NULL;
    losses++;
}

static void server_dies(void)
{
    for (size_t i = 0; i < PROGRAMS; i++) {
        if (P[i].peer != NULL)
            program_lose(&P[i]);
        P[i].stale = NULL;
    }
    machine_restart();
}

// ---- what a program wishes ----

static struct wished_window *window_find(struct program *p, ws_window_id id)
{
    for (size_t i = 0; i < WINDOWS; i++) {
        if (p->windows[i].id == id)
            return &p->windows[i];
    }
    return NULL;
}

static size_t order_at(const struct program *p, ws_window_id id)
{
    size_t at = 0;
    while (at < p->order_count && p->order[at] != id)
        at++;
    return at;
}

static void order_out(struct program *p, ws_window_id id)
{
    size_t at = order_at(p, id);
    if (at == p->order_count)
        return;
    p->order_count--;
    memmove(&p->order[at], &p->order[at + 1], (p->order_count - at) * sizeof p->order[0]);
}

static void order_in(struct program *p, ws_window_id id, uint32_t place, ws_window_id beside)
{
    order_out(p, id);
    size_t at = order_at(p, beside);
    if (at == p->order_count)
        at = place == WS_PLACE_ABOVE ? 0 : p->order_count;
    else if (place == WS_PLACE_BELOW)
        at++;
    memmove(&p->order[at + 1], &p->order[at], (p->order_count - at) * sizeof p->order[0]);
    p->order[at] = id;
    p->order_count++;
}

static void window_end(struct program *p, ws_window_id id)
{
    struct wished_window *window = window_find(p, id);
    if (id == 0 || window == NULL)
        return;
    order_out(p, id);
    *window = (struct wished_window){0};
}

static void surface_refused(struct program *p, uint32_t number)
{
    for (size_t i = 0; i < WINDOWS; i++) {
        if (p->windows[i].surface == number)
            p->windows[i].surface = 0;
    }
    if (p->cursor.surface == number)
        p->cursor = (struct ws_cursor){.shape = WS_CURSOR_ARROW};
    for (size_t i = 0; i < SURFACES; i++) {
        if (p->surfaces[i].number == number)
            p->surfaces[i].number = 0;
    }
}

// ---- what a program reads ----

static bool commit_end(struct program *p, uint32_t serial)
{
    size_t at = 0;
    while (at < p->commit_count && p->commits[at] != serial)
        at++;
    if (at == p->commit_count)
        return false;
    p->commits[at] = p->commits[--p->commit_count];
    return true;
}

static void event_read(struct program *p, const struct ws_event *event)
{
    switch (event->type) {
    case WS_EVENT_MOUSE_DOWN:
        CHECK((p->downs >> event->button & 1) == 0);
        p->downs |= 1u << event->button;
        break;
    case WS_EVENT_MOUSE_UP:
        CHECK((p->downs >> event->button & 1) == 1);
        p->downs &= ~(1u << event->button);
        break;
    case WS_EVENT_KEY_DOWN:
        p->keys |= 1u << event->key_code;
        break;
    case WS_EVENT_KEY_UP:
        p->keys &= ~(1u << event->key_code);
        break;
    case WS_EVENT_MOUSE_ENTERED:
        CHECK(p->entered == 0 || ws_client_window(p->client, p->entered) == NULL);
        p->entered = event->window;
        break;
    case WS_EVENT_MOUSE_EXITED:
        CHECK(p->entered == event->window || ws_client_window(p->client, event->window) == NULL);
        p->entered = 0;
        break;
    case WS_EVENT_APP_ACTIVATED:
        CHECK(!p->active);
        p->active = true;
        break;
    case WS_EVENT_APP_DEACTIVATED:
        CHECK(p->active);
        p->active = false;
        break;
    default:
        break;
    }
}

static void program_read(struct program *p)
{
    struct ws_message message;
    while (ws_client_next_notice(p->client, &message)) {
        switch (message.type) {
        case WS_MSG_PRESENTED:
            CHECK(commit_end(p, message.u.presented.commit_serial));
            break;
        case WS_MSG_REPLY: {
            uint32_t value = message.u.reply.value;
            refusals++;
            if (!commit_end(p, message.serial) && value != 0)
                surface_refused(p, value);
            break;
        }
        case WS_MSG_SURFACE_RELEASED:
            CHECK(ws_client_surface_free(p->client, message.u.surface.surface));
            break;
        case WS_MSG_WINDOW_INFO:
            CHECK(message.u.info.client == 0); // could not be restored
            window_end(p, message.u.info.window);
            break;
        case WS_MSG_EVENT:
            event_read(p, &message.u.event);
            break;
        default:
            break;
        }
    }
    if (p->create != 0 && ws_client_take_reply(p->client, p->create, &message)) {
        p->create = 0;
        ws_window_id id = message.u.reply.value;
        if (message.u.reply.status == WS_OK && ws_client_window(p->client, id) != NULL)
            window_find(p, 0)->id = id;
    }
}

// ---- one message goes ----

static void to_server(struct program *p)
{
    if (p->out.count == 0)
        return;
    struct message *message = &p->out.messages[p->out.first];
    if (failing && any(6) == 0)
        alloc_countdown = 1 + (long)any(5);
    enum ws_status status = peer_submit(p->peer, message->bytes, message->length, message->memory);
    alloc_countdown = -1;
    alloc_failed = false;
    wire_drop(&p->out);
    CHECK(status == WS_OK || status == WS_ERR_NO_MEMORY);
    if (status == WS_OK && p->stale != NULL) { // the HELLO: the server ended the old one
        peer_disconnect(p->stale);
        p->stale = NULL;
    }
    if (status != WS_OK) {
        struct peer *peer = p->peer;
        program_lose(p);
        peer_disconnect(peer);
    }
}

static void to_client(struct program *p)
{
    if (p->in.count == 0)
        return;
    const struct message *message = &p->in.messages[p->in.first];
    if (failing && any(10) == 0)
        alloc_countdown = 1;
    enum ws_status status = ws_client_receive(p->client, message->bytes, message->length);
    alloc_countdown = -1;
    alloc_failed = false;
    if (status == WS_ERR_NO_MEMORY)
        status = ws_client_receive(p->client, message->bytes, message->length);
    CHECK(status == WS_OK);
    wire_drop(&p->in);
}

static void carry_all(void)
{
    bool more = true;
    while (more) {
        more = false;
        for (size_t i = 0; i < PROGRAMS; i++) {
            struct program *p = &P[i];
            if (p->peer == NULL)
                continue;
            more |= p->out.count + p->in.count > 0;
            to_server(p);
            to_client(p);
            program_read(p);
        }
    }
}

// ---- what a program does ----

static void surface_step(struct program *p, struct wished_surface *surface)
{
    if (surface->number != 0) {
        if (ws_client_remove_surface(p->client, surface->number) == WS_OK)
            surface->number = 0;
        return;
    }
    surface->width = 4 + any(4) * 4;
    surface->height = 4 + any(3) * 4;
    size_t count = (size_t)surface->width * surface->height;
    uint32_t *pixels = __real_malloc(count * 4);
    if (pixels == NULL)
        abort();
    for (size_t i = 0; i < count; i++)
        pixels[i] = 0xFF000000u | any(0x1000000);
    CHECK(ws_client_add_surface(p->client, pixels, surface->width, surface->height,
                                surface->width * 4, &surface->number) == WS_OK);
}

static void cursor_step(struct program *p, const struct wished_surface *surface)
{
    struct ws_cursor cursor = {.shape = any(2)};
    if (surface->number != 0 && any(2) == 0)
        cursor = (struct ws_cursor){WS_CURSOR_SURFACE, surface->number, 1, 1, 1};
    CHECK(ws_client_set_cursor(p->client, &cursor) == WS_OK);
    p->cursor = cursor;
}

static void change_step(struct program *p, struct wished_window *window,
                        const struct wished_surface *surface)
{
    ws_window_id id = window->id;
    struct ws_op op;
    if (id == 0)
        return;
    switch (any(9)) {
    case 0:
        op = op_level(id, (int32_t)any(3) - 1);
        break;
    case 1:
        op = op_alpha(id, (float)any(5) / 4);
        break;
    case 2:
        op = op_flags(id, any(16));
        break;
    case 3:
        op = any(4) == 0 ? op_destroy(id)
                         : op_bounds(id, (int32_t)any(60) - 5, (int32_t)any(40), (int32_t)any(30),
                                     (int32_t)any(30));
        break;
    case 4:
    case 5:
        op = op_surface(id, surface->number, surface->number == 0 ? 0 : surface->width,
                        surface->number == 0 ? 0 : surface->height);
        break;
    default: {
        uint32_t place = any(3);
        ws_window_id beside = any(3) == 0 ? p->former : p->windows[any(WINDOWS)].id;
        op = op_order(id, place, place == WS_PLACE_OUT || any(2) == 0 ? 0 : beside);
        break;
    }
    }
    if (op.kind == WS_OP_ORDER && window_find(p, op.u.order.relative) == NULL &&
        window_find(&P[p == P], op.u.order.relative) != NULL)
        op.u.order.relative = 0; // the place among the program's own would depend on the other
    if (ws_client_change(p->client, &op) != WS_OK) {
        // The only thing it may refuse here, but for the limit of one commit.
        CHECK(op.kind == WS_OP_ORDER && op.u.order.relative != 0);
        return;
    }
    if (op.kind == WS_OP_SET_SURFACE)
        window->surface = surface->number;
    if (op.kind == WS_OP_ORDER && op.u.order.place == WS_PLACE_OUT)
        order_out(p, id);
    else if (op.kind == WS_OP_ORDER)
        order_in(p, id, op.u.order.place, op.u.order.relative);
    if (op.kind == WS_OP_DESTROY) {
        window_end(p, id);
        p->former = id;
    }
}

static void program_commit(struct program *p)
{
    uint32_t serial = 0;
    CHECK(ws_client_commit(p->client, &serial) == WS_OK);
    if (serial != 0)
        p->commits[p->commit_count++] = serial;
}

static void program_step(struct program *p)
{
    struct wished_window *window = &p->windows[any(WINDOWS)];
    struct wished_surface *surface = &p->surfaces[any(SURFACES)];
    switch (any(12)) {
    case 0:
        if (p->create == 0 && window_find(p, 0) != NULL)
            ws_client_request(p->client, WS_MSG_CREATE_WINDOW, 0, &p->create);
        break;
    case 1:
        surface_step(p, surface);
        break;
    case 2:
        cursor_step(p, surface);
        break;
    case 3:
        CHECK(ws_client_set_key_window(p->client, window->id) == WS_OK);
        break;
    case 4:
        if (any(2) == 0)
            CHECK(ws_client_activate(p->client, any(2) == 0) == WS_OK);
        break;
    case 5:
    case 6:
    case 7:
        program_commit(p);
        break;
    default:
        change_step(p, window, surface);
        break;
    }
}

// ---- the world around them ----

static void key_input(uint32_t code, bool down)
{
    struct ws_input input = {
        .type = WS_INPUT_KEY, .time_ns = M.now, .key_code = (uint16_t)code, .down = down};
    CHECK(ws_server_input(M.server, &input) == WS_OK);
}

static uint32_t buttons_down;
static uint32_t keys_down;

static void input_step(void)
{
    uint32_t which = any(3);
    switch (any(4)) {
    case 0:
        buttons_down ^= 1u << which;
        button((uint16_t)which, (buttons_down >> which & 1) != 0);
        break;
    case 1:
        keys_down ^= 1u << which;
        key_input(which, (keys_down >> which & 1) != 0);
        break;
    default:
        pointer(any(64), any(48));
        break;
    }
}

static void during_step(void)
{
    if (any(4) == 0)
        input_step();
}

static void trouble_step(struct program *p)
{
    if (any(2) == 0 || M.peer_count > PEERS_MAX - 8) {
        server_dies();
        buttons_down = 0;
        keys_down = 0;
    }
    else if (p->peer != NULL && p->stale == NULL) {
        struct peer *peer = p->peer;
        program_lose(p);
        if (any(2) == 0) {
            peer_disconnect(peer);
        }
        else {
            peer->wire = nobody;
            peer_reads(peer, -1);
            p->stale = peer;
        }
    }
}

static void step(void)
{
    struct program *p = &P[any(PROGRAMS)];
    switch (any(16)) {
    case 0:
    case 1:
    case 2:
        to_server(p);
        break;
    case 3:
    case 4:
    case 5:
    case 6:
        for (uint32_t count = any(5); count > 0; count--)
            to_client(p);
        break;
    case 7:
        refresh();
        break;
    case 8:
        if (p->peer != NULL && any(3) == 0)
            peer_reads(p->peer, any(2) == 0 ? -1 : (long)any(4));
        break;
    case 9:
        input_step();
        break;
    case 10:
        if (any(12) == 0)
            trouble_step(p);
        break;
    case 11:
        if (p->peer == NULL && M.peer_count < PEERS_MAX - 4)
            program_connect(p);
        break;
    default:
        program_read(p);
        program_step(p);
        break;
    }
}

// ---- the end ----

static uint32_t contents_of(ws_window_id window)
{
    for (size_t i = 0; i < M.contents_count; i++) {
        if (M.contents[i].window == window)
            return M.contents[i].surface;
    }
    return 0;
}

static bool surface_wished(const struct program *p, uint32_t number)
{
    for (size_t i = 0; i < WINDOWS; i++) {
        if (p->windows[i].id != 0 && p->windows[i].surface == number)
            return true;
    }
    return p->cursor.surface == number;
}

// The server has every window as wished, in the order wished, and nothing else.
static void windows_check(struct program *p)
{
    uint32_t serial = 0;
    CHECK(ws_client_request(p->client, WS_MSG_LIST_WINDOWS, 1, &serial) == WS_OK);
    while (p->out.count > 0)
        to_server(p);
    while (p->in.count > 0)
        to_client(p);
    struct ws_message message;
    size_t seen[3] = {0, 0, 0}; // place in `order` for each level
    size_t mine = 0;
    while (ws_client_next_notice(p->client, &message)) {
        const struct ws_window_info *has = &message.u.info;
        if (message.type != WS_MSG_WINDOW_INFO || has->client != p->peer->id)
            continue;
        const struct ws_window_info *wish = ws_client_window(p->client, has->window);
        const struct wished_window *window = window_find(p, has->window);
        CHECK(wish != NULL && window != NULL);
        if (wish == NULL || window == NULL)
            continue;
        mine++;
        CHECK(has->level == wish->level && has->alpha == wish->alpha && has->flags == wish->flags &&
              has->on_screen == wish->on_screen);
        CHECK(contents_of(has->window) == window->surface);
        CHECK((order_at(p, has->window) < p->order_count) == (has->on_screen != 0));
        if (has->on_screen == 0)
            continue;
        CHECK(memcmp(&has->bounds, &wish->bounds, sizeof has->bounds) == 0);
        size_t *at = &seen[has->level + 1];
        while (*at < p->order_count &&
               ws_client_window(p->client, p->order[*at])->level != has->level)
            ++*at;
        CHECK(*at < p->order_count && p->order[*at] == has->window);
        ++*at;
    }
    size_t wished = 0;
    for (size_t i = 0; i < WINDOWS; i++)
        wished += p->windows[i].id != 0;
    CHECK(mine == wished);
    CHECK(ws_client_take_reply(p->client, serial, &message));
}

static void program_check(struct program *p)
{
    CHECK(ws_client_state(p->client) == WS_CLIENT_READY);
    CHECK(p->commit_count == 0 && p->create == 0 && p->downs == 0);
    CHECK(memcmp(&p->peer->cursor, &p->cursor, sizeof p->cursor) == 0);
    for (size_t i = 0; i < SURFACES; i++) {
        uint32_t number = p->surfaces[i].number;
        if (number == 0)
            continue;
        CHECK(surface_held(p->peer, number));
        CHECK(ws_client_surface_free(p->client, number) == !surface_wished(p, number));
    }
    windows_check(p);
}

static void session(uint64_t number)
{
    unsigned long before = failures;
    state = UINT64_C(88172645463325252) ^ number * UINT64_C(0x9E3779B97F4A7C15);
    for (int i = 0; i < 9; i++)
        any(2);
    memset(P, 0, sizeof P);
    forgotten_count = 0;
    buttons_down = 0;
    keys_down = 0;
    failing = any(3) != 0;
    machine_start(EPOCH);
    for (size_t i = 0; i < PROGRAMS; i++) {
        struct ws_client_host host = {&P[i], client_send, client_forget};
        P[i].pid = 100 + (uint32_t)i;
        P[i].client = ws_client_create(&host);
        program_connect(&P[i]);
    }
    M.during = during_step;
    for (int i = 0; i < STEPS; i++)
        step();
    M.during = NULL;

    // No more trouble: everything comes to rest.
    failing = false;
    for (size_t i = 0; i < PROGRAMS; i++) {
        if (P[i].peer == NULL)
            program_connect(&P[i]);
        peer_reads(P[i].peer, -1);
    }
    carry_all();
    for (int round = 0; round < 6; round++) {
        for (size_t i = 0; i < PROGRAMS; i++)
            program_commit(&P[i]); // mends what was refused, too
        for (int i = 0; i < 4; i++) {
            carry_all();
            refresh();
        }
        carry_all();
    }
    for (uint16_t i = 0; i < 3; i++)
        button(i, false);
    carry_all();
    // A key tells whom the server has active: that program was told, and no other.
    P[0].keys = 0;
    P[1].keys = 0;
    key_input(9, true);
    carry_all();
    size_t surfaces = 0;
    for (size_t i = 0; i < PROGRAMS; i++) {
        CHECK(P[i].active == ((P[i].keys >> 9 & 1) != 0));
        program_check(&P[i]);
        for (size_t k = 0; k < SURFACES; k++)
            surfaces += P[i].surfaces[k].number != 0;
    }
    CHECK(M.surface_count == surfaces);
    picture_check();

    machine_stop();
    for (size_t i = 0; i < PROGRAMS; i++) {
        ws_client_destroy(P[i].client);
        while (P[i].out.count > 0)
            wire_drop(&P[i].out);
        while (P[i].in.count > 0)
            wire_drop(&P[i].in);
    }
    while (forgotten_count > 0)
        free(forgotten[--forgotten_count]);
    if (failures != before)
        fprintf(stderr, "in session %llu\n", (unsigned long long)number);
}

int main(int argc, char **argv)
{
    uint64_t count = argc > 1 ? strtoull(argv[1], NULL, 10) : 200;
    uint64_t first = argc > 2 ? strtoull(argv[2], NULL, 10) : 1;
    for (uint64_t i = 0; i < count && failures == 0; i++)
        session(first + i);
    printf("skylight_joined fuzz: %llu sessions, %zu losses, %zu refusals, %lu failed\n",
           (unsigned long long)count, losses, refusals, failures);
    CHECK(losses > 0 && refusals > 0);
    return failures != 0;
}
