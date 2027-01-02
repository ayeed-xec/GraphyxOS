// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_port_input.h"

#include <IOKit/IOReturn.h>
#include <IOKit/IOTypes.h>
#include <mach/mach_time.h>
#include <mach/mk_timer.h>
#include <stdlib.h>
#include <string.h>

#include "device.h"
#include "ws_hid_merge.h"
#include "ws_port_io.h"

// IOHIDEventServiceUserClient.
enum { OPEN = 0, COPY_EVENT = 2 };
#define EVENTS_CLASS "IOHIDEventService"
#define KEYBOARD_EVENT 3u // kIOHIDEventTypeKeyboard
#define PAGE_KEYS 7u

#define HELD_NS UINT64_C(10000000) // to a device that cannot be opened, and each time twice that
#define AGAIN_NS UINT64_C(1000000000)

struct device {
    struct ws_hid_device hid;
    mach_port_t service;
    mach_port_t connection; // null until it is open
    uint64_t again_at;
    uint64_t held_ns;
    bool gone;
};

struct ws_port_input {
    const struct ws_port_displays *displays;
    struct ws_port_server *server;
    struct ws_hid_merge merge;
    struct device *devices[WS_HID_DEVICES_MAX];
    size_t count;
    mach_port_t io;
    mach_port_t events;  // where every queue says that it is no longer empty
    mach_port_t changes; // of which devices there are
    mach_port_t timer;
    mach_port_t came; // the iterators of both kinds of change
    mach_port_t went;
    uint64_t armed; // when the timer goes off; 0 for never
    bool changed;
};

// ---- what the merge asks for ----

static bool input_give(void *context, const struct ws_input *input)
{
    const struct ws_port_input *in = context;
    return ws_server_input(ws_port_server_logic(in->server), input) != WS_ERR_NO_MEMORY;
}

// What a key does now: the event that the service would send of it.
static bool key_state(void *context, void *device, uint8_t usage, bool *down)
{
    const struct device *d = device;
    const uint64_t in[2] = {KEYBOARD_EVENT, 0};
    uint32_t asked[WS_HID_EVENT_BYTES / 4] = {
        [6] = 1, [7] = 32, [8] = KEYBOARD_EVENT, [11] = PAGE_KEYS | (uint32_t)usage << 16};
    io_struct_inband_t answer;
    io_scalar_inband64_t scalars;
    mach_msg_type_number_t size = sizeof answer, count = 0;
    mach_vm_size_t none = 0;
    struct ws_hid_event event;
    (void)context;
    if (io_connect_method(d->connection, COPY_EVENT, (uint64_t *)(uintptr_t)in, 2, (char *)asked,
                          sizeof asked, 0, 0, answer, &size, scalars, &count, 0,
                          &none) != KERN_SUCCESS ||
        !ws_hid_event_read(answer, size, &event) || event.type != WS_HID_EVENT_KEY ||
        event.usage_page != PAGE_KEYS || event.usage != usage)
        return false;
    *down = event.down;
    return true;
}

// ---- what comes ----

static void timer_set(struct ws_port_input *in, uint64_t first)
{
    if (first == 0 || (in->armed != 0 && in->armed <= first))
        return; // one that goes off too early asks again
    in->armed = first;
    mk_timer_arm_leeway(in->timer, MK_TIMER_CRITICAL, ws_port_ticks(first), 0);
}

static void events_take(struct ws_port_input *in)
{
    struct ws_rect bounds[WS_DISPLAYS_MAX];
    const size_t count = ws_port_displays_bounds(in->displays, bounds);
    timer_set(in, ws_hid_merge_run(&in->merge, ws_port_now(), bounds, count));
}

// Also while a frame is made. The message says only that there is something: of which device does
// not matter, for the oldest event of all comes first.
static void events_ready(void *context, mach_msg_header_t *message)
{
    (void)message;
    events_take(context);
}

static void timer_ready(void *context, mach_msg_header_t *message)
{
    struct ws_port_input *in = context;
    (void)message;
    in->armed = 0;
    events_take(in);
}

static void changes_ready(void *context, mach_msg_header_t *message)
{
    struct ws_port_input *in = context;
    (void)message;
    in->changed = true;
}

// ---- devices ----

static void device_close(struct device *device)
{
    // The queue's memory is the connection's and goes with it: nobody else may free it.
    ws_io_close(device->connection);
    ws_io_release(device->service);
    free(device);
}

static bool events_open(struct ws_port_input *in, struct device *device)
{
    mach_vm_address_t address = 0;
    mach_vm_size_t size = 0;
    io_struct_inband_t data;
    io_scalar_inband64_t scalars;
    uint64_t options = 0;
    mach_msg_type_number_t data_size = 0, count = 0;
    mach_vm_size_t none = 0;
    if (ws_io_open(device->service, 0, &device->connection) != KERN_SUCCESS)
        return false;
    if (io_connect_map_memory_into_task(device->connection, 0, mach_task_self(), &address, &size,
                                        kIOMapAnywhere) == KERN_SUCCESS &&
        ws_hid_queue_init(&device->hid.queue, (void *)(uintptr_t)address, size) &&
        io_connect_set_notification_port(device->connection, 0, in->events, 0) == KERN_SUCCESS &&
        io_connect_method(device->connection, OPEN, &options, 1, NULL, 0, 0, 0, data, &data_size,
                          scalars, &count, 0, &none) == KERN_SUCCESS &&
        ws_hid_merge_add(&in->merge, &device->hid))
        return true;
    ws_io_close(device->connection);
    device->connection = MACH_PORT_NULL;
    return false;
}

static void device_try(struct ws_port_input *in, struct device *device, uint64_t now)
{
    if (events_open(in, device)) {
        device->again_at = 0;
        return;
    }
    device->held_ns = device->held_ns == 0 ? HELD_NS : device->held_ns * 2;
    if (device->held_ns > AGAIN_NS)
        device->held_ns = AGAIN_NS;
    device->again_at = now + device->held_ns;
}

// false: no memory, or no room for one more. What is left in the iterator is taken later.
static bool devices_add(struct ws_port_input *in)
{
    while (in->count < WS_HID_DEVICES_MAX) {
        struct device *device = calloc(1, sizeof *device); // before a service is taken
        if (device == NULL)
            return false;
        if (io_iterator_next(in->came, &device->service) != KERN_SUCCESS ||
            device->service == MACH_PORT_NULL) {
            free(device);
            return true;
        }
        device->hid.context = device;
        in->devices[in->count++] = device;
    }
    return false;
}

static void devices_mark_gone(struct ws_port_input *in)
{
    mach_port_t service = MACH_PORT_NULL;
    while (io_iterator_next(in->went, &service) == KERN_SUCCESS && service != MACH_PORT_NULL) {
        for (size_t i = 0; i < in->count; i++) {
            // The same object has the same name.
            if (in->devices[i]->service == service)
                in->devices[i]->gone = in->devices[i]->hid.gone = true;
        }
        ws_io_release(service);
        service = MACH_PORT_NULL;
    }
}

void ws_port_input_settle(struct ws_port_input *in)
{
    const uint64_t now = ws_port_now();
    bool take = false;
    if (in->changed) {
        // First those that came, so that one that is gone already is known.
        in->changed = !devices_add(in);
        devices_mark_gone(in);
        take = true;
    }
    for (size_t i = in->count; i-- > 0;) {
        struct device *device = in->devices[i];
        if (device->connection == MACH_PORT_NULL && !device->gone && device->again_at <= now)
            device_try(in, device, now);
    }
    if (take)
        events_take(in); // a device that is gone lets go of what it holds
    for (size_t i = in->count; i-- > 0;) {
        struct device *device = in->devices[i];
        if (device->gone && (device->connection == MACH_PORT_NULL || device->hid.released)) {
            ws_hid_merge_remove(&in->merge, &device->hid);
            in->devices[i] = in->devices[--in->count];
            device_close(device);
        }
        else if (device->again_at != 0) {
            timer_set(in, device->again_at);
        }
    }
    if (in->changed)
        timer_set(in, now + AGAIN_NS);
}

// ---- the whole ----

struct ws_port_input *ws_port_input_create(const struct ws_port_displays *displays)
{
    struct ws_port_input *in = calloc(1, sizeof *in);
    if (in == NULL)
        return NULL;
    const struct ws_hid_merge_host host = {in, input_give, key_state};
    mach_timebase_info_data_t base;
    mach_timebase_info(&base);
    ws_hid_merge_init(&in->merge, &host, base.numer, base.denom);
    in->displays = displays;
    in->io = ws_io_main();
    in->events = ws_io_port_create();
    in->changes = ws_io_port_create();
    in->timer = mk_timer_create();
    if (in->events == MACH_PORT_NULL || in->changes == MACH_PORT_NULL ||
        in->timer == MACH_PORT_NULL) {
        ws_port_input_destroy(in);
        return NULL;
    }
    in->went = ws_io_notify(in->io, "IOServiceTerminate", EVENTS_CLASS, in->changes);
    in->came = ws_io_notify(in->io, "IOServiceFirstMatch", EVENTS_CLASS, in->changes);
    if (in->went == MACH_PORT_NULL || in->came == MACH_PORT_NULL) {
        ws_port_input_destroy(in);
        return NULL;
    }
    return in;
}

void ws_port_input_destroy(struct ws_port_input *input)
{
    if (input == NULL)
        return;
    while (input->count > 0)
        device_close(input->devices[--input->count]);
    ws_io_release(input->came);
    ws_io_release(input->went);
    ws_io_release(input->io);
    ws_io_port_destroy(input->events);
    ws_io_port_destroy(input->changes);
    if (input->timer != MACH_PORT_NULL)
        mk_timer_destroy(input->timer);
    free(input);
}

bool ws_port_input_start(struct ws_port_input *input, struct ws_port_server *server)
{
    input->server = server;
    if (!ws_port_server_add_source(server, input->events, WS_PORT_SOURCE_INPUT, events_ready,
                                   input) ||
        !ws_port_server_add_source(server, input->timer, WS_PORT_SOURCE_INPUT, timer_ready,
                                   input) ||
        !ws_port_server_add_source(server, input->changes, WS_PORT_SOURCE_DISPLAY, changes_ready,
                                   input))
        return false;
    input->changed = true;
    ws_port_input_settle(input);
    return true;
}

struct ws_port_input_counts ws_port_input_count(const struct ws_port_input *input)
{
    return (struct ws_port_input_counts){input->merge.count, input->merge.malformed,
                                         input->merge.unused, input->merge.losses};
}
