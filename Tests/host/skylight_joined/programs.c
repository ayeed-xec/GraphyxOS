// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "programs.h"

#include <stdlib.h>
#include <string.h>

struct program P[PROGRAMS];

// ---- what a program reads ----

static void commit_end(struct program *p, uint32_t serial)
{
    for (size_t i = 0; i < p->commit_count; i++) {
        if (p->commits[i] != serial)
            continue;
        p->commits[i] = p->commits[--p->commit_count];
        return;
    }
    check_failed(__FILE__, __LINE__, "a PRESENTED for no commit, or a second one");
}

static void event_note(struct program *p, const struct ws_event *event)
{
    p->events++;
    switch (event->type) {
    case WS_EVENT_MOUSE_DOWN:
        CHECK((p->downs & 1u << event->button) == 0);
        p->downs |= 1u << event->button;
        break;
    case WS_EVENT_MOUSE_UP:
        CHECK((p->downs & 1u << event->button) != 0);
        p->downs &= ~(1u << event->button);
        p->clicks++;
        break;
    case WS_EVENT_MOUSE_ENTERED:
        CHECK(p->entered == 0);
        p->entered = event->window;
        break;
    case WS_EVENT_MOUSE_EXITED:
        CHECK(p->entered == event->window);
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

void program_read(struct program *p)
{
    struct ws_message message;
    while (ws_client_next_notice(p->client, &message)) {
        CHECK(message.type != WS_MSG_REPLY); // nothing is refused here
        if (message.type == WS_MSG_WINDOW_INFO)
            CHECK(message.u.info.client != 0); // and every window comes back
        else if (message.type == WS_MSG_PRESENTED)
            commit_end(p, message.u.presented.commit_serial);
        else if (message.type == WS_MSG_EVENT)
            event_note(p, &message.u.event);
        else if (message.type == WS_MSG_DISPLAY_INFO)
            p->display = p->display.id == 0 ? message.u.display : p->display;
        else if (message.type == WS_MSG_SURFACE_RELEASED)
            CHECK(ws_client_surface_free(p->client, message.u.surface.surface));
    }
}

bool all_ready(void)
{
    for (size_t i = 0; i < PROGRAMS; i++) {
        if (ws_client_state(P[i].client) != WS_CLIENT_READY)
            return false;
    }
    return true;
}

bool all_ended(void)
{
    for (size_t i = 0; i < PROGRAMS; i++) {
        if (P[i].commit_count != 0)
            return false;
    }
    return true;
}

void programs_forget(void)
{
    for (size_t i = 0; i < PROGRAMS; i++)
        free(P[i].commits);
    memset(P, 0, sizeof P);
}

uint64_t picture_sum(const uint32_t *pixels, size_t count)
{
    uint64_t sum = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < count; i++)
        sum = (sum ^ pixels[i]) * UINT64_C(1099511628211);
    return sum;
}

// ---- what a program does ----

uint32_t programs_offline;

static void offline_count(struct program *p)
{
    if (++p->offline > programs_offline)
        programs_offline = p->offline;
}

ws_window_id program_window(struct program *p)
{
    for (int tries = 0; tries < 10; tries++) {
        uint32_t serial = 0;
        struct ws_message answer = {0};
        UNTIL(ws_client_state(p->client) == WS_CLIENT_READY);
        const enum ws_status sent = ws_client_request(p->client, WS_MSG_CREATE_WINDOW, 0, &serial);
        if (sent == WS_ERR_OFFLINE) { // the server died just now, and the sending found it out
            offline_count(p);
            continue;
        }
        CHECK(sent == WS_OK);
        UNTIL(ws_client_take_reply(p->client, serial, &answer));
        CHECK(answer.type == WS_MSG_REPLY);
        if (answer.u.reply.status == WS_OK)
            return answer.u.reply.value;
        CHECK(answer.u.reply.status == WS_ERR_OFFLINE); // then again
        offline_count(p);
    }
    check_failed(__FILE__, __LINE__, "no window");
    return 0;
}

struct program_surface *program_surface(struct program *p, uint32_t width, uint32_t height)
{
    struct program_surface *surface = p->surfaces;
    while (surface->number != 0)
        surface++;
    memory_free(surface->memory);
    *surface = (struct program_surface){.width = width, .height = height};
    surface->memory = memory_new((size_t)width * height * 4, &surface->pixels);
    CHECK(ws_client_add_surface(p->client, surface->memory, width, height, width * 4,
                                &surface->number) == WS_OK);
    return surface;
}

// The memory stays until the place is used again: the server may still map it.
void program_surface_end(struct program *p, struct program_surface *surface)
{
    CHECK(ws_client_remove_surface(p->client, surface->number) == WS_OK);
    carry();
    surface->number = 0;
}

void program_change(struct program *p, struct ws_op op)
{
    CHECK(ws_client_change(p->client, &op) == WS_OK);
}

void program_commit(struct program *p)
{
    uint32_t serial = 0;
    CHECK(ws_client_commit(p->client, &serial) == WS_OK);
    if (serial == 0)
        return;
    if (p->commit_count == p->commit_capacity) {
        p->commit_capacity = p->commit_capacity == 0 ? 64 : p->commit_capacity * 2;
        p->commits = realloc(p->commits, p->commit_capacity * sizeof *p->commits);
        if (p->commits == NULL)
            abort();
    }
    p->commits[p->commit_count++] = serial;
}

static struct ws_rect square_of(const struct program_surface *surface, uint32_t frame)
{
    uint32_t across = surface->width - 3;
    uint32_t down = surface->height - 3;
    return (struct ws_rect){(int32_t)(frame * 5 % across), (int32_t)(frame * 3 % down), 3, 3};
}

void program_draw(struct program *p, ws_window_id window, struct program_surface *pair[2],
                  uint32_t pixel, uint32_t frame)
{
    struct program_surface *surface = pair[frame % 2];
    UNTIL(ws_client_surface_free(p->client, surface->number));
    struct ws_rect square = square_of(surface, frame);
    for (uint32_t y = 0; y < surface->height; y++) {
        for (uint32_t x = 0; x < surface->width; x++) {
            bool inside = ws_rect_contains(square, x, y);
            surface->pixels[y * surface->width + x] = inside ? 0xFFFFFF00u : pixel;
        }
    }
    struct ws_op op = op_surface(window, surface->number, surface->width, surface->height);
    if (frame > 0) {
        struct ws_rect last = square_of(surface, frame - 1);
        int32_t left = square.x < last.x ? square.x : last.x;
        int32_t top = square.y < last.y ? square.y : last.y;
        int32_t right = (square.x > last.x ? square.x : last.x) + 3;
        int32_t bottom = (square.y > last.y ? square.y : last.y) + 3;
        op.u.contents.damage = (struct ws_rect){left, top, right - left, bottom - top};
    }
    program_change(p, op);
    program_commit(p);
}
