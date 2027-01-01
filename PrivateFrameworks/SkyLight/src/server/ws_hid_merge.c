// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_hid_merge.h"

#include <string.h>

#define AGAIN_NS UINT64_C(10000000) // after the server had no memory
#define PAGE_KEYS 7u
#define FIRST_MODIFIER 0xE0u
#define LAST_MODIFIER 0xE7u

void ws_hid_merge_init(struct ws_hid_merge *merge, const struct ws_hid_merge_host *host,
                       uint32_t numer, uint32_t denom)
{
    memset(merge, 0, sizeof *merge);
    merge->host = *host;
    merge->numer = numer;
    merge->denom = denom;
    ws_keyboard_init(&merge->keyboard, 0, 0);
}

bool ws_hid_merge_add(struct ws_hid_merge *merge, struct ws_hid_device *device)
{
    if (merge->count == WS_HID_DEVICES_MAX)
        return false;
    merge->devices[merge->count++] = device;
    return true;
}

void ws_hid_merge_remove(struct ws_hid_merge *merge, struct ws_hid_device *device)
{
    for (size_t i = 0; i < merge->count; i++) {
        if (merge->devices[i] == device) {
            merge->devices[i] = merge->devices[--merge->count];
            return;
        }
    }
}

// An event's time in ns, but not before the last input nor after now: the kernel's word for the
// order between devices is taken, and its word for the time only as far as it can be true.
static uint64_t time_of(const struct ws_hid_merge *merge, uint64_t ticks, uint64_t now)
{
    const unsigned __int128 ns = (unsigned __int128)ticks * merge->numer / merge->denom;
    if (ns >= now)
        return now;
    return ns < merge->last ? merge->last : (uint64_t)ns;
}

// Looks at the queue of a device until it has an event that counts. false: no more this time.
static bool event_fetch(struct ws_hid_merge *merge, struct ws_hid_device *device, uint32_t *left)
{
    while (!device->waits && !device->released) {
        uint8_t bytes[WS_HID_EVENT_BYTES];
        size_t length;
        if (*left == 0)
            return false;
        if (!ws_hid_queue_take(&device->queue, bytes, sizeof bytes, &length))
            return true;
        --*left;
        if (!ws_hid_event_read(bytes, length < sizeof bytes ? length : sizeof bytes,
                               &device->event)) {
            merge->malformed++;
            continue;
        }
        const struct ws_hid_event *event = &device->event;
        // An absolute place is a tablet's or a touch screen's, which have no meaning yet.
        const bool used = (event->type == WS_HID_EVENT_KEY && event->usage_page == PAGE_KEYS &&
                           event->usage < 256) ||
                          (event->type == WS_HID_EVENT_POINTER && !event->absolute) ||
                          event->type == WS_HID_EVENT_SCROLL;
        merge->unused += !used;
        device->waits = used;
        device->begun = false;
    }
    return true;
}

// The next input of the event that is the device's oldest. false: it is done.
static bool event_input(struct ws_hid_merge *merge, struct ws_hid_device *device, uint64_t now,
                        const struct ws_rect *displays, size_t count)
{
    const struct ws_hid_event *event = &device->event;
    const uint64_t time = time_of(merge, event->time, now);
    const uint32_t modifiers = ws_keyboard_modifiers(&merge->keyboard);
    const bool first = !device->begun;
    device->begun = true;
    if (event->type == WS_HID_EVENT_KEY)
        return first && ws_keyboard_key(&merge->keyboard, &device->keyboard, (uint8_t)event->usage,
                                        event->down, time, &merge->kept);
    if (event->type == WS_HID_EVENT_POINTER)
        return (first && ws_mouse_move(&merge->mouse, event->x, event->y, time, modifiers, displays,
                                       count, &merge->kept)) ||
               ws_mouse_buttons(&merge->mouse, &device->mouse, event->buttons, time, modifiers,
                                &merge->kept);
    if (!first || (event->x == 0 && event->y == 0))
        return false;
    merge->kept = (struct ws_input){.type = WS_INPUT_SCROLL,
                                    .modifiers = modifiers,
                                    .time_ns = time,
                                    .delta_x = event->x,
                                    .delta_y = event->y};
    return true;
}

// After a loss, and with an empty queue. Every pointer event says which buttons are down, so a
// button puts itself right, and a drag is not broken where nothing was lost. A key event says
// nothing of the other keys: the kernel is asked for those that the device held, and for the
// modifiers.
static bool asked_input(struct ws_hid_merge *merge, struct ws_hid_device *device, uint64_t now)
{
    while (device->usage < 256) {
        const uint8_t usage = (uint8_t)device->usage++;
        const bool held = (device->keyboard.held[usage / 64u] >> (usage % 64u) & 1u) != 0;
        if (!held && (usage < FIRST_MODIFIER || usage > LAST_MODIFIER))
            continue;
        bool down = false;
        if (!merge->host.state(merge->host.context, device->context, usage, &down))
            down = false; // rather let go of than held for ever
        if (ws_keyboard_key(&merge->keyboard, &device->keyboard, usage, down, now, &merge->kept))
            return true;
    }
    device->asking = false;
    return false;
}

static bool gone_input(struct ws_hid_merge *merge, struct ws_hid_device *device, uint64_t now)
{
    if (ws_mouse_buttons(&merge->mouse, &device->mouse, 0, now,
                         ws_keyboard_modifiers(&merge->keyboard), &merge->kept) ||
        ws_keyboard_release(&merge->keyboard, &device->keyboard, now, &merge->kept))
        return true;
    device->released = true;
    return false;
}

// Puts the next input in `kept`. false: there is none, or *left is 0.
static bool input_next(struct ws_hid_merge *merge, uint64_t now, const struct ws_rect *displays,
                       size_t count, uint32_t *left)
{
    for (;;) {
        struct ws_hid_device *oldest = NULL;
        for (size_t i = 0; i < merge->count; i++) {
            struct ws_hid_device *device = merge->devices[i];
            if (!event_fetch(merge, device, left))
                return false;
            if (device->waits && (oldest == NULL || device->event.time < oldest->event.time))
                oldest = device;
        }
        if (oldest == NULL)
            break;
        if (event_input(merge, oldest, now, displays, count))
            return true;
        oldest->waits = false;
    }
    for (size_t i = 0; i < merge->count; i++) {
        struct ws_hid_device *device = merge->devices[i];
        if (device->queue.crowded) {
            device->queue.crowded = false;
            device->asking = !device->gone; // one that is gone lets go of all
            device->usage = 0;
            merge->losses++;
        }
        if ((device->asking && asked_input(merge, device, now)) ||
            (device->gone && !device->released && gone_input(merge, device, now)))
            return true;
    }
    return ws_keyboard_repeat(&merge->keyboard, now, &merge->kept);
}

uint64_t ws_hid_merge_run(struct ws_hid_merge *merge, uint64_t now, const struct ws_rect *displays,
                          size_t count)
{
    uint32_t left = WS_HID_EVENTS_MAX;
    while (merge->keeps || input_next(merge, now, displays, count, &left)) {
        merge->keeps = !merge->host.input(merge->host.context, &merge->kept);
        if (merge->keeps)
            return now + AGAIN_NS;
        if (merge->kept.time_ns > merge->last)
            merge->last = merge->kept.time_ns;
    }
    return left == 0 ? now : ws_keyboard_wake_time(&merge->keyboard);
}
