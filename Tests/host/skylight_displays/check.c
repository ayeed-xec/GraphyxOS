// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// ws_port_displays with the real server, over devices that are played here: each keeps a copy of
// every buffer and takes only the rectangles it is told of, shows one frame at a time, and fails,
// changes its mode, sleeps, comes and goes whenever a test says so. What is on its glass must
// always be one whole frame, as the scene was when that frame was begun.

#include <mach/mach.h>
#include <mach/mk_timer.h>

#include "machine.h"
#include "ws_port_device.h"
#include "ws_port_displays.h"

#define DEVICES (WS_DISPLAYS_MAX + 2)
#define DEVICES_RANDOM 4u
#define SIDE 96u // of the largest picture
#define WINDOWS 5u

struct held {                     // one buffer
    uint32_t *pixels;             // the program's, of exactly the picture's size
    uint32_t device[SIDE * SIDE]; // the device's copy
    uint32_t scene[SIDE * SIDE];  // what it must show
    bool whole;                   // the device takes all of it the next time
};

struct ws_device {
    bool there, taken, opened, on, broken; // taken: by ws_devices_next; broken: every frame fails
    bool copies; // it has one buffer, and a frame is on the screen at once
    uint32_t width, height, refresh_mhz;
    uint32_t next_width, next_height; // of the display that was plugged in
    struct ws_device_picture picture; // that the program was given
    struct held held[WS_SWAP_BUFFERS_MAX];
    bool stale; // the mode is another one since
    int way;    // the buffer on its way, or -1
    int glass;  // the one that is seen, or -1
    uint64_t number;
    unsigned shut;   // so many times it is not opened
    bool lost;       // it cannot be opened any more
    unsigned busy;   // so many presents find no room
    unsigned refuse; // so many pictures have no memory
    unsigned acknowledged;
    unsigned tries; // to open it
    uint64_t presents;
    unsigned pictures; // that were asked for
};

static struct {
    struct ws_device devices[DEVICES];
    struct ws_port_displays *displays;
    struct {
        mach_port_t port;
        void (*ready)(void *, mach_msg_header_t *);
        void *context;
    } sources[32];
    size_t source_count;
    unsigned refuse_sources; // so many have no memory
    uint64_t timer;          // 0: not armed
    unsigned timers;
    struct {
        uint32_t color;
        struct ws_rect bounds;
        ws_window_id id;
    } windows[WINDOWS]; // back first
    size_t window_count;
    struct peer *peer;
    int open; // frames begun and not ended
} T;

// ---- the system ----

#define SERVER ((struct ws_port_server *)(void *)&T) // only its address counts

uint64_t ws_port_now(void)
{
    return M.now;
}
uint64_t ws_port_ticks(uint64_t ns)
{
    return ns;
}
mach_port_t mk_timer_create(void)
{
    T.timers++;
    return 1;
}
kern_return_t mk_timer_destroy(mach_port_t name)
{
    CHECK(name == 1);
    T.timers--;
    return KERN_SUCCESS;
}
kern_return_t mk_timer_arm_leeway(mach_port_t name, uint64_t flags, uint64_t time, uint64_t leeway)
{
    CHECK(name == 1 && time > M.now && flags == MK_TIMER_CRITICAL && leeway == 0);
    T.timer = time;
    return KERN_SUCCESS;
}
bool ws_port_server_add_source(struct ws_port_server *server, mach_port_t port,
                               enum ws_port_source kind,
                               void (*ready)(void *context, mach_msg_header_t *message),
                               void *context)
{
    CHECK(server == SERVER);
    CHECK(kind == WS_PORT_SOURCE_DISPLAY);
    if (T.refuse_sources > 0) {
        T.refuse_sources--;
        return false;
    }
    T.sources[T.source_count].port = port;
    T.sources[T.source_count].ready = ready;
    T.sources[T.source_count++].context = context;
    return true;
}
void ws_port_server_remove_source(struct ws_port_server *server, mach_port_t port)
{
    CHECK(server == SERVER);
    size_t i = 0;
    while (i < T.source_count && T.sources[i].port != port)
        i++;
    CHECK(i < T.source_count);
    T.sources[i] = T.sources[--T.source_count];
}
struct ws_server *ws_port_server_logic(struct ws_port_server *server)
{
    CHECK(server == SERVER);
    return M.server;
}
static void deliver(mach_port_t port, mach_msg_header_t *message)
{
    for (size_t i = 0; i < T.source_count; i++) {
        if (T.sources[i].port == port) {
            T.sources[i].ready(T.sources[i].context, message);
            return;
        }
    }
}

// ---- the devices ----

#define ARRIVALS_PORT 2u
static mach_port_t port_of(const struct ws_device *device)
{
    return 10 + (mach_port_t)(device - T.devices);
}
struct ws_devices *ws_devices_create(void)
{
    return malloc(1);
}
void ws_devices_destroy(struct ws_devices *devices)
{
    free(devices);
}
mach_port_t ws_devices_port(const struct ws_devices *devices)
{
    (void)devices;
    return ARRIVALS_PORT;
}
bool ws_devices_next(struct ws_devices *devices, struct ws_device **out)
{
    (void)devices;
    for (size_t i = 0; i < DEVICES; i++) {
        if (T.devices[i].there && !T.devices[i].taken) {
            T.devices[i].taken = true;
            *out = &T.devices[i];
            return true;
        }
    }
    *out = NULL;
    return true;
}
enum ws_device_opening ws_device_open(struct ws_device *device)
{
    CHECK(device->taken && !device->opened);
    device->tries++;
    if (device->lost)
        return WS_DEVICE_LOST;
    if (device->shut > 0) {
        device->shut--;
        return WS_DEVICE_HELD;
    }
    device->opened = true;
    return WS_DEVICE_OPENED;
}
mach_port_t ws_device_port(const struct ws_device *device)
{
    return port_of(device);
}

static void buffers_drop(struct ws_device *device)
{
    for (size_t i = 0; i < WS_SWAP_BUFFERS_MAX; i++) {
        free(device->held[i].pixels);
        device->held[i].pixels = NULL;
    }
    device->picture = (struct ws_device_picture){0};
    device->way = device->glass = -1;
}
void ws_device_close(struct ws_device *device)
{
    CHECK(device->taken);
    buffers_drop(device);
    device->taken = device->opened = device->there = false;
}
enum ws_device_state ws_device_picture(struct ws_device *device, struct ws_device_picture *out)
{
    CHECK(T.open == 0 && device->opened);
    device->pictures++;
    // The mode that is on is set again: the same buffers, and one of them is still seen.
    const bool same = device->picture.count == WS_SWAP_BUFFERS_MAX &&
                      device->picture.width == device->width &&
                      device->picture.height == device->height;
    const int glass = same ? device->glass : -1;
    buffers_drop(device);
    if (!device->on || !device->there)
        return WS_DEVICE_OFF;
    if (device->refuse > 0) {
        device->refuse--;
        return WS_DEVICE_TROUBLE;
    }
    const size_t size = (size_t)device->width * device->height * 4;
    struct ws_device_picture picture = {.width = device->width,
                                        .height = device->height,
                                        .refresh_mhz = device->refresh_mhz,
                                        .row_bytes = device->width * 4,
                                        .count = device->copies ? 1 : WS_SWAP_BUFFERS_MAX};
    for (uint32_t i = 0; i < picture.count; i++) {
        device->held[i].pixels = __real_malloc(size);
        memset(device->held[i].pixels, 0xEE, size);
        memset(device->held[i].device, 0xDD, sizeof device->held[i].device);
        device->held[i].whole = !device->copies;
        picture.pixels[i] = device->held[i].pixels;
    }
    device->stale = false;
    device->glass = glass;
    picture.seen = glass == -1 ? picture.count : (uint32_t)glass;
    device->picture = *out = picture;
    return WS_DEVICE_ON;
}
static void take(struct ws_device *device, struct held *held, struct ws_device_rect rect)
{
    for (uint32_t y = rect.y; y < rect.y + rect.height; y++) {
        for (uint32_t x = rect.x; x < rect.x + rect.width; x++)
            held->device[y * device->picture.width + x] =
                held->pixels[y * device->picture.width + x];
    }
}
static void glass_check(const struct ws_device *device, const struct held *held)
{
    const size_t size = (size_t)device->picture.width * device->picture.height * 4;
    CHECK(memcmp(held->device, held->scene, size) == 0);
}
enum ws_device_result ws_device_present(struct ws_device *device, uint32_t buffer, uint64_t number,
                                        const struct ws_device_rect *rects, uint32_t count)
{
    CHECK(device->opened && buffer < device->picture.count && count <= WS_DEVICE_RECTS_MAX);
    CHECK((int)buffer != device->glass || device->copies);
    CHECK(device->way == -1);
    if (device->stale || !device->on || !device->there)
        return WS_DEVICE_STALE;
    if (device->busy > 0) {
        device->busy--;
        return WS_DEVICE_LATER;
    }
    struct held *held = &device->held[buffer];
    for (uint32_t i = 0; i < count; i++) {
        CHECK(rects[i].width > 0 && rects[i].height > 0 &&
              rects[i].x + rects[i].width <= device->picture.width &&
              rects[i].y + rects[i].height <= device->picture.height);
        take(device, held, rects[i]);
    }
    if (held->whole)
        take(device, held,
             (struct ws_device_rect){0, 0, device->picture.width, device->picture.height});
    held->whole = false;
    device->presents++;
    if (device->copies) {
        glass_check(device, held);
        device->glass = (int)buffer;
        return WS_DEVICE_DONE;
    }
    device->way = (int)buffer;
    device->number = number;
    return WS_DEVICE_TAKEN;
}

// The kinds and numbers go in the header as they are.
static void tell(struct ws_device *device, enum ws_device_event_kind kind, uint64_t number)
{
    mach_msg_header_t header = {.msgh_id = (mach_msg_id_t)(kind * 1000000 + number)};
    deliver(port_of(device), &header);
}
struct ws_device_event ws_device_read(const struct ws_device *device,
                                      const mach_msg_header_t *message)
{
    (void)device;
    return (struct ws_device_event){(enum ws_device_event_kind)(message->msgh_id / 1000000),
                                    (uint64_t)message->msgh_id % 1000000};
}
void ws_device_acknowledge(struct ws_device *device, uint64_t number)
{
    CHECK(number == 77 && device->opened);
    device->acknowledged++;
}
void ws_device_plugged(struct ws_device *device)
{
    CHECK(T.open == 0 && device->opened);
    device->on = device->next_width != 0;
    if (device->on) {
        device->width = device->next_width;
        device->height = device->next_height;
    }
}

bool ws_device_set_mode(struct ws_device *device, uint32_t width, uint32_t height)
{
    CHECK(T.open == 0);
    if (!device->on || width > SIDE || height > SIDE)
        return false;
    device->width = width;
    device->height = height;
    device->stale = true;
    return true;
}

static void device_answers(struct ws_device *device, bool good)
{
    if (device->way == -1)
        return;
    struct held *held = &device->held[device->way];
    const uint64_t number = device->number;
    good = good && !device->broken && !device->stale && device->on;
    if (good) {
        glass_check(device, held);
        device->glass = device->way;
    }
    else {
        held->whole = true;
        memset(held->device, 0xDD, sizeof held->device);
    }
    device->way = -1;
    tell(device, good ? WS_DEVICE_SHOWN : WS_DEVICE_FAILED, number);
}
static void device_add(size_t i, uint32_t width, uint32_t height, bool copies)
{
    T.devices[i] = (struct ws_device){.there = true,
                                      .on = true,
                                      .copies = copies,
                                      .width = width,
                                      .height = height,
                                      .refresh_mhz = 60000,
                                      .way = -1,
                                      .glass = -1};
    mach_msg_header_t header = {0};
    deliver(ARRIVALS_PORT, &header);
}
static void device_plug(struct ws_device *device, uint32_t width, uint32_t height)
{
    device->next_width = width;
    device->next_height = height;
    device->stale = true;
    tell(device, WS_DEVICE_PLUG, 0);
}

// ---- the server ----

static struct ws_port_server_host displays_host;

static bool begin(void *context, uint32_t display, struct ws_image *out, uint32_t *age)
{
    (void)context;
    if (!displays_host.begin_frame(displays_host.context, display, out, age))
        return false;
    T.open++;
    CHECK(T.open == 1);
    int32_t left = 0;
    for (size_t i = 0; i < DEVICES; i++) { // they stand in this order in every test
        struct ws_device *d = &T.devices[i];
        for (size_t b = 0; d->opened && b < d->picture.count; b++) {
            if (d->held[b].pixels != out->pixels)
                continue;
            CHECK(out->width == d->picture.width && out->height == d->picture.height);
            for (int32_t y = 0; y < (int32_t)out->height; y++) {
                for (int32_t x = 0; x < (int32_t)out->width; x++) {
                    uint32_t color = BACKGROUND;
                    for (size_t w = 0; w < T.window_count; w++) {
                        if (ws_rect_contains(T.windows[w].bounds, left + x, y))
                            color = T.windows[w].color;
                    }
                    d->held[b].scene[(size_t)y * out->width + (size_t)x] = color;
                }
            }
        }
        left += (int32_t)d->picture.width;
    }
    return true;
}
static void end(void *context, uint32_t display, uint64_t vsync_ns, const struct ws_region *drawn)
{
    (void)context;
    T.open--;
    CHECK(T.open == 0);
    displays_host.end_frame(displays_host.context, display, vsync_ns, drawn);
}

static bool start(void)
{
    memset(&T, 0, sizeof T);
    M = (struct machine){.epoch = EPOCH, .now = NOW_START, .map_limit = SIZE_MAX};
    M.surfaces = __real_malloc(16 * sizeof *M.surfaces);
    T.displays = ws_port_displays_create();
    if (T.displays == NULL)
        return false;
    displays_host = ws_port_displays_host(T.displays);
    struct ws_server_config config;
    struct ws_server_host host;
    machine_config(&config, &host);
    host.begin_frame = begin;
    host.end_frame = end;
    M.server = ws_server_create(&config, &host);
    if (M.server == NULL)
        return false;
    // The arrow would be over the windows.
    ws_server_input(
        M.server,
        &(struct ws_input){.type = WS_INPUT_POINTER, .x = 5000, .y = 5000, .time_ns = M.now});
    return ws_port_displays_start(T.displays, SERVER);
}
static void stop(void)
{
    ws_server_destroy(M.server);
    ws_port_displays_destroy(T.displays);
    CHECK(T.timers == 0 && M.surface_count == 0);
    free(M.surfaces);
    free(M.mail);
    free(M.contents);
}

static void windows_add(void)
{
    T.peer = peer_ready(100);
    for (uint32_t i = 0; i < WINDOWS; i++) {
        struct ws_rect bounds = {(int32_t)(i * 9), (int32_t)(i * 7), 20 + (int32_t)i, 16};
        T.windows[i].color = 0xFF000000u | (i + 1) * 0x2B1D35u;
        T.windows[i].bounds = bounds;
        T.windows[i].id = window_shown(T.peer, i + 1, bounds, T.windows[i].color);
        T.window_count++;
    }
}
static void window_move(size_t i, int32_t x, int32_t y)
{
    struct ws_rect *bounds = &T.windows[i].bounds;
    struct ws_op op = op_bounds(T.windows[i].id, x, y, bounds->width, bounds->height);
    CHECK(commit_ok(T.peer, &op, 1) == WS_OK);
    bounds->x = x;
    bounds->y = y;
}

// Time goes to whatever comes next, `answer` before the devices do. false: nothing will come.
static bool turn(bool answer)
{
    ws_port_displays_settle(T.displays);
    const uint64_t wake = ws_server_wake_time(M.server);
    uint64_t next = T.timer;
    if (wake != 0 && (next == 0 || wake < next))
        next = wake;
    if (next == 0)
        return false;
    if (next > M.now)
        M.now = next;
    if (T.timer != 0 && T.timer <= M.now) {
        T.timer = 0;
        mach_msg_header_t header = {0};
        deliver(1, &header);
        ws_port_displays_settle(T.displays);
    }
    if (wake != 0 && wake <= M.now)
        ws_server_compose(M.server, M.now);
    CHECK(T.open == 0);
    for (size_t i = 0; answer && i < DEVICES; i++)
        device_answers(&T.devices[i], true);
    ws_port_displays_settle(T.displays);
    return true;
}

// Until a frame of the device is on its way.
static void until_sent(const struct ws_device *device)
{
    for (int i = 0; device->way == -1 && i < 100; i++)
        turn(false);
    CHECK(device->way != -1);
}

// The machine comes to rest: then nothing goes on by itself, every display that is on shows the
// scene, and every commit was presented.
static void rest(void)
{
    unsigned turns = 0;
    while (turn(true) && turns < 1000)
        turns++;
    CHECK(turns < 1000);
    size_t on = 0, swapped = 0;
    for (size_t i = 0; i < DEVICES; i++) {
        struct ws_device *d = &T.devices[i];
        if (!d->opened || d->picture.count == 0)
            continue;
        on++;
        swapped += !d->copies;
        CHECK(d->glass != -1 && d->way == -1);
        if (d->glass == -1)
            continue;
        glass_check(d, &d->held[d->glass]);
        // And it is the scene of now: a new frame would look the same.
        int32_t left = 0;
        for (size_t before = 0; before < i; before++)
            left += (int32_t)T.devices[before].picture.width;
        for (int32_t p = 0; p < (int32_t)(d->picture.width * d->picture.height); p++) {
            const int32_t x = left + p % (int32_t)d->picture.width,
                          y = p / (int32_t)d->picture.width;
            uint32_t color = BACKGROUND;
            for (size_t w = 0; w < T.window_count; w++) {
                if (ws_rect_contains(T.windows[w].bounds, x, y))
                    color = T.windows[w].color;
            }
            CHECK(d->held[d->glass].device[p] == color);
        }
    }
    CHECK(ws_port_displays_count(T.displays) == on);
    CHECK(ws_port_displays_swapped(T.displays) == swapped);
    if (T.peer != NULL)
        CHECK(T.peer->commits_done == T.peer->commits_presented);
}

// ---- the tests ----

static void t_none(void)
{
    CHECK(start());
    CHECK(ws_port_displays_count(T.displays) == 0);
    windows_add();
    rest();                       // commits are presented without any display
    device_add(0, 64, 48, false); // and one that comes later shows them
    rest();
    CHECK(ws_port_displays_count(T.displays) == 1);
    stop();
}

static void t_course(bool copies)
{
    CHECK(start());
    device_add(0, 64, 48, copies);
    windows_add();
    rest();
    struct ws_device *d = &T.devices[0];
    const uint64_t from = M.now, presents = d->presents;
    for (int32_t i = 0; i < 60; i++) { // a window that moves all the time
        window_move(2, i % 40, i % 30);
        const uint64_t before = d->presents;
        for (int k = 0; d->presents == before && k < 100; k++)
            CHECK(turn(true));
    }
    rest();
    // One frame a refresh, neither more nor less.
    CHECK(d->presents - presents == 60);
    CHECK(M.now - from >= 59 * REFRESH_NS && M.now - from <= 63 * REFRESH_NS);
    stop();
}

// A device that answers late: two more frames are drawn, then the server waits, and nothing is
// lost.
static void t_slow(void)
{
    CHECK(start());
    device_add(0, 64, 48, false);
    windows_add();
    rest();
    struct ws_device *d = &T.devices[0];
    for (int32_t i = 0; i < 30; i++) {
        window_move(1, i, i);
        for (int k = 0; k < 4; k++)
            turn(false);
        if (i % 5 == 4)
            device_answers(d, true);
    }
    rest();
    d->busy = 7;
    const unsigned pictures = d->pictures;
    window_move(1, 3, 3);
    rest();
    CHECK(d->busy == 0 && d->pictures == pictures); // no reason for new buffers
    stop();
}

static void t_failures(void)
{
    CHECK(start());
    device_add(0, 64, 48, false);
    windows_add();
    rest();
    struct ws_device *d = &T.devices[0];
    window_move(0, 30, 20);
    until_sent(d);
    device_answers(d, false); // once: the same frame is shown a refresh later
    rest();
    d->broken = true; // for a while: new buffers are asked for, and it goes on trying
    window_move(0, 10, 10);
    for (int i = 0; i < 40; i++)
        CHECK(turn(true));
    d->broken = false;
    rest();
    d->refuse = 3; // no memory after a mode change: it is off, and looked at again
    device_plug(d, 80, 60);
    ws_port_displays_settle(T.displays);
    CHECK(ws_port_displays_count(T.displays) == 0);
    rest();
    CHECK(ws_port_displays_count(T.displays) == 1 && d->refuse == 0 && d->picture.width == 80);
    stop();
}

// Two of them, a mode change while a frame is on its way, one unplugged and plugged in, and one
// that is taken out for good.
static void t_changes(void)
{
    CHECK(start());
    device_add(0, 64, 48, false);
    device_add(1, 32, 40, false);
    windows_add();
    window_move(4, 60, 5); // on both
    rest();
    CHECK(ws_port_displays_count(T.displays) == 2);
    struct ws_device *d = T.devices;
    window_move(3, 50, 10);
    until_sent(&d[0]);
    device_plug(&d[0], 96, 64);
    device_answers(&d[0], true); // which fails: the buffer is of the mode before
    rest();
    CHECK(d[0].picture.width == 96);
    window_move(3, 90, 10);
    rest();
    // The answer of a frame that is of no buffer any more.
    window_move(3, 40, 10);
    until_sent(&d[0]);
    const uint64_t number = d[0].number;
    device_plug(&d[0], 64, 64);
    ws_port_displays_settle(T.displays);
    tell(&d[0], WS_DEVICE_SHOWN, number);
    until_sent(&d[0]);
    tell(&d[0], WS_DEVICE_SHOWN, number); // nor is it that of the frame on its way now
    window_move(3, 41, 10);
    for (int i = 0; i < 4; i++)
        turn(false);
    rest();
    device_plug(&d[1], 0, 0);
    ws_port_displays_settle(T.displays);
    CHECK(ws_port_displays_count(T.displays) == 1);
    window_move(3, 1, 1);
    for (int i = 0; i < 20; i++)
        turn(true);
    device_plug(&d[1], 48, 48);
    rest();
    CHECK(ws_port_displays_count(T.displays) == 2 && d[1].picture.width == 48);
    tell(&d[0], WS_DEVICE_GONE, 0);
    rest();
    CHECK(ws_port_displays_count(T.displays) == 1 && !d[0].opened);
    window_move(3, 5, 8);
    rest();
    tell(&d[1], WS_DEVICE_GONE, 0);
    rest();
    CHECK(ws_port_displays_count(T.displays) == 0);
    stop();
}

// The program itself asks for another size, with a frame on its way and one more drawn.
static void t_modes(void)
{
    CHECK(start());
    device_add(0, 64, 48, false);
    windows_add();
    rest();
    struct ws_device *d = &T.devices[0];
    for (uint32_t i = 0; i < 12; i++) {
        window_move(2, (int32_t)i * 2, 5);
        until_sent(d);
        window_move(2, (int32_t)i * 2 + 1, 5);
        turn(false);
        CHECK(ws_port_displays_set_mode(T.displays, 1, 60 + i, 90 - i));
        rest();
        CHECK(d->picture.width == 60 + i && d->picture.height == 90 - i);
    }
    const unsigned pictures = d->pictures;
    CHECK(ws_port_displays_set_mode(T.displays, 1, 4000, 90)); // it has none such
    rest();
    CHECK(d->pictures == pictures);
    CHECK(!ws_port_displays_set_mode(T.displays, 2, 64, 48));
    CHECK(!ws_port_displays_set_mode(T.displays, 1, 0, 48));
    stop();
}

static void t_sleep(void)
{
    CHECK(start());
    device_add(0, 64, 48, false);
    windows_add();
    rest();
    struct ws_device *d = &T.devices[0];
    tell(d, WS_DEVICE_SLEEP, 77);
    CHECK(d->acknowledged == 1);
    const uint64_t presents = d->presents;
    for (int32_t i = 0; i < 20; i++) { // programs go on
        window_move(1, i, 2);
        while (turn(true))
            ;
        CHECK(T.peer->commits_done == T.peer->commits_presented);
    }
    CHECK(d->presents == presents);
    tell(d, WS_DEVICE_WAKE, 77);
    CHECK(d->acknowledged == 2);
    rest();
    CHECK(d->presents > presents);
    stop();
}

// The server before this one is not ended yet, and has the framebuffer: it is opened as soon as it
// can be. Nobody tells of it.
static void t_held(void)
{
    for (unsigned held = 0; held < 12; held++) {
        CHECK(start());
        windows_add();
        rest();
        struct ws_device *d = &T.devices[0];
        device_add(0, 64, 48, false);
        d->shut = held;
        T.refuse_sources = held % 3 == 2; // and memory is short as well
        ws_port_displays_settle(T.displays);
        device_add(1, 32, 40, false); // one that can be opened does not wait for it
        ws_port_displays_settle(T.displays);
        CHECK(T.devices[1].opened && d->opened == (held == 0));
        if (held > 0) {
            CHECK(!ws_port_displays_set_mode(T.displays, 1, 60, 40));
            tell(d, WS_DEVICE_PLUG, 0);
            tell(d, WS_DEVICE_SLEEP, 77);
        }
        const uint64_t from = M.now;
        while (!d->opened && turn(true))
            ;
        // 10 ms, 20, 40 and so on until it is a second.
        CHECK(M.now - from <= (held < 6 ? UINT64_C(700000000) : held * UINT64_C(1000000000)));
        CHECK(held == 0 || M.now - from >= 10000000);
        rest();
        CHECK(ws_port_displays_count(T.displays) == 2 && d->tries == held + 1);
        stop();
    }
}

// One that goes while it is waited for, told of or not.
static void t_lost(bool told)
{
    CHECK(start());
    windows_add();
    device_add(0, 64, 48, false);
    struct ws_device *d = &T.devices[0];
    d->shut = 1000;
    for (int i = 0; i < 5; i++)
        CHECK(turn(true));
    CHECK(d->taken && !d->opened);
    if (told)
        tell(d, WS_DEVICE_GONE, 0);
    else
        d->lost = true;
    rest();
    CHECK(!d->taken && T.source_count == 2);
    stop();
}

// More than there is room for: the next one gets the place of one that goes.
static void t_many(void)
{
    CHECK(start());
    windows_add();
    for (size_t i = 0; i < DEVICES; i++)
        device_add(i, 24, 20, false);
    rest();
    CHECK(ws_port_displays_count(T.displays) == WS_DISPLAYS_MAX);
    for (size_t i = 0; i < DEVICES - WS_DISPLAYS_MAX; i++) {
        CHECK(!T.devices[WS_DISPLAYS_MAX + i].opened);
        tell(&T.devices[i], WS_DEVICE_GONE, 0);
        rest();
        CHECK(T.devices[WS_DISPLAYS_MAX + i].opened);
        CHECK(ws_port_displays_count(T.displays) == WS_DISPLAYS_MAX);
    }
    stop();
}

static uint32_t next_random(uint32_t *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

static void t_random(uint32_t seed)
{
    CHECK(start());
    windows_add();
    for (unsigned step = 0; step < 400; step++) {
        const uint32_t r = next_random(&seed);
        struct ws_device *d = &T.devices[(r >> 6) % DEVICES_RANDOM];
        const uint32_t width = 20 + (r >> 8) % (SIDE - 20), height = 20 + (r >> 16) % (SIDE - 20);
        switch (r % 32) {
        case 0:
            // In their order, as `begin` counts on.
            for (size_t i = 0; i < DEVICES_RANDOM; i++) {
                if (!T.devices[i].there && !T.devices[i].taken) {
                    bool last = true;
                    for (size_t k = i; k < DEVICES_RANDOM; k++)
                        last = last && !T.devices[k].taken;
                    if (last) {
                        device_add(i, width, height, (r >> 24) % 4 == 0);
                        T.devices[i].shut = (r >> 27) % 4;
                        T.refuse_sources = (r >> 29) % 2;
                    }
                    break;
                }
            }
            break;
        case 1:
            if (d->opened)
                device_plug(d, (r >> 24) % 4 == 0 ? 0 : width, height);
            break;
        case 2:
            if (d->taken && (r >> 24) % 4 == 0)
                tell(d, WS_DEVICE_GONE, 0);
            break;
        case 3:
            d->busy = (r >> 8) % 4;
            ws_port_displays_set_mode(T.displays, 1 + (r >> 12) % 4, width, height);
            break;
        case 4:
            d->refuse = (r >> 8) % 3;
            break;
        case 5:
            if (d->opened)
                tell(d, WS_DEVICE_SLEEP, 77);
            break;
        case 6:
        case 7:
            if (d->opened)
                tell(d, WS_DEVICE_WAKE, 77);
            break;
        case 8:
        case 9:
            device_answers(d, false);
            break;
        case 10:
        case 11:
        case 12:
        case 13:
            device_answers(d, true);
            break;
        case 14:
        case 15:
        case 16:
        case 17:
        case 18:
        case 19:
            window_move((r >> 8) % WINDOWS, (int32_t)((r >> 11) % 300) - 20,
                        (int32_t)((r >> 21) % 90) - 10);
            break;
        default:
            turn(r % 2 == 0);
            break;
        }
    }
    for (size_t i = 0; i < DEVICES_RANDOM; i++) {
        if (T.devices[i].opened)
            tell(&T.devices[i], WS_DEVICE_WAKE, 77);
        T.devices[i].busy = T.devices[i].refuse = 0;
    }
    rest();
    stop();
}

// Every allocation fails once. What was not done is done a second later at the most.
static void t_no_memory(void)
{
    for (long at = 1;; at++) {
        alloc_failed = false;
        alloc_countdown = at;
        const bool started = start();
        if (started)
            device_add(0, 64, 48, false);
        for (int i = 0; started && i < 6; i++)
            turn(true);
        const bool failed = alloc_failed;
        alloc_countdown = -1;
        if (started) {
            windows_add();
            rest();
            CHECK(ws_port_displays_count(T.displays) == 1);
        }
        stop();
        if (!failed)
            break;
    }
}

int main(void)
{
    t_none();
    t_course(false);
    t_course(true);
    t_slow();
    t_failures();
    t_changes();
    t_modes();
    t_sleep();
    t_held();
    t_lost(true);
    t_lost(false);
    t_many();
    t_no_memory();
    for (uint32_t seed = 1; seed <= 400; seed++)
        t_random(seed * 2654435761u);
    printf("skylight_displays: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
