// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_port_displays.h"

#include <mach/mk_timer.h>
#include <stdlib.h>
#include <string.h>

#include "ws_port_device.h"

#define FAILURES_MAX 3u               // of frames in a row, before the buffers are made anew
#define AGAIN_NS UINT64_C(1000000000) // to what failed
#define HELD_NS UINT64_C(10000000) // to a device that somebody else has, and each time twice that
#define REFRESH_LONGEST_NS UINT64_C(50000000) // a display that says less than 20 Hz has none

struct screen {
    struct ws_port_displays *owner;
    struct ws_device *device;
    uint32_t id;
    struct ws_device_picture picture; // no buffers: it is off
    struct ws_swap swap;
    struct {
        struct ws_device_rect rects[WS_DEVICE_RECTS_MAX];
        uint32_t count;
    } drawn[WS_SWAP_BUFFERS_MAX];
    uint64_t refresh_ns;
    uint64_t refresh_at; // that the server is told of; 0 when nobody waits
    uint64_t again_at;   // to open it, or to look for its picture; 0 when it need not
    uint64_t held_ns;    // that it was waited the last time
    uint64_t number;     // of the frame that is on its way
    uint32_t failures;
    uint32_t want_width, want_height; // 0 when nobody asked
    bool heard;                       // its messages come here
    bool opened;                      // until then it has no picture, and nothing else counts
    bool stale;                       // the buffers are no good
    bool plugged;                     // the device must look at its display
    bool asleep;
    bool gone;
};

struct ws_port_displays {
    struct ws_devices *devices;
    struct ws_port_server *server;
    struct screen *screens[WS_DISPLAYS_MAX];
    size_t count;
    mach_port_t timer;
    uint64_t armed; // when the timer goes off; 0 for never
    uint64_t numbers;
    uint32_t ids;
    bool arrived;
    bool changed; // the server has not been told what there is, and gets no buffers
};

static struct screen *screen_find(struct ws_port_displays *d, uint32_t id)
{
    for (size_t i = 0; i < d->count; i++) {
        if (d->screens[i]->id == id)
            return d->screens[i];
    }
    return NULL;
}

// ---- frames ----

static void frames_send(struct screen *s)
{
    uint32_t buffer;
    while (!s->stale && ws_swap_next(&s->swap, &buffer)) {
        enum ws_device_result result = WS_DEVICE_DONE; // while it sleeps nobody looks
        if (!s->asleep)
            result = ws_device_present(s->device, buffer, ++s->owner->numbers,
                                       s->drawn[buffer].rects, s->drawn[buffer].count);
        switch (result) {
        case WS_DEVICE_TAKEN:
            s->number = s->owner->numbers;
            ws_swap_sent(&s->swap, buffer);
            break;
        case WS_DEVICE_DONE:
            ws_swap_sent(&s->swap, buffer);
            ws_swap_answer(&s->swap, true);
            break;
        case WS_DEVICE_LATER:
            return; // at the next refresh
        case WS_DEVICE_STALE:
            s->stale = true;
            return;
        }
    }
}

static bool begin_frame(void *context, uint32_t display, struct ws_image *out, uint32_t *age)
{
    struct screen *s = screen_find(context, display);
    uint32_t buffer;
    if (s == NULL || s->owner->changed || s->stale || s->picture.count == 0 ||
        !ws_swap_begin(&s->swap, &buffer, age))
        return false;
    *out = (struct ws_image){s->picture.pixels[buffer], s->picture.width, s->picture.height,
                             s->picture.row_bytes};
    s->drawn[buffer].count = 0;
    return true;
}

// The place of `rect` in the picture. One point is one pixel (ADR-657).
static struct ws_device_rect pixels_of(struct ws_rect rect, struct ws_rect bounds)
{
    const struct ws_rect in = ws_rect_intersect(rect, bounds);
    return (struct ws_device_rect){(uint32_t)(in.x - bounds.x), (uint32_t)(in.y - bounds.y),
                                   (uint32_t)in.width, (uint32_t)in.height};
}

static struct ws_rect bounds_of(const struct ws_port_displays *d, const struct screen *s)
{
    int32_t x = 0;
    for (size_t i = 0; i < d->count && d->screens[i] != s; i++)
        x += (int32_t)d->screens[i]->picture.width;
    return (struct ws_rect){x, 0, (int32_t)s->picture.width, (int32_t)s->picture.height};
}

static void end_frame(void *context, uint32_t display, uint64_t vsync_ns,
                      const struct ws_region *drawn)
{
    struct screen *s = screen_find(context, display);
    uint32_t buffer = 0;
    if (s == NULL)
        return;
    while (buffer < s->swap.count && s->swap.buffers[buffer].state != WS_SWAP_DRAWN)
        buffer++;
    if (!ws_swap_end(&s->swap, vsync_ns) || vsync_ns == 0)
        return;
    const struct ws_rect bounds = bounds_of(context, s);
    uint32_t count = 0;
    if (drawn->count > WS_DEVICE_RECTS_MAX) {
        s->drawn[buffer].rects[count++] = pixels_of(ws_region_bounds(drawn), bounds);
    }
    else {
        for (size_t i = 0; i < drawn->count; i++) {
            const struct ws_device_rect rect = pixels_of(drawn->rects[i], bounds);
            if (rect.width != 0)
                s->drawn[buffer].rects[count++] = rect;
        }
    }
    s->drawn[buffer].count = count;
    frames_send(s);
}

// ---- what comes ----

static void device_ready(void *context, mach_msg_header_t *message)
{
    struct screen *s = context;
    const struct ws_device_event event = ws_device_read(s->device, message);
    if (!s->opened && event.kind != WS_DEVICE_GONE)
        return; // it is looked at when it is opened
    switch (event.kind) {
    case WS_DEVICE_SHOWN:
    case WS_DEVICE_FAILED:
        if (s->number == 0 || event.number != s->number)
            break; // of buffers that are gone
        s->number = 0;
        ws_swap_answer(&s->swap, event.kind == WS_DEVICE_SHOWN);
        if (event.kind == WS_DEVICE_SHOWN) {
            s->failures = 0;
            frames_send(s);
        }
        else if (++s->failures == FAILURES_MAX) {
            s->stale = true;
        } // otherwise again at the next refresh
        break;
    case WS_DEVICE_PLUG:
        s->plugged = true;
        break;
    case WS_DEVICE_GONE:
        s->gone = true;
        break;
    case WS_DEVICE_SLEEP:
        s->asleep = true;
        frames_send(s);
        ws_device_acknowledge(s->device, event.number);
        break;
    case WS_DEVICE_WAKE:
        // What the screen shows after a sleep is not known.
        s->stale = s->stale || s->asleep;
        s->asleep = false;
        ws_device_acknowledge(s->device, event.number);
        break;
    case WS_DEVICE_NOTHING:
        break;
    }
}

static void devices_ready(void *context, mach_msg_header_t *message)
{
    struct ws_port_displays *d = context;
    (void)message;
    d->arrived = true;
}

static void timer_ready(void *context, mach_msg_header_t *message)
{
    struct ws_port_displays *d = context;
    (void)message;
    const uint64_t now = ws_port_now();
    d->armed = 0;
    for (size_t i = 0; i < d->count; i++) {
        struct screen *s = d->screens[i];
        if (s->refresh_at == 0 || s->refresh_at > now)
            continue;
        // Refreshes that were missed are over: only the last one counts.
        const uint64_t time = s->refresh_at + (now - s->refresh_at) / s->refresh_ns * s->refresh_ns;
        s->refresh_at = 0;
        frames_send(s);
        ws_server_vsync(ws_port_server_logic(d->server), s->id, time,
                        ws_swap_refresh(&s->swap, time, s->refresh_ns));
    }
}

// ---- between turns ----

static void screen_remove(struct ws_port_displays *d, size_t index)
{
    struct screen *s = d->screens[index];
    if (d->server != NULL && s->heard)
        ws_port_server_remove_source(d->server, ws_device_port(s->device));
    ws_device_close(s->device);
    free(s);
    d->count--;
    memmove(&d->screens[index], &d->screens[index + 1], (d->count - index) * sizeof(d->screens[0]));
    d->arrived = true; // one may have found no place before
}

static bool screens_add(struct ws_port_displays *d)
{
    while (d->count < WS_DISPLAYS_MAX) {
        struct ws_device *device = NULL;
        struct screen *s = calloc(1, sizeof *s); // before a device is taken that would be lost
        if (s == NULL || !ws_devices_next(d->devices, &device)) {
            free(s);
            return false;
        }
        if (device == NULL) {
            free(s);
            return true;
        }
        s->owner = d;
        s->device = device;
        s->id = ++d->ids;
        s->stale = true;
        d->screens[d->count++] = s;
    }
    return true;
}

// Whatever fails here is tried again: nobody tells of this device a second time.
static void screen_open(struct ws_port_displays *d, struct screen *s, uint64_t now)
{
    enum ws_device_opening opening = WS_DEVICE_HELD;
    s->heard = s->heard || ws_port_server_add_source(d->server, ws_device_port(s->device),
                                                     WS_PORT_SOURCE_DISPLAY, device_ready, s);
    if (s->heard)
        opening = ws_device_open(s->device);
    s->opened = opening == WS_DEVICE_OPENED;
    s->gone = s->gone || opening == WS_DEVICE_LOST;
    s->held_ns = s->held_ns == 0 ? HELD_NS : s->held_ns * 2;
    if (s->held_ns > AGAIN_NS)
        s->held_ns = AGAIN_NS;
    s->again_at = s->opened ? 0 : now + s->held_ns;
}

static void picture_take(struct screen *s, uint64_t now)
{
    const enum ws_device_state state = ws_device_picture(s->device, &s->picture);
    s->again_at = state == WS_DEVICE_TROUBLE ? now + AGAIN_NS : 0;
    if (state == WS_DEVICE_ON)
        ws_swap_init(&s->swap, s->picture.count, s->picture.seen);
    else
        s->picture = (struct ws_device_picture){0};
    const uint64_t refresh_ns =
        s->picture.refresh_mhz == 0 ? 0 : UINT64_C(1000000000000) / s->picture.refresh_mhz;
    s->refresh_ns = refresh_ns == 0 || refresh_ns > REFRESH_LONGEST_NS ? 16666666 : refresh_ns;
    s->number = 0;
    s->failures = 0;
    s->refresh_at = 0;
    s->stale = false;
}

static bool displays_tell(struct ws_port_displays *d, uint64_t now)
{
    struct ws_display list[WS_DISPLAYS_MAX];
    size_t count = 0;
    for (size_t i = 0; i < d->count; i++) {
        const struct screen *s = d->screens[i];
        if (s->picture.count != 0)
            list[count++] = (struct ws_display){
                s->id, bounds_of(d, s), 1, (uint32_t)(UINT64_C(1000000000000) / s->refresh_ns)};
    }
    return ws_server_set_displays(ws_port_server_logic(d->server), list, count, now) == WS_OK;
}

static void timer_set(struct ws_port_displays *d, uint64_t now)
{
    uint64_t first = d->changed ? now + AGAIN_NS : 0;
    for (size_t i = 0; i < d->count; i++) {
        struct screen *s = d->screens[i];
        if (s->refresh_at == 0 && s->picture.count != 0 &&
            (ws_swap_waits(&s->swap) ||
             ws_server_wants_vsync(ws_port_server_logic(d->server), s->id)))
            s->refresh_at = now - now % s->refresh_ns + s->refresh_ns;
        if (s->refresh_at != 0 && (first == 0 || s->refresh_at < first))
            first = s->refresh_at;
        if (s->again_at != 0 && (first == 0 || s->again_at < first))
            first = s->again_at;
    }
    if (first == 0 || (d->armed != 0 && d->armed <= first))
        return; // one that goes off too early asks again
    d->armed = first;
    mk_timer_arm_leeway(d->timer, MK_TIMER_CRITICAL, ws_port_ticks(first), 0);
}

void ws_port_displays_settle(struct ws_port_displays *d)
{
    const uint64_t now = ws_port_now();
    for (size_t i = d->count; i-- > 0;) {
        if (d->screens[i]->gone) {
            screen_remove(d, i);
            d->changed = true;
        }
    }
    if (d->arrived) {
        d->arrived = !screens_add(d);
        d->changed = d->changed || d->arrived;
    }
    for (size_t i = d->count; i-- > 0;) {
        struct screen *s = d->screens[i];
        if (!s->opened && s->again_at <= now)
            screen_open(d, s, now);
        if (!s->opened)
            continue; // also when it is gone: that is seen when it would be tried again
        if (s->plugged)
            ws_device_plugged(s->device);
        if (s->want_width != 0) {
            s->stale = ws_device_set_mode(s->device, s->want_width, s->want_height) || s->stale;
            s->want_width = 0;
        }
        if (s->plugged || s->stale || (s->again_at != 0 && s->again_at <= now)) {
            const bool was = s->picture.count != 0;
            s->plugged = false;
            picture_take(s, now);
            d->changed = d->changed || was || s->picture.count != 0;
        }
    }
    if (d->changed)
        d->changed = !displays_tell(d, now);
    timer_set(d, now);
}

// ---- the whole ----

struct ws_port_displays *ws_port_displays_create(void)
{
    struct ws_port_displays *d = calloc(1, sizeof *d);
    if (d == NULL)
        return NULL;
    d->devices = ws_devices_create();
    d->timer = mk_timer_create();
    if (d->devices == NULL || d->timer == MACH_PORT_NULL) {
        ws_port_displays_destroy(d);
        return NULL;
    }
    return d;
}

void ws_port_displays_destroy(struct ws_port_displays *displays)
{
    if (displays == NULL)
        return;
    displays->server = NULL;
    while (displays->count > 0)
        screen_remove(displays, displays->count - 1);
    ws_devices_destroy(displays->devices);
    if (displays->timer != MACH_PORT_NULL)
        mk_timer_destroy(displays->timer);
    free(displays);
}

struct ws_port_server_host ws_port_displays_host(struct ws_port_displays *displays)
{
    return (struct ws_port_server_host){displays, begin_frame, end_frame};
}

bool ws_port_displays_start(struct ws_port_displays *displays, struct ws_port_server *server)
{
    displays->server = server;
    if (!ws_port_server_add_source(server, displays->timer, WS_PORT_SOURCE_DISPLAY, timer_ready,
                                   displays) ||
        !ws_port_server_add_source(server, ws_devices_port(displays->devices),
                                   WS_PORT_SOURCE_DISPLAY, devices_ready, displays))
        return false;
    displays->arrived = true;
    ws_port_displays_settle(displays);
    return true; // what failed now is tried again
}

bool ws_port_displays_set_mode(struct ws_port_displays *displays, uint32_t display, uint32_t width,
                               uint32_t height)
{
    struct screen *s = screen_find(displays, display);
    if (s == NULL || !s->opened || width == 0 || height == 0)
        return false;
    s->want_width = width;
    s->want_height = height;
    return true;
}

size_t ws_port_displays_bounds(const struct ws_port_displays *displays,
                               struct ws_rect out[WS_DISPLAYS_MAX])
{
    size_t on = 0;
    for (size_t i = 0; i < displays->count; i++) {
        if (displays->screens[i]->picture.count != 0)
            out[on++] = bounds_of(displays, displays->screens[i]);
    }
    return on;
}

size_t ws_port_displays_count(const struct ws_port_displays *displays)
{
    size_t on = 0;
    for (size_t i = 0; i < displays->count; i++)
        on += displays->screens[i]->picture.count != 0;
    return on;
}

size_t ws_port_displays_swapped(const struct ws_port_displays *displays)
{
    size_t swapped = 0;
    for (size_t i = 0; i < displays->count; i++)
        swapped += displays->screens[i]->picture.count > 1;
    return swapped;
}
