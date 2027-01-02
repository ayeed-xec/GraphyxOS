// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How it holds together (ADR-590 to ADR-593):
//
//   - what a call must send is put in order in the client's outbox, and the end of the call
//     sends it. Everything in an outbox has its memory before the change that causes it: an
//     answer and a commit take theirs when the message is read, a notice lies in its window,
//     surface or client. So nothing can be lost for want of memory, and what a client that does
//     not read can make the server hold is bounded by what it may have;
//   - a call that changes the windows ends in scene_settle, which hands on what the scene has to
//     report. Which windows are seen depends on everybody's, so that is found once a frame and
//     not at every commit (visibility_settle). Whatever changes it makes a frame due;
//   - what could not be done for want of memory, and has nobody to be told, is done by a later
//     call (catch_up).

#include "ws_server.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../shared/ws_table.h"
#include "ws_book.h"
#include "ws_scene.h"
#include "ws_screen.h"

#define PROGRAMS_REMEMBERED_MAX 4096u
#define ANSWER_BYTES_MAX 80u // every message but COMMIT and EVENT fits
#define EVENT_BYTES_MAX 128u
#define ARROW_WIDTH 12
#define ARROW_HEIGHT 19

// ---- what the server knows ----

enum notice_kind {
    NOTICE_ANSWER,    // struct answer
    NOTICE_LIST,      // struct list_answer
    NOTICE_PRESENTED, // struct commit
    NOTICE_VISIBILITY,
    NOTICE_RELEASED,
    NOTICE_DISPLAYS_CHANGED,
};

// Something for a client. `link` comes first, so that a link is its notice, and the notice comes
// first in what it is a part of, or is reached through `owner`.
struct notice {
    struct ws_link link;
    void *owner;
    enum notice_kind kind;
    bool waiting; // in an outbox
};

struct answer {
    struct notice notice;
    size_t length;
    uint8_t bytes[ANSWER_BYTES_MAX];
};

// The REPLY to a LIST and its entries: what was so when it was asked.
struct list_answer {
    struct notice notice;
    uint32_t serial;
    uint32_t count;
    uint32_t sent; // messages, the REPLY included
    size_t room;   // entries it has memory for, which count for the user
    bool replied;
    uint16_t type; // WS_MSG_WINDOW_INFO or WS_MSG_DISPLAY_INFO
    union {
        struct ws_window_info info;
        struct ws_display display;
    } entries[];
};

enum commit_state {
    COMMIT_NEEDS_FRAME,   // it changed the main display, which has no frame with it yet
    COMMIT_IN_FRAME,      // `frame` has it
    COMMIT_NEEDS_REFRESH, // it changed nothing there: the next refresh will do
};

// A commit that was applied, until its PRESENTED is sent.
struct commit {
    struct notice notice;
    uint32_t serial;
    enum commit_state state;
    uint64_t applied_at;
    uint64_t frame;
    uint64_t presented_at;
};

// Who has connections. It is forgotten with the last one.
struct user {
    uint32_t number; // the table's key
    uint32_t connections;
    uint32_t windows;
    uint32_t surfaces;
    size_t listed; // the `room` of lists not yet all sent
};

// A program is a process. It is remembered after its last connection for the count of the
// windows it made, or a new connection would be a way around the limit (ADR-591).
struct program {
    uint32_t version; // of its pid, the table's key
    uint32_t pid;
    uint32_t connections;
    uint32_t windows;
    uint32_t surfaces;
    uint32_t created;
    uint64_t glass;       // points of see-through layers in the layers built last,
    uint64_t glass_built; // which were those of this ws_server.layers_built
};

struct window {
    ws_window_id id; // the table's key
    bool visible;
    struct notice visibility;
    // A bit for each display, by its place: what was left out of its last frame (ADR-595).
    uint16_t contents_left_out;
    uint16_t shadow_left_out;
};

struct surface {
    uint32_t number; // the table's key
    struct ws_image image;
    bool shown;   // some window's contents
    bool cursor;  // of the client's cursor, also while another client is active
    bool removed; // unknown to the client, and unmapped when nothing uses it
    struct notice released;
};

struct client {
    ws_client_id id;           // the table's key
    struct ws_link flush_link; // in the server's `to_flush` while `to_flush`
    bool to_flush;
    struct program *program;
    struct user *user;
    bool greeted; // had its WELCOME
    bool refused; // had a REPLY to its HELLO instead
    bool full;    // `send` had no room; ws_server_writable comes
    bool gone;    // `send` said so; ws_server_disconnect comes
    uint32_t open_requests;
    uint32_t unpresented;   // commits, up to WS_PRESENTED_MAX
    struct ws_link outbox;  // of notices
    struct ws_link commits; // that wait for the display, oldest first
    struct ws_table windows;
    struct ws_table surfaces;
    struct ws_cursor cursor;
    struct surface *cursor_surface;
    struct notice displays_changed;
    struct list_answer *list; // not yet all sent
    struct ws_event event;    // that `send` had no room for, when has_event
    bool has_event;
    struct answer spare; // so that a request can be answered without memory
    bool spare_used;
};

struct ws_server {
    struct ws_server_config config;
    struct ws_server_host host;
    struct ws_scene *scene;
    struct ws_router *router;
    struct ws_table clients;
    struct ws_table programs;
    struct ws_table users;
    size_t programs_gone; // those without a connection
    ws_client_id last_client;
    size_t commits_waiting;  // in all clients' `commits`
    struct ws_link to_flush; // clients whose outbox this call put something in

    struct ws_screen *screens; // the main one first
    size_t screen_count;
    uint64_t last_frame;     // the latest name of a frame of any display, also of one that went
    struct ws_region damage; // scratch

    // The windows on screen, front to back, for the router and the compositor. The arrays have
    // room for every window there is, so that bringing them up to date cannot fail.
    const struct ws_window **front;
    struct ws_target *targets;
    size_t view_count;
    size_t view_capacity;
    size_t window_count;
    size_t surface_count;
    bool view_stale;
    struct ws_layer *layers;
    size_t layer_capacity;

    int32_t pointer_x;
    int32_t pointer_y;
    struct ws_rect cursor_place; // as last made dirty
    ws_client_id cursor_client;  // whose cursor that was
    bool hover_due;              // the router does not know of the last change yet
    bool activation_due;         // the active client went and the next one is not active yet
    uint32_t arrow[ARROW_WIDTH * ARROW_HEIGHT];
    struct ws_op ops[WS_WIRE_MAX_OPS];  // of the commit being read
    ws_window_id gone[WS_WIRE_MAX_OPS]; // the windows it destroyed
    uint64_t layers_built;              // how often, see program.glass
    bool composing;                     // only inputs may come
};

// ---- the outbox ----

static void notice_init(struct notice *notice, enum notice_kind kind, void *owner)
{
    notice->kind = kind;
    notice->owner = owner;
    notice->waiting = false;
}

// Takes a notice out of the outbox and frees what belongs to it alone.
static void notice_finish(struct client *c, struct notice *notice)
{
    if (notice->waiting)
        ws_list_remove(&notice->link);
    notice->waiting = false;
    switch (notice->kind) {
    case NOTICE_ANSWER:
        c->open_requests--;
        if (notice->owner == &c->spare)
            c->spare_used = false;
        else
            free(notice->owner);
        break;
    case NOTICE_LIST:
        c->open_requests--;
        c->user->listed -= c->list->room;
        c->list = NULL;
        free(notice->owner);
        break;
    case NOTICE_PRESENTED:
        c->unpresented--;
        free(notice->owner);
        break;
    case NOTICE_VISIBILITY:
    case NOTICE_RELEASED:
    case NOTICE_DISPLAYS_CHANGED:
        break;
    }
}

// Puts a notice last, also when it is waiting already: it then says something newer.
static void notice_post(struct ws_server *s, struct client *c, struct notice *notice)
{
    if (c->gone) {
        notice_finish(c, notice);
        return;
    }
    if (notice->waiting)
        ws_list_remove(&notice->link);
    notice->waiting = true;
    ws_list_append(&c->outbox, &notice->link);
    if (!c->to_flush) {
        c->to_flush = true;
        ws_list_append(&s->to_flush, &c->flush_link);
    }
}

static void outbox_clear(struct client *c)
{
    while (!ws_list_empty(&c->outbox))
        notice_finish(c, (struct notice *)c->outbox.next);
}

static struct answer *answer_new(struct client *c)
{
    struct answer *answer = malloc(sizeof *answer);
    if (answer == NULL) {
        if (c->spare_used)
            return NULL;
        c->spare_used = true;
        answer = &c->spare;
    }
    notice_init(&answer->notice, NOTICE_ANSWER, answer);
    answer->length = 0;
    c->open_requests++;
    return answer;
}

static void answer_post(struct ws_server *s, struct client *c, struct answer *answer,
                        const struct ws_message *message)
{
    answer->length = ws_wire_encode(message, answer->bytes, sizeof answer->bytes);
    notice_post(s, c, &answer->notice);
}

static void reply(struct ws_server *s, struct client *c, struct answer *answer, uint32_t serial,
                  enum ws_status status, uint32_t value)
{
    struct ws_message message = {.type = WS_MSG_REPLY, .serial = serial};
    message.u.reply.status = (uint32_t)status;
    message.u.reply.value = value;
    answer_post(s, c, answer, &message);
}

// Writes the next message of a notice.
static size_t notice_encode(const struct notice *notice, uint8_t *bytes, size_t capacity)
{
    struct ws_message message = {0};
    switch (notice->kind) {
    case NOTICE_ANSWER: {
        const struct answer *answer = notice->owner;
        memcpy(bytes, answer->bytes, answer->length);
        return answer->length;
    }
    case NOTICE_LIST: {
        const struct list_answer *list = notice->owner;
        message.serial = list->serial;
        if (!list->replied) {
            message.type = WS_MSG_REPLY;
            message.u.reply.value = list->count;
        }
        else {
            message.type = list->type;
            if (list->type == WS_MSG_WINDOW_INFO)
                message.u.info = list->entries[list->sent].info;
            else
                message.u.display = list->entries[list->sent].display;
        }
        break;
    }
    case NOTICE_PRESENTED: {
        const struct commit *commit = notice->owner;
        message.type = WS_MSG_PRESENTED;
        message.u.presented.commit_serial = commit->serial;
        message.u.presented.time_ns = commit->presented_at;
        break;
    }
    case NOTICE_VISIBILITY: {
        const struct window *window = notice->owner;
        message.type = WS_MSG_VISIBILITY;
        message.u.visibility.window = window->id;
        message.u.visibility.visible = window->visible;
        break;
    }
    case NOTICE_RELEASED: {
        const struct surface *surface = notice->owner;
        message.type = WS_MSG_SURFACE_RELEASED;
        message.u.surface.surface = surface->number;
        break;
    }
    case NOTICE_DISPLAYS_CHANGED:
        message.type = WS_MSG_DISPLAYS_CHANGED;
        break;
    }
    return ws_wire_encode(&message, bytes, capacity);
}

// The first message of a notice was sent. A list stays until its last one was.
static void notice_sent(struct client *c, struct notice *notice)
{
    if (notice->kind == NOTICE_LIST) {
        struct list_answer *list = notice->owner;
        if (!list->replied)
            list->replied = true;
        else
            list->sent++;
        if (list->sent < list->count)
            return;
    }
    notice_finish(c, notice);
}

static bool client_send(struct ws_server *s, struct client *c, const uint8_t *bytes, size_t length)
{
    switch (s->host.send(s->host.context, c->id, bytes, length)) {
    case WS_SEND_OK:
        return true;
    case WS_SEND_FULL:
        c->full = true;
        return false;
    case WS_SEND_GONE:
        break;
    }
    c->gone = true;
    c->has_event = false;
    outbox_clear(c);
    return false;
}

static void client_flush(struct ws_server *s, struct client *c)
{
    uint8_t bytes[EVENT_BYTES_MAX];
    if (c->full || c->gone)
        return;
    while (!ws_list_empty(&c->outbox)) {
        struct notice *notice = (struct notice *)c->outbox.next;
        if (!client_send(s, c, bytes, notice_encode(notice, bytes, sizeof bytes)))
            return;
        notice_sent(c, notice);
    }
    while (c->has_event || ws_router_next(s->router, c->id, &c->event)) {
        struct ws_message message = {.type = WS_MSG_EVENT};
        message.u.event = c->event;
        c->has_event = true;
        if (!client_send(s, c, bytes, ws_wire_encode(&message, bytes, sizeof bytes)))
            return;
        c->has_event = false;
    }
}

static void flush_done(struct client *c)
{
    if (c->to_flush)
        ws_list_remove(&c->flush_link);
    c->to_flush = false;
}

// Every call that can make something to send ends with this. Of a client that gets nothing it only
// sees that its queue is empty.
static void flush(struct ws_server *s)
{
    while (!ws_list_empty(&s->to_flush)) {
        struct ws_link *first = s->to_flush.next;
        struct client *c = WS_LINK_OWNER(first, struct client, flush_link);
        flush_done(c);
        client_flush(s, c);
    }
    for (ws_client_id id = ws_router_waiting(s->router, 0); id != 0;
         id = ws_router_waiting(s->router, id))
        client_flush(s, ws_table_find(&s->clients, id));
}

// ---- surfaces ----

static void surface_destroy(struct ws_server *s, struct client *c, struct surface *surface)
{
    if (surface->released.waiting)
        notice_finish(c, &surface->released);
    s->host.unmap_surface(s->host.context, c->id, surface->number);
    ws_table_remove(&c->surfaces, surface);
    c->program->surfaces--;
    c->user->surfaces--;
    s->surface_count--;
    free(surface);
}

static void surface_used(struct client *c, struct surface *surface, bool *use)
{
    *use = true;
    // A release that was not told yet is no longer so; another one will follow this use.
    if (surface->released.waiting)
        notice_finish(c, &surface->released);
}

static void surface_dropped(struct ws_server *s, struct client *c, struct surface *surface,
                            bool *use)
{
    *use = false;
    if (surface->shown || surface->cursor)
        return;
    if (surface->removed) {
        surface_destroy(s, c, surface);
        return;
    }
    notice_post(s, c, &surface->released);
}

// The surface when the client may use it: it was added and not removed since.
static struct surface *surface_known(const struct client *c, uint32_t number)
{
    struct surface *surface = ws_table_find(&c->surfaces, number);
    return surface == NULL || surface->removed ? NULL : surface;
}

// ---- displays ----

static bool screens_damage(struct ws_server *s, struct ws_rect rect, uint64_t now)
{
    bool main_display = false;
    for (size_t i = 0; i < s->screen_count; i++) {
        if (ws_screen_damage(&s->screens[i], rect, now) && i == 0)
            main_display = true;
    }
    return main_display;
}

static void view_refresh(struct ws_server *s)
{
    if (!s->view_stale)
        return;
    s->view_count = ws_scene_front_to_back(s->scene, s->front, s->view_capacity);
    for (size_t i = 0; i < s->view_count; i++) {
        const struct ws_window *window = s->front[i];
        s->targets[i] = (struct ws_target){window->id, window->client, window->bounds,
                                           (window->flags & WS_WINDOW_IGNORES_MOUSE) != 0};
    }
    s->view_stale = false;
}

static bool view_reserve(struct ws_server *s)
{
    if (s->window_count < s->view_capacity)
        return true;
    size_t capacity = s->view_capacity == 0 ? 16 : s->view_capacity * 2;
    const struct ws_window **front = realloc(s->front, capacity * sizeof *front);
    if (front == NULL)
        return false;
    s->front = front;
    struct ws_target *targets = realloc(s->targets, capacity * sizeof *targets);
    if (targets == NULL)
        return false;
    s->targets = targets;
    s->view_capacity = capacity;
    return true;
}

static void hover_update(struct ws_server *s, uint64_t now)
{
    view_refresh(s);
    s->hover_due =
        ws_router_scene_changed(s->router, now, s->targets, s->view_count) == WS_ERR_NO_MEMORY;
}

// Where the cursor of the active client is now, empty when none is shown.
static struct ws_rect cursor_rect(const struct ws_server *s, const struct client *c)
{
    struct ws_rect rect = {s->pointer_x, s->pointer_y, ARROW_WIDTH, ARROW_HEIGHT};
    if (c == NULL || c->cursor.shape == WS_CURSOR_ARROW)
        return rect;
    if (c->cursor.shape == WS_CURSOR_HIDDEN)
        return (struct ws_rect){0, 0, 0, 0};
    rect.x -= c->cursor.hot_x;
    rect.y -= c->cursor.hot_y;
    rect.width = (int32_t)(c->cursor_surface->image.width / c->cursor.scale);
    rect.height = (int32_t)(c->cursor_surface->image.height / c->cursor.scale);
    return rect;
}

// The pointer moved, another client is active, or, with new_picture, the active one set its
// cursor: the place the cursor leaves and the one it comes to are drawn again.
static void cursor_update(struct ws_server *s, bool new_picture, uint64_t now)
{
    const struct client *c = ws_table_find(&s->clients, ws_router_active(s->router));
    ws_client_id id = c == NULL ? 0 : c->id;
    struct ws_rect place = cursor_rect(s, c);
    struct ws_rect old = s->cursor_place;
    if (!new_picture && id == s->cursor_client && place.x == old.x && place.y == old.y &&
        place.width == old.width && place.height == old.height)
        return;
    screens_damage(s, old, now);
    screens_damage(s, place, now);
    s->cursor_place = place;
    s->cursor_client = id;
}

// ---- after the windows changed ----

static struct client *client_find(const struct ws_server *s, ws_client_id id)
{
    return ws_table_find(&s->clients, id);
}

#define PAUSE_WINDOWS 4096u // what is done for so many windows takes a few ms

// Lets the host hand on inputs while a frame is made. They change nothing that the frame reads: the
// cursor's layer is made before.
static void frame_pause(void *context)
{
    const struct ws_server *s = context;
    if (s->host.during_frame != NULL && s->composing)
        s->host.during_frame(s->host.context);
}

static enum ws_status visibility_settle(struct ws_server *s)
{
    enum ws_status status = ws_scene_update_visibility(s->scene);
    frame_pause(s);
    ws_window_id id;
    bool visible;
    for (size_t i = 1; ws_scene_next_visibility(s->scene, &id, &visible); i++) {
        if (i % PAUSE_WINDOWS == 0)
            frame_pause(s);
        struct client *c = client_find(s, ws_scene_find(s->scene, id)->client);
        struct window *window = ws_table_find(&c->windows, id);
        window->visible = visible;
        notice_post(s, c, &window->visibility);
    }
    return status;
}

// Hands on what else the scene has to report. True when the main display must be drawn again.
// `moved`: the pointer may now be over another window.
static bool scene_settle(struct ws_server *s, bool moved, uint64_t now)
{
    ws_client_id id;
    uint32_t number;
    while (ws_scene_next_released(s->scene, &id, &number)) {
        struct client *c = client_find(s, id);
        struct surface *surface = ws_table_find(&c->surfaces, number);
        surface_dropped(s, c, surface, &surface->shown);
    }
    bool main_display = false;
    if (ws_scene_take_damage(s->scene, &s->damage) == WS_OK) {
        for (size_t i = 0; i < s->damage.count; i++) {
            if (screens_damage(s, s->damage.rects[i], now))
                main_display = true;
        }
    }
    else {
        for (size_t i = 0; i < s->screen_count; i++)
            ws_screen_damage_all(&s->screens[i], now);
        main_display = s->screen_count > 0;
    }
    s->view_stale = true;
    if (moved)
        hover_update(s, now);
    return main_display;
}

// The client of the front window at level 0, other than `leaving`.
static ws_client_id next_active(struct ws_server *s, ws_client_id leaving)
{
    view_refresh(s);
    for (size_t i = 0; i < s->view_count; i++) {
        if (s->front[i]->level == 0 && s->front[i]->client != leaving)
            return s->front[i]->client;
    }
    return 0;
}

// Does what an earlier call had no memory for.
static void catch_up(struct ws_server *s, uint64_t now)
{
    if (s->activation_due) {
        if (ws_router_active(s->router) == 0 &&
            ws_router_activate(s->router, next_active(s, 0), now) == WS_ERR_NO_MEMORY)
            return;
        s->activation_due = false;
        cursor_update(s, false, now);
    }
    if (s->hover_due)
        hover_update(s, now);
}

// ---- PRESENTED ----

static void commit_present(struct ws_server *s, struct client *c, struct commit *commit,
                           uint64_t time)
{
    ws_list_remove(&commit->notice.link);
    s->commits_waiting--;
    commit->presented_at = time;
    notice_post(s, c, &commit->notice);
}

static bool commit_due(const struct commit *commit, uint64_t vsync_ns, uint64_t shown)
{
    switch (commit->state) {
    case COMMIT_NEEDS_FRAME:
        return false;
    case COMMIT_IN_FRAME:
        return shown != 0 && commit->frame <= shown;
    case COMMIT_NEEDS_REFRESH:
        return commit->applied_at < vsync_ns;
    }
    return false;
}

// A refresh of the main display.
static void commits_refresh(struct ws_server *s, uint64_t vsync_ns, uint64_t shown)
{
    for (size_t i = 0; i < s->clients.count && s->commits_waiting > 0; i++) {
        struct client *c = s->clients.items[i];
        for (struct ws_link *at = c->commits.next, *next; at != &c->commits; at = next) {
            struct commit *commit = ((struct notice *)at)->owner;
            next = at->next;
            if (commit_due(commit, vsync_ns, shown))
                commit_present(s, c, commit, vsync_ns);
        }
    }
}

// The main display has a new frame: every commit that waited for one is in it.
static void commits_framed(struct ws_server *s, uint64_t frame)
{
    for (size_t i = 0; i < s->clients.count && s->commits_waiting > 0; i++) {
        struct client *c = s->clients.items[i];
        for (struct ws_link *at = c->commits.next; at != &c->commits; at = at->next) {
            struct commit *commit = ((struct notice *)at)->owner;
            if (commit->state == COMMIT_NEEDS_FRAME) {
                commit->state = COMMIT_IN_FRAME;
                commit->frame = frame;
            }
        }
    }
}

// Another display is the main one, or none is.
static void commits_move(struct ws_server *s, uint64_t now)
{
    for (size_t i = 0; i < s->clients.count && s->commits_waiting > 0; i++) {
        struct client *c = s->clients.items[i];
        for (struct ws_link *at = c->commits.next, *next; at != &c->commits; at = next) {
            struct commit *commit = ((struct notice *)at)->owner;
            next = at->next;
            if (s->screen_count == 0)
                commit_present(s, c, commit, now);
            else // the frame was of the old one, and the new one may owe what this commit changed
                commit->state = COMMIT_NEEDS_FRAME;
        }
    }
}

// ---- connections ----

static struct program *program_join(struct ws_server *s, struct ws_program_id id)
{
    struct program *program = ws_table_find(&s->programs, id.version);
    if (program == NULL) {
        if (!ws_table_reserve(&s->programs, 1))
            return NULL;
        program = calloc(1, sizeof *program);
        if (program == NULL)
            return NULL;
        program->version = id.version;
        program->pid = id.pid;
        ws_table_add(&s->programs, program);
    }
    else if (program->connections == 0) {
        s->programs_gone--;
        // The kernel's versions start again after 2^32 processes: then it is another one.
        if (program->pid != id.pid) {
            program->pid = id.pid;
            program->created = 0;
        }
    }
    program->connections++;
    return program;
}

static void program_forget(struct ws_server *s, struct program *program)
{
    s->programs_gone--;
    ws_table_remove(&s->programs, program);
    free(program);
}

static void program_leave(struct ws_server *s, struct program *program)
{
    if (--program->connections > 0)
        return;
    s->programs_gone++;
    if (program->created == 0) {
        program_forget(s, program);
        return;
    }
    if (s->programs_gone <= PROGRAMS_REMEMBERED_MAX)
        return;
    struct program *least = program;
    for (size_t i = 0; i < s->programs.count; i++) {
        struct program *other = s->programs.items[i];
        if (other->connections == 0 && other->created < least->created)
            least = other;
    }
    program_forget(s, least);
}

static struct user *user_join(struct ws_server *s, uint32_t number)
{
    struct user *user = ws_table_find(&s->users, number);
    if (user == NULL) {
        if (!ws_table_reserve(&s->users, 1))
            return NULL;
        user = calloc(1, sizeof *user);
        if (user == NULL)
            return NULL;
        user->number = number;
        ws_table_add(&s->users, user);
    }
    user->connections++;
    return user;
}

static void user_leave(struct ws_server *s, struct user *user)
{
    if (--user->connections > 0)
        return;
    ws_table_remove(&s->users, user);
    free(user);
}

static void window_destroy(struct ws_server *s, struct client *c, struct window *window)
{
    if (window->visibility.waiting)
        notice_finish(c, &window->visibility);
    ws_table_remove(&c->windows, window);
    c->program->windows--;
    c->user->windows--;
    s->window_count--;
    free(window);
}

// Everything that is the client's alone. The scene and the router are told by the caller.
static void client_free(struct ws_server *s, struct client *c)
{
    flush_done(c);
    outbox_clear(c);
    while (!ws_list_empty(&c->commits)) {
        struct notice *notice = (struct notice *)c->commits.next;
        ws_list_remove(&notice->link);
        s->commits_waiting--;
        notice_finish(c, notice);
    }
    while (c->windows.count > 0)
        window_destroy(s, c, c->windows.items[c->windows.count - 1]);
    while (c->surfaces.count > 0)
        surface_destroy(s, c, c->surfaces.items[c->surfaces.count - 1]);
    free(c->windows.items);
    free(c->surfaces.items);
    program_leave(s, c->program);
    user_leave(s, c->user);
    ws_table_remove(&s->clients, c);
    free(c);
}

enum ws_status ws_server_connect(struct ws_server *server, struct ws_program_id program,
                                 ws_client_id *out)
{
    if (server->composing)
        return WS_ERR_INVALID;
    if (server->clients.count >= WS_SERVER_CONNECTIONS_MAX)
        return WS_ERR_LIMIT;
    const struct user *user = ws_table_find(&server->users, program.user);
    if (user != NULL && user->connections >= WS_SERVER_USER_CONNECTIONS_MAX)
        return WS_ERR_LIMIT;
    const struct program *known = ws_table_find(&server->programs, program.version);
    if (known != NULL && known->connections > 0 &&
        (known->pid != program.pid || known->connections >= WS_SERVER_PROGRAM_CONNECTIONS_MAX))
        return WS_ERR_LIMIT; // two processes at one time never have the same version
    if (!ws_table_reserve(&server->clients, 1))
        return WS_ERR_NO_MEMORY;
    struct client *c = calloc(1, sizeof *c);
    if (c == NULL)
        return WS_ERR_NO_MEMORY;
    c->user = user_join(server, program.user);
    if (c->user == NULL) {
        free(c);
        return WS_ERR_NO_MEMORY;
    }
    c->program = program_join(server, program);
    if (c->program == NULL) {
        user_leave(server, c->user);
        free(c);
        return WS_ERR_NO_MEMORY;
    }
    do {
        server->last_client++;
    } while (server->last_client == 0 || client_find(server, server->last_client) != NULL);
    c->id = server->last_client;
    ws_list_init(&c->outbox);
    ws_list_init(&c->commits);
    notice_init(&c->displays_changed, NOTICE_DISPLAYS_CHANGED, c);
    ws_table_add(&server->clients, c);
    *out = c->id;
    return WS_OK;
}

static void client_disconnect(struct ws_server *s, struct client *c, uint64_t now)
{
    ws_client_id id = c->id;
    if (ws_router_active(s->router) == id)
        s->activation_due = true;
    ws_scene_client_gone(s->scene, id);
    ws_router_client_gone(s->router, id);
    client_free(s, c);
    scene_settle(s, true, now);
    catch_up(s, now);
}

void ws_server_disconnect(struct ws_server *server, ws_client_id client, uint64_t now)
{
    if (server->composing)
        return;
    struct client *c = client_find(server, client);
    if (c == NULL)
        return;
    client_disconnect(server, c, now);
    flush(server);
}

// ---- tokens and tickets (ADR-590) ----

enum seal_kind { SEAL_CONNECTION = 1, SEAL_WINDOW = 2 };

static size_t put_number(uint8_t *bytes, size_t at, uint32_t number)
{
    for (size_t i = 0; i < 4; i++)
        bytes[at + i] = (uint8_t)(number >> (8 * i));
    return at + 4;
}

static void seal_connection(const struct ws_server *s, const struct client *c,
                            uint8_t out[WS_WIRE_TOKEN_SIZE])
{
    uint8_t bytes[17] = {SEAL_CONNECTION};
    size_t length = put_number(bytes, 1, s->config.epoch);
    length = put_number(bytes, length, c->id);
    length = put_number(bytes, length, c->program->pid);
    length = put_number(bytes, length, c->program->version);
    s->config.seal(s->host.context, bytes, length, out);
}

static void seal_window(const struct ws_server *s, const struct client *c, ws_window_id window,
                        uint8_t out[WS_WIRE_TOKEN_SIZE])
{
    uint8_t bytes[13] = {SEAL_WINDOW};
    size_t length = put_number(bytes, 1, window);
    length = put_number(bytes, length, c->program->pid);
    length = put_number(bytes, length, c->program->version);
    s->config.seal(s->host.context, bytes, length, out);
}

// Takes the same time wherever they differ, so that nobody can guess a seal byte by byte.
static bool seal_equal(const uint8_t *a, const uint8_t *b)
{
    uint8_t difference = 0;
    for (size_t i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        difference |= (uint8_t)(a[i] ^ b[i]);
    return difference == 0;
}

// ---- requests. Each gets its answer's memory and posts exactly one ----

static void handle_hello(struct ws_server *s, struct client *c, const struct ws_message *message,
                         struct answer *answer, uint64_t now)
{
    if (message->u.hello.version_min > WS_WIRE_VERSION ||
        message->u.hello.version_max < WS_WIRE_VERSION) {
        c->refused = true;
        reply(s, c, answer, message->serial, WS_ERR_VERSION, 0);
        return;
    }
    // The connection this one replaces may still be here: the client saw its end first.
    struct client *former = message->u.hello.former_epoch == s->config.epoch
                                ? client_find(s, message->u.hello.former_client)
                                : NULL;
    if (former != NULL && former != c && former->greeted && former->program == c->program) {
        uint8_t token[WS_WIRE_TOKEN_SIZE];
        seal_connection(s, former, token);
        if (seal_equal(token, message->u.hello.former_token)) {
            const ws_client_id gone = former->id;
            client_disconnect(s, former, now);
            s->host.replaced(s->host.context, gone);
        }
    }
    c->greeted = true;
    struct ws_message welcome = {.type = WS_MSG_WELCOME, .serial = message->serial};
    welcome.u.welcome.version = WS_WIRE_VERSION;
    welcome.u.welcome.client = c->id;
    welcome.u.welcome.epoch = s->config.epoch;
    seal_connection(s, c, welcome.u.welcome.token);
    answer_post(s, c, answer, &welcome);
}

// CREATE_WINDOW and RESTORE_WINDOW.
static void handle_new_window(struct ws_server *s, struct client *c,
                              const struct ws_message *message, struct answer *answer)
{
    struct program *program = c->program;
    const bool restore = message->type == WS_MSG_RESTORE_WINDOW;
    if (restore) {
        uint8_t ticket[WS_WIRE_TOKEN_SIZE];
        seal_window(s, c, message->u.ticket.window, ticket);
        if (!seal_equal(ticket, message->u.ticket.ticket)) {
            reply(s, c, answer, message->serial, WS_ERR_NOT_OWNER, 0);
            return;
        }
    }
    if (program->windows >= WS_SCENE_MAX_WINDOWS_PER_CLIENT ||
        c->user->windows >= WS_SERVER_USER_WINDOWS_MAX ||
        s->window_count >= WS_SERVER_WINDOWS_MAX ||
        (!restore && program->created >= WS_SERVER_CREATED_WINDOWS_MAX)) {
        reply(s, c, answer, message->serial, WS_ERR_LIMIT, 0);
        return;
    }
    struct window *window = calloc(1, sizeof *window);
    if (window == NULL || !ws_table_reserve(&c->windows, 1) || !view_reserve(s)) {
        free(window);
        reply(s, c, answer, message->serial, WS_ERR_NO_MEMORY, 0);
        return;
    }
    window->id = message->u.ticket.window;
    enum ws_status status = restore ? ws_scene_window_restore(s->scene, c->id, window->id)
                                    : ws_scene_window_create(s->scene, c->id, &window->id);
    s->view_stale = true; // the scene's windows may have moved in memory, also when it failed
    if (status != WS_OK) {
        free(window);
        reply(s, c, answer, message->serial, status, 0);
        return;
    }
    s->window_count++;
    program->windows++;
    c->user->windows++;
    notice_init(&window->visibility, NOTICE_VISIBILITY, window);
    ws_table_add(&c->windows, window);
    if (restore) {
        reply(s, c, answer, message->serial, WS_OK, window->id);
        return;
    }
    program->created++;
    struct ws_message created = {.type = WS_MSG_WINDOW_CREATED, .serial = message->serial};
    created.u.ticket.window = window->id;
    seal_window(s, c, window->id, created.u.ticket.ticket);
    answer_post(s, c, answer, &created);
}

// Reads the ops into s->ops and checks the surfaces they name. On a refusal *failed is the op.
static enum ws_status commit_read(struct ws_server *s, const struct client *c,
                                  const struct ws_message *message, uint32_t *failed)
{
    size_t offset = 0;
    uint32_t count = 0;
    struct ws_op op;
    while (count < message->u.commit.count && ws_wire_next_op(message, &offset, &op)) {
        const struct surface *surface;
        s->ops[count] = op;
        *failed = count++;
        if (op.kind != WS_OP_SET_SURFACE || op.u.contents.surface == 0)
            continue;
        surface = surface_known(c, op.u.contents.surface);
        if (surface == NULL)
            return WS_ERR_NOT_FOUND;
        if (surface->image.width != op.u.contents.width ||
            surface->image.height != op.u.contents.height)
            return WS_ERR_INVALID;
    }
    *failed = 0;
    return count == message->u.commit.count ? WS_OK : WS_ERR_INVALID;
}

// A heap sort: qsort may ask for memory.
static void window_ids_sort(ws_window_id *ids, size_t count)
{
    for (size_t start = count / 2, end = count; end > 1;) {
        if (start > 0) {
            start--;
        }
        else {
            ws_window_id last = ids[--end];
            ids[end] = ids[0];
            ids[0] = last;
        }
        for (size_t at = start, child; (child = at * 2 + 1) < end; at = child) {
            if (child + 1 < end && ids[child + 1] > ids[child])
                child++;
            if (ids[at] >= ids[child])
                break;
            ws_window_id swap = ids[at];
            ids[at] = ids[child];
            ids[child] = swap;
        }
    }
}

static void handle_commit(struct ws_server *s, struct client *c, const struct ws_message *message,
                          struct answer *answer, uint64_t now)
{
    uint32_t failed = 0;
    enum ws_status status = commit_read(s, c, message, &failed);
    if (status == WS_OK && c->unpresented >= WS_PRESENTED_MAX)
        status = WS_ERR_LIMIT;
    struct commit *commit = NULL;
    if (status == WS_OK) {
        commit = malloc(sizeof *commit);
        if (commit == NULL)
            status = WS_ERR_NO_MEMORY;
    }
    if (status == WS_OK) {
        size_t at = 0;
        status = ws_scene_apply(s->scene, c->id, s->ops, message->u.commit.count, &at);
        if (status != WS_OK)
            failed = (uint32_t)at;
    }
    if (status != WS_OK) {
        free(commit);
        reply(s, c, answer, message->serial, status, failed);
        return;
    }
    // The scene did it. Nothing below can fail.
    reply(s, c, answer, message->serial, WS_OK, 0);
    s->view_stale = true;
    bool moved = false;
    size_t gone = 0;
    for (uint32_t i = 0; i < message->u.commit.count; i++) {
        const struct ws_op *op = &s->ops[i];
        if (op->kind == WS_OP_SET_SURFACE) {
            struct surface *surface = ws_table_find(&c->surfaces, op->u.contents.surface);
            if (surface != NULL)
                surface_used(c, surface, &surface->shown);
        }
        else if (op->kind != WS_OP_SET_ALPHA) {
            moved = true;
        }
        if (op->kind == WS_OP_DESTROY) {
            s->gone[gone++] = op->window;
            window_destroy(s, c, ws_table_find(&c->windows, op->window));
        }
    }
    window_ids_sort(s->gone, gone);
    ws_router_windows_gone(s->router, c->id, s->gone, gone);
    bool main_display = scene_settle(s, moved, now);

    notice_init(&commit->notice, NOTICE_PRESENTED, commit);
    commit->serial = message->serial;
    commit->state = main_display ? COMMIT_NEEDS_FRAME : COMMIT_NEEDS_REFRESH;
    commit->applied_at = now;
    commit->frame = 0;
    c->unpresented++;
    s->commits_waiting++;
    ws_list_append(&c->commits, &commit->notice.link);
    if (s->screen_count == 0)
        commit_present(s, c, commit, now);
}

static struct ws_window_info window_info(const struct ws_server *s, const struct ws_window *window)
{
    struct ws_window_info info = {0};
    info.window = window->id;
    info.client = window->client;
    info.pid = client_find(s, window->client)->program->pid;
    if (window->was_on_screen)
        info.bounds = window->bounds;
    info.level = window->level;
    info.alpha = window->alpha;
    info.flags = window->flags;
    info.on_screen = window->on_screen;
    return info;
}

static void handle_query(struct ws_server *s, struct client *c, const struct ws_message *message,
                         struct answer *answer)
{
    const struct ws_window *window = ws_scene_find(s->scene, message->u.window.window);
    if (window == NULL) {
        reply(s, c, answer, message->serial, WS_ERR_NOT_FOUND, 0);
        return;
    }
    struct ws_message info = {.type = WS_MSG_WINDOW_INFO, .serial = message->serial};
    info.u.info = window_info(s, window);
    answer_post(s, c, answer, &info);
}

static int compare_numbers(const void *a, const void *b)
{
    ws_window_id x = *(const ws_window_id *)a;
    ws_window_id y = *(const ws_window_id *)b;
    return (x > y) - (x < y);
}

// Adds the windows that are off the screen, by number. The memory is there.
static void list_off_screen(const struct ws_server *s, struct list_answer *list)
{
    // Sorting numbers in the entries' own memory, each at its entry's start, needs no more.
    uint32_t first = list->count;
    for (size_t i = 0; i < s->clients.count; i++) {
        const struct client *c = s->clients.items[i];
        for (size_t k = 0; k < c->windows.count; k++) {
            const struct ws_window *window =
                ws_scene_find(s->scene, ws_table_number(c->windows.items[k]));
            if (!window->on_screen)
                list->entries[list->count++].info.window = window->id;
        }
    }
    qsort(&list->entries[first], list->count - first, sizeof list->entries[0], compare_numbers);
    for (uint32_t i = first; i < list->count; i++) {
        const struct ws_window *window = ws_scene_find(s->scene, list->entries[i].info.window);
        list->entries[i].info = window_info(s, window);
    }
}

static void handle_list(struct ws_server *s, struct client *c, const struct ws_message *message,
                        struct answer *answer)
{
    if (c->list != NULL) {
        reply(s, c, answer, message->serial, WS_ERR_LIMIT, 0);
        return;
    }
    const bool windows = message->type == WS_MSG_LIST_WINDOWS;
    size_t most = s->screen_count;
    if (windows) {
        view_refresh(s);
        most = message->u.list.all != 0 ? s->window_count : s->view_count;
    }
    if (c->user->listed > 0 && most > WS_SERVER_USER_LISTED_MAX - c->user->listed) {
        reply(s, c, answer, message->serial, WS_ERR_LIMIT, 0);
        return;
    }
    struct list_answer *list = NULL;
    if (most <= (SIZE_MAX - sizeof *list) / sizeof list->entries[0])
        list = malloc(sizeof *list + most * sizeof list->entries[0]);
    if (list == NULL) {
        reply(s, c, answer, message->serial, WS_ERR_NO_MEMORY, 0);
        return;
    }
    notice_init(&list->notice, NOTICE_LIST, list);
    list->serial = message->serial;
    list->count = 0;
    list->sent = 0;
    list->room = most;
    list->replied = false;
    list->type = windows ? WS_MSG_WINDOW_INFO : WS_MSG_DISPLAY_INFO;
    if (windows) {
        for (size_t i = 0; i < s->view_count; i++)
            list->entries[list->count++].info = window_info(s, s->front[i]);
        if (message->u.list.all != 0)
            list_off_screen(s, list);
    }
    else {
        for (size_t i = 0; i < s->screen_count; i++)
            list->entries[list->count++].display = s->screens[i].display;
    }
    // The list is the answer; the request stays open until all of it is sent.
    c->open_requests++;
    c->list = list;
    c->user->listed += most;
    notice_finish(c, &answer->notice);
    notice_post(s, c, &list->notice);
}

static enum ws_status surface_add(struct ws_server *s, struct client *c,
                                  const struct ws_surface_info *info)
{
    if (info->surface == 0 || info->width == 0 || info->width > WS_SURFACE_SIDE_MAX ||
        info->height == 0 || info->height > WS_SURFACE_SIDE_MAX || info->row_bytes % 4 != 0 ||
        info->row_bytes < info->width * 4 || info->row_bytes > WS_ROW_BYTES_MAX)
        return WS_ERR_INVALID;
    if (ws_table_find(&c->surfaces, info->surface) != NULL)
        return WS_ERR_INVALID;
    if (c->program->surfaces >= WS_SURFACES_MAX ||
        c->user->surfaces >= WS_SERVER_USER_SURFACES_MAX ||
        s->surface_count >= WS_SERVER_SURFACES_MAX)
        return WS_ERR_LIMIT;
    struct surface *surface = calloc(1, sizeof *surface);
    if (surface == NULL || !ws_table_reserve(&c->surfaces, 1)) {
        free(surface);
        return WS_ERR_NO_MEMORY;
    }
    struct ws_image image = {0};
    if (!s->host.map_surface(s->host.context, c->id, info, &image)) {
        free(surface);
        return WS_ERR_INVALID;
    }
    surface->number = info->surface;
    surface->image = (struct ws_image){image.pixels, info->width, info->height, info->row_bytes};
    notice_init(&surface->released, NOTICE_RELEASED, surface);
    ws_table_add(&c->surfaces, surface);
    c->program->surfaces++;
    c->user->surfaces++;
    s->surface_count++;
    if (image.pixels == NULL || (uintptr_t)image.pixels % 4 != 0) {
        surface_destroy(s, c, surface);
        return WS_ERR_INVALID;
    }
    return WS_OK;
}

static void handle_surface(struct ws_server *s, struct client *c, const struct ws_message *message,
                           struct answer *answer)
{
    uint32_t number;
    enum ws_status status = WS_OK;
    struct surface *removed = NULL;
    if (message->type == WS_MSG_ADD_SURFACE) {
        number = message->u.add_surface.surface;
        status = surface_add(s, c, &message->u.add_surface);
    }
    else {
        number = message->u.surface.surface;
        removed = surface_known(c, number);
        if (removed == NULL)
            status = WS_ERR_NOT_FOUND;
    }
    reply(s, c, answer, message->serial, status, status == WS_OK ? number : 0);
    if (removed == NULL)
        return;
    removed->removed = true;
    if (!removed->shown && !removed->cursor)
        surface_destroy(s, c, removed);
}

static enum ws_status cursor_check(const struct client *c, const struct ws_cursor *cursor)
{
    if (cursor->shape != WS_CURSOR_SURFACE) {
        bool plain =
            cursor->surface == 0 && cursor->scale == 0 && cursor->hot_x == 0 && cursor->hot_y == 0;
        return plain ? WS_OK : WS_ERR_INVALID;
    }
    const struct surface *surface = surface_known(c, cursor->surface);
    if (surface == NULL)
        return WS_ERR_NOT_FOUND;
    if (cursor->scale < 1 || cursor->scale > 4 || surface->image.width % cursor->scale != 0 ||
        surface->image.height % cursor->scale != 0)
        return WS_ERR_INVALID;
    uint32_t width = surface->image.width / cursor->scale;
    uint32_t height = surface->image.height / cursor->scale;
    if (width > WS_CURSOR_SIDE_MAX || height > WS_CURSOR_SIDE_MAX || cursor->hot_x < 0 ||
        (uint32_t)cursor->hot_x >= width || cursor->hot_y < 0 || (uint32_t)cursor->hot_y >= height)
        return WS_ERR_INVALID;
    return WS_OK;
}

static void handle_cursor(struct ws_server *s, struct client *c, const struct ws_message *message,
                          struct answer *answer, uint64_t now)
{
    const struct ws_cursor *cursor = &message->u.cursor;
    enum ws_status status = cursor_check(c, cursor);
    reply(s, c, answer, message->serial, status, status == WS_OK ? cursor->surface : 0);
    if (status != WS_OK)
        return;
    struct surface *old = c->cursor_surface;
    c->cursor = *cursor;
    c->cursor_surface = surface_known(c, cursor->surface);
    if (c->cursor_surface != NULL)
        surface_used(c, c->cursor_surface, &c->cursor_surface->cursor);
    if (ws_router_active(s->router) == c->id)
        cursor_update(s, true, now);
    if (old != NULL && old != c->cursor_surface)
        surface_dropped(s, c, old, &old->cursor);
}

static void handle_key_window(struct ws_server *s, struct client *c,
                              const struct ws_message *message, struct answer *answer)
{
    ws_window_id id = message->u.window.window;
    enum ws_status status = WS_OK;
    if (id != 0 && ws_table_find(&c->windows, id) == NULL)
        status = ws_scene_find(s->scene, id) == NULL ? WS_ERR_NOT_FOUND : WS_ERR_NOT_OWNER;
    if (status == WS_OK)
        status = ws_router_set_key_window(s->router, c->id, id);
    reply(s, c, answer, message->serial, status, 0);
}

static void handle_activate(struct ws_server *s, struct client *c, const struct ws_message *message,
                            struct answer *answer, uint64_t now)
{
    enum ws_status status = WS_OK;
    if (message->u.activate.active != 0)
        status = ws_router_activate(s->router, c->id, now);
    else if (ws_router_active(s->router) == c->id)
        status = ws_router_activate(s->router, next_active(s, c->id), now);
    reply(s, c, answer, message->serial, status, 0);
    cursor_update(s, false, now);
}

static void handle(struct ws_server *s, struct client *c, const struct ws_message *message,
                   struct answer *answer, uint64_t now)
{
    switch (message->type) {
    case WS_MSG_HELLO:
        handle_hello(s, c, message, answer, now);
        break;
    case WS_MSG_CREATE_WINDOW:
    case WS_MSG_RESTORE_WINDOW:
        handle_new_window(s, c, message, answer);
        break;
    case WS_MSG_COMMIT:
        handle_commit(s, c, message, answer, now);
        break;
    case WS_MSG_QUERY_WINDOW:
        handle_query(s, c, message, answer);
        break;
    case WS_MSG_LIST_WINDOWS:
    case WS_MSG_LIST_DISPLAYS:
        handle_list(s, c, message, answer);
        break;
    case WS_MSG_ADD_SURFACE:
    case WS_MSG_REMOVE_SURFACE:
        handle_surface(s, c, message, answer);
        break;
    case WS_MSG_SET_KEY_WINDOW:
        handle_key_window(s, c, message, answer);
        break;
    case WS_MSG_ACTIVATE:
        handle_activate(s, c, message, answer, now);
        break;
    default: // the last one a client may send, as is_request says
        handle_cursor(s, c, message, answer, now);
        break;
    }
}

static bool is_request(uint16_t type)
{
    return type >= WS_MSG_HELLO && type <= WS_MSG_SET_CURSOR;
}

enum ws_status ws_server_receive(struct ws_server *server, ws_client_id client, const void *bytes,
                                 size_t length, uint64_t now)
{
    if (server->composing)
        return WS_ERR_INVALID;
    struct client *c = client_find(server, client);
    if (c == NULL || c->gone)
        return WS_ERR_NOT_FOUND;
    struct ws_message message;
    enum ws_status status = ws_wire_decode(bytes, length, &message);
    if (status == WS_ERR_VERSION && !c->greeted && !c->refused) {
        // The spare one is free: nothing was asked before.
        size_t refusal = ws_wire_refuse_hello(bytes, length, c->spare.bytes, sizeof c->spare.bytes);
        if (refusal == 0)
            return status;
        c->refused = true;
        c->spare_used = true;
        c->spare.length = refusal;
        c->open_requests++;
        notice_init(&c->spare.notice, NOTICE_ANSWER, &c->spare);
        notice_post(server, c, &c->spare.notice);
        flush(server);
        return WS_OK;
    }
    if (status != WS_OK)
        return status;
    if (!is_request(message.type) || message.serial == 0 || c->refused ||
        c->greeted == (message.type == WS_MSG_HELLO))
        return WS_ERR_INVALID;
    if (c->open_requests >= WS_SERVER_OPEN_REQUESTS_MAX)
        return WS_ERR_LIMIT;
    struct answer *answer = answer_new(c);
    if (answer == NULL)
        return WS_ERR_NO_MEMORY;
    catch_up(server, now);
    handle(server, c, &message, answer, now);
    flush(server);
    return WS_OK;
}

void ws_server_writable(struct ws_server *server, ws_client_id client)
{
    if (server->composing)
        return;
    struct client *c = client_find(server, client);
    if (c == NULL)
        return;
    c->full = false;
    client_flush(server, c);
}

// ---- the machine ----

static int32_t whole_point(double value)
{
    // The compare keeps the conversion defined whatever the device said.
    if (value >= WS_COORD_MAX)
        return WS_COORD_MAX;
    if (value <= -WS_COORD_MAX)
        return -WS_COORD_MAX;
    return (int32_t)floor(value);
}

enum ws_status ws_server_input(struct ws_server *server, const struct ws_input *input)
{
    uint64_t now = input->time_ns;
    catch_up(server, now);
    view_refresh(server);
    enum ws_status status =
        ws_router_input(server->router, input, server->targets, server->view_count);
    if (status == WS_OK && input->type == WS_INPUT_POINTER) {
        server->pointer_x = whole_point(input->x);
        server->pointer_y = whole_point(input->y);
    }
    if (status == WS_OK)
        cursor_update(server, false, now); // a click can change whose it is
    flush(server); // also when the input failed: catch_up may have made events
    return status;
}

static bool displays_valid(const struct ws_display *displays, size_t count)
{
    int64_t left = 0;
    int64_t top = 0;
    int64_t right = 0;
    int64_t bottom = 0;
    for (size_t i = 0; i < count; i++) {
        const struct ws_display *display = &displays[i];
        struct ws_rect bounds = display->bounds;
        if (display->id == 0 || display->scale < 1 || display->scale > 4 ||
            display->refresh_mhz == 0 || ws_rect_empty(bounds) || !ws_rect_valid(bounds))
            return false;
        for (size_t k = 0; k < i; k++) {
            if (displays[k].id == display->id)
                return false;
        }
        left = bounds.x < left ? bounds.x : left;
        top = bounds.y < top ? bounds.y : top;
        right = (int64_t)bounds.x + bounds.width > right ? (int64_t)bounds.x + bounds.width : right;
        bottom =
            (int64_t)bounds.y + bounds.height > bottom ? (int64_t)bounds.y + bounds.height : bottom;
    }
    // The main one has the point 0, 0, so starting there takes in nothing more.
    return count == 0 || (displays[0].bounds.x == 0 && displays[0].bounds.y == 0 &&
                          right - left <= WS_SIZE_MAX && bottom - top <= WS_SIZE_MAX);
}

static bool same_display(const struct ws_display *a, const struct ws_display *b)
{
    return a->id == b->id && a->scale == b->scale && a->refresh_mhz == b->refresh_mhz &&
           a->bounds.x == b->bounds.x && a->bounds.y == b->bounds.y &&
           a->bounds.width == b->bounds.width && a->bounds.height == b->bounds.height;
}

static void screens_free(struct ws_screen *screens, size_t count)
{
    for (size_t i = 0; i < count; i++)
        ws_screen_free(&screens[i]);
    free(screens);
}

enum ws_status ws_server_set_displays(struct ws_server *server, const struct ws_display *displays,
                                      size_t count, uint64_t now)
{
    if (server->composing)
        return WS_ERR_INVALID;
    if (count > WS_DISPLAYS_MAX)
        return WS_ERR_LIMIT;
    if (!displays_valid(displays, count))
        return WS_ERR_INVALID;
    struct ws_rect areas[WS_DISPLAYS_MAX] = {{0, 0, 0, 0}};
    struct ws_screen *screens = calloc(WS_DISPLAYS_MAX, sizeof *screens);
    if (screens == NULL)
        return WS_ERR_NO_MEMORY;
    enum ws_status status = WS_OK;
    for (size_t i = 0; i < count && status == WS_OK; i++) {
        areas[i] = displays[i].bounds;
        // A display with this number may have shown the last one: no name is given twice (ADR-592).
        status = ws_screen_init(&screens[i], &displays[i], server->config.budget_ns,
                                server->last_frame, now);
    }
    if (status == WS_OK)
        status = ws_scene_set_displays(server->scene, areas, count);
    if (status != WS_OK) {
        screens_free(screens, WS_DISPLAYS_MAX);
        return status;
    }
    // Done. A display that is as before keeps its pace and its buffers' past.
    bool same_main = count > 0 && server->screen_count > 0 &&
                     same_display(&displays[0], &server->screens[0].display);
    for (size_t i = 0; i < count; i++) {
        for (size_t k = 0; k < server->screen_count; k++) {
            if (!same_display(&displays[i], &server->screens[k].display))
                continue;
            struct ws_screen kept = server->screens[k];
            server->screens[k] = screens[i];
            screens[i] = kept;
            ws_screen_damage_all(&screens[i], now);
            break;
        }
    }
    if (server->screens != NULL)
        screens_free(server->screens, WS_DISPLAYS_MAX);
    server->screens = screens;
    server->screen_count = count;
    for (size_t i = 0; i < server->clients.count; i++) {
        struct client *c = server->clients.items[i];
        if (c->greeted)
            notice_post(server, c, &c->displays_changed);
    }
    if (!same_main)
        commits_move(server, now);
    scene_settle(server, false, now);
    // Without a display no frame will do it, and no memory is needed. Else a frame does it.
    (void)visibility_settle(server);
    catch_up(server, now);
    flush(server);
    return WS_OK;
}

static struct ws_screen *screen_find(const struct ws_server *s, uint32_t display)
{
    for (size_t i = 0; i < s->screen_count; i++) {
        if (s->screens[i].display.id == display)
            return &s->screens[i];
    }
    return NULL;
}

void ws_server_vsync(struct ws_server *server, uint32_t display, uint64_t vsync_ns, uint64_t shown)
{
    if (server->composing)
        return;
    struct ws_screen *screen = screen_find(server, display);
    if (screen == NULL)
        return;
    ws_pacer_vsync(&screen->pacer, vsync_ns, vsync_ns);
    if (screen == server->screens)
        commits_refresh(server, vsync_ns, shown);
    flush(server);
}

uint32_t ws_server_numbers_left(const struct ws_server *server)
{
    return ws_scene_numbers_left(server->scene);
}

bool ws_server_wants_vsync(const struct ws_server *server, uint32_t display)
{
    const struct ws_screen *screen = screen_find(server, display);
    if (screen == NULL)
        return false;
    return ws_pacer_wake_time(&screen->pacer) != 0 ||
           (screen == server->screens && server->commits_waiting > 0);
}

uint64_t ws_server_wake_time(const struct ws_server *server)
{
    uint64_t first = 0;
    for (size_t i = 0; i < server->screen_count; i++) {
        uint64_t wake = ws_pacer_wake_time(&server->screens[i].pacer);
        if (wake != 0 && (first == 0 || wake < first))
            first = wake;
    }
    return first;
}

// ---- drawing ----

_Static_assert(WS_DISPLAYS_MAX <= 16, "window.contents_left_out has a bit for each display");

// What one see-through window of the display's size takes, with a surface of as many pixels.
static uint64_t screen_cost(const struct ws_screen *screen)
{
    uint32_t pixel = 0; // is not looked at
    const struct ws_display *display = &screen->display;
    const struct ws_layer layer = {
        .bounds = display->bounds,
        .image = {.pixels = &pixel,
                  .width = (uint32_t)display->bounds.width * display->scale,
                  .height = (uint32_t)display->bounds.height * display->scale},
        .alpha = 1.0f};
    return ws_layer_cost(&layer, display->bounds, display->scale);
}

// Whether the program has room for these layers in this frame; then they take it.
static bool glass_take(struct ws_server *s, const struct ws_screen *screen, struct program *program,
                       const struct ws_layer *layers, size_t count)
{
    const struct ws_rect display = screen->display.bounds;
    const uint32_t scale = screen->display.scale;
    uint64_t glass = 0;
    for (size_t i = 0; i < count; i++) {
        if (!(layers[i].opaque && layers[i].alpha >= 1.0f))
            glass += ws_layer_cost(&layers[i], display, scale);
    }
    if (program->glass_built != s->layers_built) {
        program->glass_built = s->layers_built;
        program->glass = 0;
    }
    uint64_t most = WS_SERVER_GLASS_MAX * screen_cost(screen);
    if (glass > most - program->glass)
        return false;
    program->glass += glass;
    return true;
}

// True when it was the other way in this display's last frame.
static bool left_out_changed(uint16_t *mask, size_t display, bool left_out)
{
    uint16_t before = *mask;
    *mask = (uint16_t)((before & ~(1u << display)) | (unsigned)left_out << display);
    return *mask != before;
}

// The layers of one window for this display that draw something, without those that its program has
// no room for. A window whose contents are left out has no shadow either.
static size_t window_layers(struct ws_server *s, size_t display, const struct ws_window *window,
                            struct ws_layer *out)
{
    struct ws_screen *screen = &s->screens[display];
    if (window->surface == 0 || ws_rect_empty(window->bounds))
        return 0;
    const struct client *c = client_find(s, window->client);
    size_t contents = 0;
    if (window->visible &&
        !ws_rect_empty(ws_rect_intersect(window->bounds, screen->display.bounds))) {
        const struct surface *surface = ws_table_find(&c->surfaces, window->surface);
        out[0] = (struct ws_layer){window->bounds, surface->image, window->alpha,
                                   (window->flags & WS_WINDOW_OPAQUE) != 0};
        contents = ws_layer_draws(&out[0]) ? 1 : 0;
    }
    bool contents_left_out = !glass_take(s, screen, c->program, out, contents);
    if (contents_left_out)
        contents = 0;
    // Not only for a window that is seen: its shadow reaches further than itself.
    struct ws_layer *shadow = &out[contents];
    size_t count = 0;
    if ((window->flags & WS_WINDOW_SHADOW) != 0) {
        size_t all = ws_shadow_layers(&screen->shadow, window->bounds, window->alpha, shadow);
        for (size_t i = 0; i < all; i++) {
            if (ws_layer_draws(&shadow[i]))
                shadow[count++] = shadow[i];
        }
    }
    bool shadow_left_out =
        count > 0 && (contents_left_out || !glass_take(s, screen, c->program, shadow, count));
    if (shadow_left_out)
        count = 0;

    // A window in front that took room or gave it back changes this one far from any damage. What
    // the window itself changed is in the damage already.
    struct window *known = ws_table_find(&c->windows, window->id);
    struct ws_rect place = window->bounds;
    if (left_out_changed(&known->contents_left_out, display, contents_left_out))
        ws_screen_frame_damage(screen, place);
    if (left_out_changed(&known->shadow_left_out, display, shadow_left_out)) {
        place = (struct ws_rect){place.x - WS_SHADOW_MARGIN, place.y - WS_SHADOW_MARGIN,
                                 place.width + 2 * WS_SHADOW_MARGIN,
                                 place.height + 2 * WS_SHADOW_MARGIN};
        ws_screen_frame_damage(screen, place);
    }
    return contents + count;
}

static struct ws_layer cursor_layer(struct ws_server *s)
{
    const struct client *c = client_find(s, s->cursor_client);
    const struct ws_image arrow = {s->arrow, ARROW_WIDTH, ARROW_HEIGHT, ARROW_WIDTH * 4};
    bool own = c != NULL && c->cursor.shape == WS_CURSOR_SURFACE;
    return (struct ws_layer){s->cursor_place, own ? c->cursor_surface->image : arrow, 1.0f, false};
}

// Front to back into s->layers.
static enum ws_status layers_build(struct ws_server *s, size_t display,
                                   const struct ws_layer *cursor, size_t *count)
{
    s->layers_built++;
    view_refresh(s);
    size_t most = 1 + s->view_count * (1 + WS_SHADOW_LAYERS);
    if (most > s->layer_capacity) {
        struct ws_layer *layers = realloc(s->layers, most * sizeof *layers);
        if (layers == NULL)
            return WS_ERR_NO_MEMORY;
        s->layers = layers;
        s->layer_capacity = most;
    }
    size_t n = 0;
    if (!ws_rect_empty(ws_rect_intersect(cursor->bounds, s->screens[display].display.bounds)))
        s->layers[n++] = *cursor;
    for (size_t i = 0; i < s->view_count; i++) {
        n += window_layers(s, display, s->front[i], &s->layers[n]);
        if (i % PAUSE_WINDOWS == PAUSE_WINDOWS - 1)
            frame_pause(s);
    }
    *count = n;
    return WS_OK;
}

static enum ws_status screen_compose(struct ws_server *s, size_t display, uint64_t now)
{
    struct ws_screen *screen = &s->screens[display];
    uint64_t frame = ws_screen_frame_due(screen, now);
    if (frame == 0)
        return WS_OK;
    const struct ws_layer cursor = cursor_layer(s); // before an input moves it
    // Without memory the frame is made later. One made without knowing what is covered would leave
    // out what a program has room for.
    enum ws_status status = visibility_settle(s);
    size_t count = 0;
    if (status == WS_OK) {
        frame_pause(s);
        status = layers_build(s, display, &cursor, &count);
    }
    struct ws_image target = {0};
    uint32_t age = 0;
    uint32_t id = screen->display.id;
    if (status != WS_OK || !s->host.begin_frame(s->host.context, id, &target, &age)) {
        ws_screen_frame_failed(screen, now);
        return status;
    }
    const struct ws_region *redraw = ws_screen_redraw(screen, age);
    const struct ws_composite_pause pause = {frame_pause, s};
    frame_pause(s);
    status = ws_composite(&target, screen->display.bounds, screen->display.scale, s->layers, count,
                          redraw, s->config.background, NULL,
                          s->host.during_frame == NULL ? NULL : &pause);
    if (status != WS_OK) {
        const struct ws_region nothing = {0};
        s->host.end_frame(s->host.context, id, 0, &nothing);
        ws_screen_frame_failed(screen, now);
        return status;
    }
    s->host.end_frame(s->host.context, id, frame, redraw);
    ws_screen_frame_done(screen, frame);
    if (frame > s->last_frame)
        s->last_frame = frame;
    if (screen == s->screens)
        commits_framed(s, frame);
    return WS_OK;
}

enum ws_status ws_server_compose(struct ws_server *server, uint64_t now)
{
    if (server->composing)
        return WS_ERR_INVALID;
    enum ws_status first = WS_OK;
    server->composing = true;
    catch_up(server, now);
    for (size_t i = 0; i < server->screen_count; i++) {
        enum ws_status status = screen_compose(server, i, now);
        if (first == WS_OK)
            first = status;
    }
    flush(server);
    server->composing = false;
    return first;
}

// ---- making and ending a server ----

// The server's own arrow, ours, not measured on macOS: K is black, W is white.
static const char arrow_rows[ARROW_HEIGHT][ARROW_WIDTH + 1] = {
    "K...........", "KK..........", "KWK.........", "KWWK........", "KWWWK.......",
    "KWWWWK......", "KWWWWWK.....", "KWWWWWWK....", "KWWWWWWWK...", "KWWWWWWWWK..",
    "KWWWWWWWWWK.", "KWWWWWWWWWWK", "KWWWWK......", "KWWKWWK.....", "KWK.KWWK....",
    "KK...KWWK...", "......KWWK..", ".......KWWK.", ".......KWWK.",
};

static void arrow_draw(uint32_t *pixels)
{
    for (size_t y = 0; y < ARROW_HEIGHT; y++) {
        for (size_t x = 0; x < ARROW_WIDTH; x++) {
            char ink = arrow_rows[y][x];
            pixels[y * ARROW_WIDTH + x] = ink == 'K' ? 0xFF000000u : ink == 'W' ? 0xFFFFFFFFu : 0u;
        }
    }
}

_Static_assert(WS_BOOK_PLACES >= WS_SERVER_WINDOWS_MAX, "the book has room for all windows");

static bool book_open(struct ws_server *s)
{
    static const uint8_t kind = 3;
    uint8_t round[WS_WIRE_TOKEN_SIZE];
    if (s->config.book == NULL)
        return true;
    s->config.seal(s->host.context, &kind, sizeof kind, round);
    return ws_scene_keep_order(s->scene, ws_book_open(s->config.book, round)) == WS_OK;
}

struct ws_server *ws_server_create(const struct ws_server_config *config,
                                   const struct ws_server_host *host)
{
    if (config == NULL || host == NULL || config->seal == NULL || host->send == NULL ||
        host->replaced == NULL || host->map_surface == NULL || host->unmap_surface == NULL ||
        host->begin_frame == NULL || host->end_frame == NULL)
        return NULL;
    struct ws_server *s = calloc(1, sizeof *s);
    if (s == NULL)
        return NULL;
    ws_list_init(&s->to_flush);
    s->config = *config;
    s->host = *host;
    s->scene = ws_scene_create(config->epoch);
    s->router = ws_router_create(&config->router);
    if (s->scene == NULL || s->router == NULL || !book_open(s)) {
        ws_server_destroy(s);
        return NULL;
    }
    s->view_stale = true;
    arrow_draw(s->arrow);
    s->cursor_place = cursor_rect(s, NULL);
    return s;
}

void ws_server_destroy(struct ws_server *server)
{
    if (server == NULL || server->composing)
        return;
    while (server->clients.count > 0)
        client_free(server, server->clients.items[server->clients.count - 1]);
    for (size_t i = 0; i < server->programs.count; i++)
        free(server->programs.items[i]);
    free(server->clients.items);
    free(server->programs.items);
    free(server->users.items);
    if (server->screens != NULL)
        screens_free(server->screens, WS_DISPLAYS_MAX);
    ws_region_free(&server->damage);
    free(server->front);
    free(server->targets);
    free(server->layers);
    ws_scene_destroy(server->scene);
    ws_router_destroy(server->router);
    free(server);
}
