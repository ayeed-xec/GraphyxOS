// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// From the event queues of all keyboards and mice to the one order of inputs that the server gets
// (ADR-663): the oldest event first, whichever device it is of. An input that the server has no
// memory for is kept and given again, so none is left out or changes places. Makes no system call.

#ifndef WS_HID_MERGE_H
#define WS_HID_MERGE_H

#include "ws_hid.h"
#include "ws_hid_events.h"

#define WS_HID_DEVICES_MAX 64u
#define WS_HID_EVENTS_MAX 1024u // that one call of ws_hid_merge_run takes

// One device's event service. All 0 but `queue` and `context` for a new one.
struct ws_hid_device {
    struct ws_hid_queue queue;
    void *context; // for `state`
    struct ws_keyboard_device keyboard;
    struct ws_mouse_device mouse;
    struct ws_hid_event event; // the oldest that is not done, when `waits`
    bool waits;
    bool begun;    // and its first input is made
    bool gone;     // the caller says so: what is in its queue still counts, then it lets go of all
    bool released; // and has, and can be removed
    bool asking;   // after a loss: what the next usage's key does now
    uint16_t usage;
};

struct ws_hid_merge_host {
    void *context;
    // ws_server_input. false: no memory, and it is called again with the same one.
    bool (*input)(void *context, const struct ws_input *input);
    // What a key of page 7 does now, by the kernel, which may be later than what is in the queue.
    // false: it does not say.
    bool (*state)(void *context, void *device, uint8_t usage, bool *down);
};

struct ws_hid_merge {
    struct ws_hid_merge_host host;
    struct ws_keyboard keyboard;
    struct ws_mouse mouse;
    uint32_t numer, denom; // ns in a unit of mach_absolute_time
    struct ws_hid_device *devices[WS_HID_DEVICES_MAX];
    size_t count;
    struct ws_input kept; // when `keeps`
    bool keeps;
    uint64_t last;      // the time of the last input: none is given an earlier one
    uint64_t malformed; // events that were none
    uint64_t unused;    // of a kind that the server has no use for
    uint64_t losses;    // how often a queue may have lost some
};

// 0 for a time as ws_keyboard_init.
void ws_hid_merge_init(struct ws_hid_merge *merge, const struct ws_hid_merge_host *host,
                       uint32_t numer, uint32_t denom);

// false: there are too many.
bool ws_hid_merge_add(struct ws_hid_merge *merge, struct ws_hid_device *device);
void ws_hid_merge_remove(struct ws_hid_merge *merge, struct ws_hid_device *device); // `released`

// Gives the server all that the devices have, and the repeat that is due. `displays` are the
// server's. Returns when to call it again if no device says anything until then: 0 for never, `now`
// for at once, because there was more than WS_HID_EVENTS_MAX.
uint64_t ws_hid_merge_run(struct ws_hid_merge *merge, uint64_t now, const struct ws_rect *displays,
                          size_t count);

#endif
