// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "stand.h"

struct stand S;

// Room for one more of anything.
static void *grown(void *items, size_t count, size_t *capacity, size_t size)
{
    if (count < *capacity)
        return items;
    *capacity = *capacity == 0 ? 64 : *capacity * 2;
    items = __real_realloc(items, *capacity * size);
    if (items == NULL)
        abort();
    return items;
}

// ---- a scene ----

struct scene_window *scene_find(const struct scene *scene, ws_window_id id)
{
    for (size_t i = 0; i < scene->count; i++) {
        if (scene->windows[i].id == id)
            return &scene->windows[i];
    }
    return NULL;
}

void scene_add(struct scene *scene, ws_window_id id)
{
    if (scene->count == scene->capacity) {
        scene->windows =
            grown(scene->windows, scene->count, &scene->capacity, sizeof *scene->windows);
        scene->order = __real_realloc(scene->order, scene->capacity * sizeof *scene->order);
        if (scene->order == NULL)
            abort();
    }
    struct scene_window *window = &scene->windows[scene->count++];
    memset(window, 0, sizeof *window);
    window->id = id;
    window->info.window = id;
    window->info.alpha = 1.0f;
}

static size_t order_place(const struct scene *scene, ws_window_id id)
{
    size_t at = 0;
    while (at < scene->order_count && scene->order[at] != id)
        at++;
    return at;
}

static void order_out(struct scene *scene, ws_window_id id)
{
    size_t at = order_place(scene, id);
    if (at == scene->order_count)
        return;
    scene->order_count--;
    memmove(&scene->order[at], &scene->order[at + 1],
            (scene->order_count - at) * sizeof *scene->order);
}

static void scene_order(struct scene *scene, struct scene_window *window, uint32_t place,
                        ws_window_id relative)
{
    order_out(scene, window->id);
    window->info.on_screen = place != WS_PLACE_OUT;
    if (place == WS_PLACE_OUT)
        return;
    window->was_shown = true;
    size_t at = order_place(scene, relative);
    if (at == scene->order_count) // 0, or not one of these windows
        at = place == WS_PLACE_ABOVE ? 0 : scene->order_count;
    else if (place == WS_PLACE_BELOW)
        at++;
    memmove(&scene->order[at + 1], &scene->order[at],
            (scene->order_count - at) * sizeof *scene->order);
    scene->order[at] = window->id;
    scene->order_count++;
}

void scene_apply(struct scene *scene, const struct ws_op *op)
{
    struct scene_window *window = scene_find(scene, op->window);
    if (window == NULL)
        return;
    switch (op->kind) {
    case WS_OP_SET_BOUNDS:
        window->info.bounds = op->u.bounds;
        break;
    case WS_OP_SET_LEVEL:
        window->info.level = op->u.level;
        break;
    case WS_OP_SET_ALPHA:
        window->info.alpha = op->u.alpha < 0 ? 0 : op->u.alpha > 1 ? 1 : op->u.alpha;
        break;
    case WS_OP_SET_FLAGS:
        window->info.flags = op->u.flags;
        break;
    case WS_OP_SET_SURFACE:
        window->surface = op->u.contents.surface;
        break;
    case WS_OP_ORDER:
        scene_order(scene, window, op->u.order.place, op->u.order.relative);
        break;
    default:
        order_out(scene, window->id);
        *window = scene->windows[--scene->count];
        break;
    }
}

bool scene_same(const struct scene *a, const struct scene *b)
{
    if (a->count != b->count || a->order_count != b->order_count)
        return false;
    for (size_t i = 0; i < a->order_count; i++) {
        if (a->order[i] != b->order[i])
            return false;
    }
    for (size_t i = 0; i < a->count; i++) {
        const struct scene_window *one = &a->windows[i];
        // Most often they lie at the same place.
        const struct scene_window *other =
            b->windows[i].id == one->id ? &b->windows[i] : scene_find(b, one->id);
        if (other == NULL || one->surface != other->surface || one->was_shown != other->was_shown ||
            memcmp(&one->info.bounds, &other->info.bounds, sizeof one->info.bounds) != 0 ||
            one->info.level != other->info.level || one->info.alpha != other->info.alpha ||
            one->info.flags != other->info.flags || one->info.on_screen != other->info.on_screen)
            return false;
    }
    return true;
}

bool scene_shows(const struct scene *scene, uint32_t surface)
{
    for (size_t i = 0; i < scene->count; i++) {
        if (scene->windows[i].surface == surface)
            return true;
    }
    return false;
}

void scene_free(struct scene *scene)
{
    free(scene->windows);
    free(scene->order);
    memset(scene, 0, sizeof *scene);
}

static struct scene scene_copy(const struct scene *scene)
{
    struct scene copy = {0};
    while (copy.capacity < scene->count + 1)
        copy.windows = grown(copy.windows, copy.capacity, &copy.capacity, sizeof *copy.windows);
    copy.order = __real_malloc(copy.capacity * sizeof *copy.order);
    if (copy.order == NULL)
        abort();
    if (scene->count > 0) {
        memcpy(copy.windows, scene->windows, scene->count * sizeof *copy.windows);
        memcpy(copy.order, scene->order, scene->order_count * sizeof *copy.order);
    }
    copy.count = scene->count;
    copy.order_count = scene->order_count;
    return copy;
}

// ---- the host ----

size_t stand_open(void)
{
    return S.sent_count - S.answered;
}

const struct ws_message *stand_sent(size_t back)
{
    static const struct ws_message none;
    return back < S.sent_count ? &S.sent[S.sent_count - 1 - back].message : &none;
}

static bool host_send(void *context, const void *bytes, size_t length, void *memory)
{
    CHECK(context == &S);
    CHECK(S.up); // nothing after a failure
    if (S.sends_left == 0) {
        S.up = false;
        return false;
    }
    if (S.sends_left > 0)
        S.sends_left--;
    S.sent = grown(S.sent, S.sent_count, &S.sent_capacity, sizeof *S.sent);
    struct sent *sent = &S.sent[S.sent_count++];
    memset(sent, 0, sizeof *sent);
    sent->bytes = __real_malloc(length);
    if (sent->bytes == NULL)
        abort();
    memcpy(sent->bytes, bytes, length);
    sent->length = length;
    sent->memory = memory;
    CHECK(ws_wire_decode(sent->bytes, length, &sent->message) == WS_OK);
    CHECK(sent->message.type < WS_MSG_WELCOME && sent->message.serial != 0);
    CHECK((memory != NULL) == (sent->message.type == WS_MSG_ADD_SURFACE));
    if (S.sent_count > 1)
        CHECK(sent->message.serial == stand_sent(1)->serial + 1);
    CHECK((sent->message.type == WS_MSG_HELLO) == (S.sent_count == 1));
    CHECK(stand_open() <= 1024); // or the server would end it
    if (sent->message.type == WS_MSG_RESTORE_WINDOW)
        CHECK(stand_open() <= 256);
    return true;
}

static void host_forget(void *context, void *memory)
{
    CHECK(context == &S);
    CHECK((uintptr_t)memory > 0 && (uintptr_t)memory <= S.next_memory);
    S.forgotten++;
}

// ---- the server ----

enum ws_status stand_give(const struct ws_message *message)
{
    uint8_t *bytes = __real_malloc(256); // of exactly the length, so that a read past it is seen
    if (bytes == NULL)
        abort();
    size_t length = ws_wire_encode(message, bytes, 256);
    CHECK(length != 0);
    bytes = __real_realloc(bytes, length);
    enum ws_status status = ws_client_receive(S.client, bytes, length);
    if (status == WS_ERR_NO_MEMORY) { // nothing was done: again, as ws_client.h says
        CHECK(alloc_failed);
        status = ws_client_receive(S.client, bytes, length);
    }
    free(bytes);
    return status;
}

static void give(const struct ws_message *message)
{
    if (S.up)
        CHECK(stand_give(message) == WS_OK);
}

enum ws_status stand_event(struct ws_event event)
{
    struct ws_message message = {.type = WS_MSG_EVENT};
    event.number = S.next_event + 1;
    message.u.event = event;
    enum ws_status status = stand_give(&message);
    if (status == WS_OK)
        S.next_event++;
    return status;
}

static void stand_active(bool active)
{
    if (S.active == active)
        return;
    S.active = active;
    if (!S.up)
        return;
    struct ws_event event = {.type = active ? WS_EVENT_APP_ACTIVATED : WS_EVENT_APP_DEACTIVATED,
                             .time_ns = 5};
    enum ws_status status = stand_event(event);
    if (status == WS_ERR_LIMIT) {
        program_read();
        status = stand_event(event);
    }
    CHECK(status == WS_OK);
}

static struct stand_surface *surface_find(uint32_t number)
{
    for (size_t i = 0; i < S.surface_count; i++) {
        if (S.surfaces[i].number == number && !S.surfaces[i].removed)
            return &S.surfaces[i];
    }
    return NULL;
}

static bool surface_shown(uint32_t number)
{
    return S.cursor.surface == number || scene_shows(&S.scene, number);
}

static void surfaces_hold(void)
{
    for (size_t i = S.surface_count; i > 0; i--) {
        struct stand_surface *surface = &S.surfaces[i - 1];
        bool shown = surface_shown(surface->number);
        if (shown)
            surface->held = true;
        else if (surface->removed)
            *surface = S.surfaces[--S.surface_count];
    }
}

void stand_release(void)
{
    for (size_t i = 0; i < S.surface_count; i++) {
        struct stand_surface *surface = &S.surfaces[i];
        if (!surface->held || surface_shown(surface->number))
            continue;
        surface->held = false;
        struct ws_message message = {.type = WS_MSG_SURFACE_RELEASED};
        message.u.released.surface = surface->number;
        message.u.released.commit_serial = S.last_applied;
        give(&message);
    }
}

static enum ws_status op_check(const struct scene *scene, const struct ws_op *op)
{
    const struct scene_window *window = scene_find(scene, op->window);
    if (window == NULL)
        return WS_ERR_NOT_FOUND;
    if (op->kind == WS_OP_SET_SURFACE && op->u.contents.surface != 0) {
        const struct stand_surface *surface = surface_find(op->u.contents.surface);
        if (surface == NULL)
            return WS_ERR_NOT_FOUND;
        struct ws_rect damage = op->u.contents.damage;
        if (surface->width != op->u.contents.width || surface->height != op->u.contents.height ||
            damage.x < 0 || damage.y < 0 || damage.width < 0 || damage.height < 0 ||
            damage.x + damage.width > (int32_t)surface->width ||
            damage.y + damage.height > (int32_t)surface->height)
            return WS_ERR_INVALID;
    }
    if (op->kind == WS_OP_SET_FLAGS && (op->u.flags & ~WS_WINDOW_FLAGS_ALL) != 0)
        return WS_ERR_INVALID;
    if (op->kind == WS_OP_SET_BOUNDS && !ws_rect_valid(op->u.bounds))
        return WS_ERR_INVALID;
    if (op->kind == WS_OP_ORDER && op->u.order.relative != 0 && op->u.order.relative != FOREIGN) {
        const struct scene_window *beside = scene_find(scene, op->u.order.relative);
        if (beside == NULL)
            return WS_ERR_NOT_FOUND;
        if (beside->info.on_screen == 0 || beside == window)
            return WS_ERR_INVALID;
    }
    return WS_OK;
}

static enum ws_status commit_apply(const struct ws_message *message, uint32_t *at)
{
    struct scene after = scene_copy(&S.scene);
    enum ws_status status = WS_OK;
    struct ws_op op;
    size_t offset = 0;
    CHECK(message->u.commit.count > 0);
    for (uint32_t i = 0; status == WS_OK && ws_wire_next_op(message, &offset, &op); i++) {
        *at = i;
        status = op_check(&after, &op);
        if (status == WS_OK)
            scene_apply(&after, &op);
    }
    if (status != WS_OK) {
        scene_free(&after);
        return status;
    }
    *at = 0;
    scene_free(&S.scene);
    S.scene = after;
    if (scene_find(&S.scene, S.key) == NULL)
        S.key = 0;
    S.last_applied = message->serial;
    surfaces_hold();
    return WS_OK;
}

static enum ws_status surface_add(const struct ws_surface_info *info)
{
    for (size_t i = 0; i < S.surface_count; i++) {
        if (S.surfaces[i].number == info->surface)
            return WS_ERR_INVALID;
    }
    S.surfaces = grown(S.surfaces, S.surface_count, &S.surface_capacity, sizeof *S.surfaces);
    S.surfaces[S.surface_count++] = (struct stand_surface){
        .number = info->surface, .width = info->width, .height = info->height};
    return WS_OK;
}

static enum ws_status surface_remove(uint32_t number)
{
    struct stand_surface *surface = surface_find(number);
    if (surface == NULL)
        return WS_ERR_NOT_FOUND;
    CHECK(!scene_shows(&S.scene, number) || S.refused); // the commit that replaces it came first
    if (surface_shown(number))
        surface->removed = true;
    else
        *surface = S.surfaces[--S.surface_count];
    return WS_OK;
}

static void ticket_make(ws_window_id id, uint8_t out[WS_WIRE_TOKEN_SIZE])
{
    for (size_t i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        out[i] = (uint8_t)(id * 7 + i);
}

static void token_make(uint32_t epoch, ws_client_id number, uint8_t out[WS_WIRE_TOKEN_SIZE])
{
    for (size_t i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        out[i] = (uint8_t)(epoch * 31 + number * 5 + i);
}

static void hello_check(const struct ws_message *message)
{
    static const uint8_t none[WS_WIRE_TOKEN_SIZE];
    uint8_t expected[WS_WIRE_TOKEN_SIZE];
    CHECK(message->u.hello.version_min <= WS_WIRE_VERSION &&
          message->u.hello.version_max == WS_WIRE_VERSION);
    CHECK(message->u.hello.former_client == S.number);
    CHECK(message->u.hello.former_epoch == S.greeted);
    token_make(S.greeted, S.number, expected);
    CHECK(memcmp(message->u.hello.former_token, S.number == 0 ? none : expected,
                 WS_WIRE_TOKEN_SIZE) == 0);
}

static void list_give(const struct ws_message *message, struct ws_message *answer)
{
    bool windows = message->type == WS_MSG_LIST_WINDOWS;
    size_t count = S.displays;
    size_t off = 0;
    if (windows)
        count = message->u.list.all ? S.scene.count : S.scene.order_count;
    answer->u.reply.value = (uint32_t)count;
    give(answer);
    for (size_t i = 0; i < count; i++) {
        struct ws_message entry = {.type = WS_MSG_DISPLAY_INFO, .serial = message->serial};
        entry.u.display = (struct ws_display){(uint32_t)i + 1, {0, 0, 64, 48}, 1, 60000};
        if (windows) {
            entry.type = WS_MSG_WINDOW_INFO;
            while (i >= S.scene.order_count && S.scene.windows[off].info.on_screen != 0)
                off++;
            entry.u.info = i < S.scene.order_count ? scene_find(&S.scene, S.scene.order[i])->info
                                                   : S.scene.windows[off++].info;
            entry.u.info.client = S.number;
        }
        give(&entry);
    }
}

bool stand_answer(enum ws_status status)
{
    if (!S.up || S.answered == S.sent_count)
        return false;
    // What is sent meanwhile can move the list, but not the bytes.
    struct ws_message message = S.sent[S.answered++].message;
    struct ws_message answer = {.type = WS_MSG_REPLY, .serial = message.serial};
    bool told = status != WS_OK;
    uint32_t value = 0;
    bool applied = false;
    int activity = -1;
    if (status == WS_OK) {
        switch (message.type) {
        case WS_MSG_HELLO:
            hello_check(&message);
            S.number++;
            S.greeted = S.epoch;
            answer.type = WS_MSG_WELCOME;
            answer.u.welcome.version = WS_WIRE_VERSION;
            answer.u.welcome.client = S.number;
            answer.u.welcome.epoch = S.epoch;
            token_make(S.epoch, S.number, answer.u.welcome.token);
            break;
        case WS_MSG_CREATE_WINDOW:
            answer.type = WS_MSG_WINDOW_CREATED;
            answer.u.ticket.window = S.epoch << 24 | ++S.next_window;
            ticket_make(answer.u.ticket.window, answer.u.ticket.ticket);
            scene_add(&S.scene, answer.u.ticket.window);
            break;
        case WS_MSG_RESTORE_WINDOW: {
            uint8_t ticket[WS_WIRE_TOKEN_SIZE];
            ticket_make(message.u.ticket.window, ticket);
            CHECK(memcmp(ticket, message.u.ticket.ticket, sizeof ticket) == 0);
            CHECK(scene_find(&S.scene, message.u.ticket.window) == NULL);
            scene_add(&S.scene, message.u.ticket.window);
            value = message.u.ticket.window;
            break;
        }
        case WS_MSG_COMMIT:
            status = commit_apply(&message, &value);
            applied = status == WS_OK;
            break;
        case WS_MSG_QUERY_WINDOW: {
            const struct scene_window *window = scene_find(&S.scene, message.u.window.window);
            if (window == NULL) {
                status = WS_ERR_NOT_FOUND;
                told = true;
                break;
            }
            answer.type = WS_MSG_WINDOW_INFO;
            answer.u.info = window->info;
            answer.u.info.client = S.number;
            answer.u.info.pid = 77;
            break;
        }
        case WS_MSG_LIST_WINDOWS:
        case WS_MSG_LIST_DISPLAYS:
            list_give(&message, &answer);
            return true;
        case WS_MSG_ADD_SURFACE:
            status = surface_add(&message.u.add_surface);
            value = message.u.add_surface.surface;
            break;
        case WS_MSG_REMOVE_SURFACE:
            status = surface_remove(message.u.surface.surface);
            value = message.u.surface.surface;
            break;
        case WS_MSG_SET_KEY_WINDOW:
            if (message.u.window.window != 0 &&
                scene_find(&S.scene, message.u.window.window) == NULL)
                status = WS_ERR_NOT_FOUND;
            else
                S.key = message.u.window.window;
            break;
        case WS_MSG_SET_CURSOR:
            if (message.u.cursor.shape == WS_CURSOR_SURFACE &&
                surface_find(message.u.cursor.surface) == NULL) {
                status = WS_ERR_NOT_FOUND;
                break;
            }
            S.cursor = message.u.cursor;
            S.last_applied = message.serial;
            value = message.u.cursor.surface;
            surfaces_hold();
            break;
        default:
            CHECK(message.type == WS_MSG_ACTIVATE);
            activity = (int)message.u.activate.active;
            break;
        }
        // A client asks for nothing impossible unless something was refused before. A window
        // that the program destroyed while its key message was on its way is no mistake.
        CHECK(status == WS_OK || S.refused || told || message.type == WS_MSG_SET_KEY_WINDOW);
    }
    if (status != WS_OK) {
        if (message.type != WS_MSG_COMMIT)
            value = message.type == WS_MSG_ADD_SURFACE ? 99999 : 0; // the client puts the number
        if (!told || message.type != WS_MSG_QUERY_WINDOW)
            S.refused = true;
        S.refusals++;
    }
    if (answer.type == WS_MSG_REPLY) {
        answer.u.reply.status = status;
        answer.u.reply.value = value;
    }
    if (applied) {
        S.owed = grown(S.owed, S.owed_count, &S.owed_capacity, sizeof *S.owed);
        S.owed[S.owed_count++].serial = message.serial;
        CHECK(S.owed_count <= WS_PRESENTED_MAX);
    }
    give(&answer);
    if (activity >= 0)
        stand_active(activity == 1);
    return true;
}

void stand_answer_all(void)
{
    while (stand_answer(WS_OK)) {
    }
}

bool stand_present_one(uint64_t time)
{
    if (!S.up || S.owed_count == 0)
        return false;
    struct ws_message message = {.type = WS_MSG_PRESENTED};
    message.u.presented.commit_serial = S.owed[0].serial;
    message.u.presented.time_ns = time;
    memmove(&S.owed[0], &S.owed[1], --S.owed_count * sizeof S.owed[0]);
    give(&message);
    return true;
}

void stand_present(uint64_t time)
{
    while (stand_present_one(time)) {
    }
}

void stand_settle(void)
{
    for (;;) {
        size_t before = S.sent_count;
        program_commit();
        stand_answer_all();
        stand_present(9);
        stand_release();
        program_read();
        if (S.sent_count == before && stand_open() == 0)
            return;
    }
}

static void server_clear(void)
{
    for (size_t i = 0; i < S.sent_count; i++)
        free(S.sent[i].bytes);
    S.sent_count = 0;
    S.answered = 0;
    scene_free(&S.scene);
    S.surface_count = 0;
    S.owed_count = 0;
    S.cursor = (struct ws_cursor){0};
    S.key = 0;
    S.active = false;
    S.refused = false;
    S.up = false;
}

void stand_connect(void)
{
    S.up = true;
    CHECK(ws_client_connected(S.client) == WS_OK || !S.up);
}

void stand_lose(bool restart)
{
    server_clear();
    if (restart) {
        S.epoch++;
        S.next_window = 0;
        S.next_event = 0;
    }
    ws_client_lost(S.client);
    CHECK(ws_client_state(S.client) == WS_CLIENT_OFFLINE);
}

void stand_start(void)
{
    static const struct ws_client_host host = {&S, host_send, host_forget};
    memset(&S, 0, sizeof S);
    S.epoch = 7;
    S.sends_left = -1;
    S.displays = 1;
    S.client = ws_client_create(&host);
    if (S.client == NULL)
        abort();
}

void stand_ready(void)
{
    stand_start();
    stand_connect();
    stand_answer_all();
    CHECK(ws_client_state(S.client) == WS_CLIENT_READY);
    program_read();
    program_forget();
}

void stand_stop(void)
{
    ws_client_destroy(S.client);
    CHECK(S.forgotten == S.memories); // each once
    server_clear();
    scene_free(&S.wished);
    free(S.sent);
    free(S.surfaces);
    free(S.owed);
    free(S.notices);
    free(S.commits);
    memset(&S, 0, sizeof S);
}

// ---- the program ----

// The input a program is given must make sense for itself, whatever became of the server.
static void event_note(const struct ws_event *event)
{
    uint32_t button = 1u << (event->button % 32);
    uint32_t key = 1u << (event->key_code % 32);
    CHECK(event->number != 0);
    switch (event->type) {
    case WS_EVENT_MOUSE_DOWN:
        S.downs |= button;
        break;
    case WS_EVENT_MOUSE_UP:
        S.downs &= ~button;
        break;
    case WS_EVENT_KEY_DOWN:
        S.keys |= key;
        break;
    case WS_EVENT_KEY_UP:
        S.keys &= ~key;
        break;
    case WS_EVENT_MOUSE_ENTERED:
        S.entered = event->window;
        break;
    case WS_EVENT_MOUSE_EXITED:
        // Of a window that was destroyed meanwhile it may be left over.
        CHECK(S.entered == event->window || ws_client_window(S.client, event->window) == NULL);
        S.entered = 0;
        break;
    case WS_EVENT_APP_ACTIVATED:
    case WS_EVENT_APP_DEACTIVATED:
        CHECK(S.told_active == (event->type == WS_EVENT_APP_DEACTIVATED));
        S.told_active = !S.told_active;
        break;
    default:
        break;
    }
}

static void surface_refused(uint32_t number)
{
    for (size_t i = 0; i < S.wished.count; i++) {
        if (S.wished.windows[i].surface == number)
            S.wished.windows[i].surface = 0;
    }
}

// Every commit that got a serial has one end. false: it is none of the program's.
static bool commit_end(uint32_t serial)
{
    for (size_t i = S.commit_count; i > 0; i--) {
        if (S.commits[i - 1] != serial)
            continue;
        S.commits[i - 1] = S.commits[--S.commit_count];
        return true;
    }
    return false;
}

void program_read(void)
{
    struct ws_message message;
    while (ws_client_next_notice(S.client, &message)) {
        if (message.type == WS_MSG_EVENT)
            event_note(&message.u.event);
        else if (message.type == WS_MSG_PRESENTED)
            CHECK(commit_end(message.u.presented.commit_serial));
        else if (message.type == WS_MSG_SURFACE_RELEASED)
            CHECK(ws_client_surface_free(S.client, message.u.released.surface));
        else if (message.type == WS_MSG_WINDOW_INFO && message.serial == 0) {
            CHECK(message.u.info.client == 0);
            struct ws_op end = op_destroy(message.u.info.window);
            CHECK(ws_client_window(S.client, end.window) == NULL);
            scene_apply(&S.wished, &end);
        }
        else if (message.type == WS_MSG_REPLY) {
            CHECK(message.u.reply.status != WS_OK && message.serial != 0);
            // Of a commit the value is an index, of a surface its number, and else 0.
            if (!commit_end(message.serial) && message.u.reply.value != 0)
                surface_refused(message.u.reply.value);
        }
        S.notices = grown(S.notices, S.notice_count, &S.notice_capacity, sizeof *S.notices);
        S.notices[S.notice_count++] = message;
    }
}

bool program_told(uint16_t type, struct ws_message *out)
{
    program_read();
    for (size_t i = 0; i < S.notice_count; i++) {
        if (S.notices[i].type != type)
            continue;
        if (out != NULL)
            *out = S.notices[i];
        S.notice_count--;
        memmove(&S.notices[i], &S.notices[i + 1], (S.notice_count - i) * sizeof S.notices[0]);
        return true;
    }
    return false;
}

void program_forget(void)
{
    S.notice_count = 0;
}

ws_window_id program_window(void)
{
    uint32_t serial = 0;
    struct ws_message answer;
    CHECK(ws_client_request(S.client, WS_MSG_CREATE_WINDOW, 0, &serial) == WS_OK);
    stand_answer_all();
    CHECK(ws_client_take_reply(S.client, serial, &answer));
    CHECK(answer.type == WS_MSG_REPLY && answer.u.reply.status == WS_OK);
    scene_add(&S.wished, answer.u.reply.value);
    return answer.u.reply.value;
}

uint32_t program_surface(uint32_t width, uint32_t height)
{
    uint32_t surface = 0;
    void *memory = (void *)++S.next_memory; // a name, never followed
    enum ws_status status =
        ws_client_add_surface(S.client, memory, width, height, width * 4, &surface);
    CHECK(status == WS_OK || alloc_failed);
    S.memories += status == WS_OK;
    return surface;
}

enum ws_status program_change(struct ws_op op)
{
    enum ws_status status = ws_client_change(S.client, &op);
    if (status != WS_OK)
        return status;
    // One that could not be restored may not have been read yet.
    if (op.kind == WS_OP_ORDER && ws_client_window(S.client, op.u.order.relative) == NULL)
        op.u.order.relative = 0;
    scene_apply(&S.wished, &op);
    return status;
}

uint32_t program_commit(void)
{
    uint32_t serial = 0;
    enum ws_status status = ws_client_commit(S.client, &serial);
    CHECK(status == WS_OK || (status == WS_ERR_NO_MEMORY && alloc_failed));
    if (serial != 0) {
        S.commits = grown(S.commits, S.commit_count, &S.commit_capacity, sizeof *S.commits);
        S.commits[S.commit_count++] = serial;
    }
    return serial;
}

enum ws_status program_remove(uint32_t surface)
{
    return ws_client_remove_surface(S.client, surface);
}

struct ws_op op_bounds(ws_window_id window, int32_t x, int32_t y, int32_t width, int32_t height)
{
    struct ws_op op = {.kind = WS_OP_SET_BOUNDS, .window = window};
    op.u.bounds = (struct ws_rect){x, y, width, height};
    return op;
}

struct ws_op op_order(ws_window_id window, uint32_t place, ws_window_id relative)
{
    struct ws_op op = {.kind = WS_OP_ORDER, .window = window};
    op.u.order.place = place;
    op.u.order.relative = relative;
    return op;
}

struct ws_op op_level(ws_window_id window, int32_t level)
{
    struct ws_op op = {.kind = WS_OP_SET_LEVEL, .window = window};
    op.u.level = level;
    return op;
}

struct ws_op op_alpha(ws_window_id window, float alpha)
{
    struct ws_op op = {.kind = WS_OP_SET_ALPHA, .window = window};
    op.u.alpha = alpha;
    return op;
}

struct ws_op op_flags(ws_window_id window, uint32_t flags)
{
    struct ws_op op = {.kind = WS_OP_SET_FLAGS, .window = window};
    op.u.flags = flags;
    return op;
}

struct ws_op op_destroy(ws_window_id window)
{
    return (struct ws_op){.kind = WS_OP_DESTROY, .window = window};
}

struct ws_op op_surface(ws_window_id window, uint32_t surface, uint32_t width, uint32_t height)
{
    struct ws_op op = {.kind = WS_OP_SET_SURFACE, .window = window};
    op.u.contents.surface = surface;
    op.u.contents.width = width;
    op.u.contents.height = height;
    op.u.contents.damage = (struct ws_rect){0, 0, (int32_t)width, (int32_t)height};
    return op;
}
