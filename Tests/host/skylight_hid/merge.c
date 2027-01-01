// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// ws_hid_merge.c with a model of the kernel: queues that fill up, and keys whose state it knows.

#include "kernel_queue.h"
#include "ws_hid_merge.h"

#include <math.h>
#include <stdio.h>

int merge_check(unsigned long *all); // how many failed

static unsigned long checks;
static unsigned long failed;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failed++;                                                                              \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                   \
        }                                                                                          \
    } while (0)

static uint32_t dice(uint32_t sides)
{
    static uint64_t state = UINT64_C(0xD1B54A32D192ED03);
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)(state >> 32) % sides;
}

enum { DEVICES = 3, QUEUE = 2048, TAKEN = 8192 };
enum { A = 4, B = 5, LEFT_SHIFT = 0xE1, KEYBOARD = 3, SCROLL = 6, POINTER = 17 };

static const struct ws_rect screen = {0, 0, 1000, 800};

struct kernel_device {
    uint32_t *memory;
    bool down[256];
    bool silent; // does not say what a key does
    struct ws_hid_device device;
};

struct machine {
    struct kernel_device devices[DEVICES];
    struct ws_hid_merge merge;
    struct ws_input taken[TAKEN];
    size_t count;
    uint32_t refuse; // one in so many inputs, 0 for none
    unsigned asked;
};

static bool input(void *context, const struct ws_input *in)
{
    struct machine *m = context;
    if (m->refuse != 0 && dice(m->refuse) == 0)
        return false;
    if (m->count < TAKEN)
        m->taken[m->count] = *in;
    m->count++;
    return true;
}

static bool state(void *context, void *device, uint8_t usage, bool *down)
{
    struct machine *m = context;
    const struct kernel_device *d = device;
    m->asked++;
    *down = d->down[usage];
    return !d->silent;
}

static struct machine *machine_new(void)
{
    struct machine *m = calloc(1, sizeof *m);
    if (m == NULL)
        abort();
    const struct ws_hid_merge_host host = {m, input, state};
    ws_hid_merge_init(&m->merge, &host, 125, 3); // as arm64
    for (size_t i = 0; i < DEVICES; i++) {
        struct kernel_device *d = &m->devices[i];
        d->memory = queue_new(QUEUE);
        d->device.context = d;
        CHECK(ws_hid_queue_init(&d->device.queue, d->memory, WORDS * 4 + QUEUE));
        CHECK(ws_hid_merge_add(&m->merge, &d->device));
    }
    return m;
}

static void machine_free(struct machine *m)
{
    for (size_t i = 0; i < DEVICES; i++)
        free(m->devices[i].memory);
    free(m);
}

static uint64_t run(struct machine *m, uint64_t now)
{
    return ws_hid_merge_run(&m->merge, now, &screen, 1);
}

static bool event_put(struct machine *m, size_t device, uint64_t ticks, uint32_t type, uint32_t a,
                      uint32_t b, uint32_t c)
{
    uint32_t entry[15] = {0};
    memcpy(entry, &ticks, 8);
    entry[6] = 1;
    entry[7] = 32;
    entry[8] = type;
    entry[11] = a;
    entry[12] = b;
    entry[14] = c;
    return put(m->devices[device].memory, entry, sizeof entry);
}

static bool key(struct machine *m, size_t device, uint64_t ticks, uint8_t usage, bool down)
{
    m->devices[device].down[usage] = down;
    return event_put(m, device, ticks, KEYBOARD, 7u | (uint32_t)usage << 16, down, 0);
}

static uint32_t fixed(int value)
{
    return (uint32_t)(value * 65536);
}

static bool is_key(const struct ws_input *in, uint8_t usage, bool down, uint32_t modifiers)
{
    return in->type == WS_INPUT_KEY && in->key_code == (uint16_t)ws_key_code(usage) &&
           in->down == down && !in->repeat && in->modifiers == modifiers;
}

static void test_order(void)
{
    struct machine *m = machine_new();
    // By time and not by device: shift on the one, a letter on the other, a click on the third.
    key(m, 0, 30, LEFT_SHIFT, true);
    key(m, 0, 90, LEFT_SHIFT, false);
    key(m, 1, 60, A, true);
    key(m, 1, 120, A, false);
    event_put(m, 2, 75, POINTER, fixed(3), fixed(-2), 1);
    event_put(m, 2, 105, SCROLL, fixed(-1), fixed(2), 0);
    CHECK(run(m, 1000000) == 0 && m->count == 7);
    const struct ws_input *in = m->taken;
    CHECK(in[0].type == WS_INPUT_MODIFIERS && in[0].modifiers == WS_MOD_SHIFT);
    CHECK(in[0].time_ns == 1250);
    CHECK(is_key(&in[1], A, true, WS_MOD_SHIFT) && in[1].time_ns == 2500);
    CHECK(in[2].type == WS_INPUT_POINTER && in[2].delta_x == 3 && in[2].delta_y == -2);
    CHECK(in[3].type == WS_INPUT_BUTTON && in[3].down && in[3].button == 0);
    CHECK(in[2].modifiers == WS_MOD_SHIFT && in[3].modifiers == WS_MOD_SHIFT);
    CHECK(in[4].type == WS_INPUT_MODIFIERS && in[4].modifiers == 0);
    CHECK(in[5].type == WS_INPUT_SCROLL && in[5].delta_x == -1 && in[5].delta_y == 2);
    CHECK(is_key(&in[6], A, false, 0) && in[6].time_ns == 5000);

    // A time before the last input's, and one that is yet to come.
    key(m, 0, 1, A, true);
    key(m, 1, UINT64_MAX, B, true);
    run(m, 2000000);
    CHECK(m->count == 9 && in[7].time_ns == 5000 && in[8].time_ns == 2000000);

    // What the server has no use for.
    event_put(m, 0, 1, 1, 0, 0, 0);
    event_put(m, 0, 1, KEYBOARD, 12u | 0xE9u << 16, 1, 0); // louder
    event_put(m, 0, 1, KEYBOARD, 7u | 0x104u << 16, 1, 0); // no usage of that page
    event_put(m, 0, 1, SCROLL, 0, 0, 0);
    event_put(m, 0, 1, POINTER, 0x80000000u, 0, 0);
    put(m->devices[0].memory, "abcd", 4);
    run(m, 2000000);
    CHECK(m->count == 9 && m->merge.unused == 3 && m->merge.malformed == 2);
    machine_free(m);
}

// An older event of another mouse, which comes when the first one's is half done.
// What is left of value / 32767 after the driver, the event service and the event (IOHIDFamily).
static uint32_t place_of(uint32_t value)
{
    const uint64_t calibrated = value * UINT64_C(65536) / 32767;
    return (uint32_t)(((calibrated * 32767) >> 16 << 16) / 32767);
}

static bool tablet(struct machine *m, size_t device, uint64_t ticks, uint32_t x, uint32_t y,
                   uint32_t buttons)
{
    const uint32_t entry[15] = {[0] = (uint32_t)ticks, [6] = 1,           [7] = 32,
                                [8] = POINTER,         [9] = 1,           [11] = place_of(x),
                                [12] = place_of(y),    [13] = 0x12345678, [14] = buttons};
    return put(m->devices[device].memory, entry, sizeof entry);
}

static void test_tablet(void)
{
    struct machine *m = machine_new();
    const struct ws_input *in = m->taken;
    // It comes down in the middle, a mouse moves the pointer away, and it lifts where it was.
    tablet(m, 0, 10, 16384, 16384, 1);
    event_put(m, 1, 20, POINTER, fixed(-100), fixed(50), 0);
    tablet(m, 0, 30, 16384, 16384, 0);
    tablet(m, 0, 40, 16384, 16384, 0);
    run(m, 1000000);
    CHECK(m->count == 5 && m->merge.unused == 0);
    CHECK(in[0].type == WS_INPUT_POINTER && (int)in[0].x == 500 && (int)in[0].y == 400);
    CHECK(in[0].delta_x == in[0].x && in[0].delta_y == in[0].y);
    CHECK(in[1].type == WS_INPUT_BUTTON && in[1].down);
    CHECK(in[2].type == WS_INPUT_POINTER && in[2].x == in[0].x - 100 && in[2].y == in[0].y + 50);
    CHECK(in[3].type == WS_INPUT_POINTER && in[3].x == in[0].x && in[3].delta_x == 100);
    CHECK(in[4].type == WS_INPUT_BUTTON && !in[4].down);
    // The corners are on the display.
    tablet(m, 0, 50, 0, 0, 0);
    tablet(m, 0, 60, 32767, 32767, 0);
    run(m, 1000000);
    CHECK(m->count == 7 && in[5].x >= 0 && in[5].x < 1 && in[5].y >= 0 && in[5].y < 1);
    CHECK(in[6].x == 999 && in[6].y == 799);
    machine_free(m);

    // Each point of a display, as QEMU tells of it, is that point and no other.
    static const int32_t widths[] = {1, 640, 1280, 1366, 1920, 2560, 3840, 5120, 7680};
    for (size_t w = 0; w < sizeof widths / sizeof widths[0]; w++) {
        const struct ws_rect displays[2] = {{-300, 70, widths[w], widths[w]}, {9000, 0, 800, 600}};
        struct ws_mouse mouse = {.x = 9100, .y = 20};
        unsigned long wrong = 0;
        for (int32_t at = 0; at < widths[w]; at++) {
            const double place = place_of((uint32_t)(at * INT64_C(32767) / widths[w])) / 65536.0;
            struct ws_input out;
            wrong += !ws_mouse_place(&mouse, place, place, 1, 0, displays, 2, &out) ||
                     floor(mouse.x + 300) != at || floor(mouse.y - 70) != at || out.x != mouse.x;
        }
        CHECK(wrong == 0);
    }

    struct ws_mouse mouse = {.x = 5, .y = 6};
    struct ws_input out;
    CHECK(ws_mouse_place(&mouse, -1e300, 1e300, 1, 0, &screen, 1, &out));
    CHECK(mouse.x == 0 && mouse.y == 799);
    CHECK(!ws_mouse_place(&mouse, NAN, 0, 1, 0, &screen, 1, &out));
    CHECK(!ws_mouse_place(&mouse, 0, INFINITY, 1, 0, &screen, 1, &out));
    CHECK(!ws_mouse_place(&mouse, 0.5, 0.5, 1, 0, &screen, 0, &out));
    CHECK(!ws_mouse_place(&mouse, 0.5, 0.5, 1, 0, &(struct ws_rect){0}, 1, &out));
    CHECK(mouse.x == 0 && mouse.y == 799);
}

static void test_between(void)
{
    struct machine *m = machine_new();
    event_put(m, 0, 60, POINTER, fixed(1), 0, 1);
    m->refuse = 1;
    CHECK(run(m, 1000000) == 1000000 + 10000000);
    CHECK(m->merge.keeps && m->count == 0);
    event_put(m, 1, 30, POINTER, fixed(5), 0, 2);
    m->refuse = 0;
    run(m, 1000000);
    CHECK(m->count == 4);
    double moved = 0;
    unsigned downs = 0;
    for (size_t i = 0; i < 4; i++) {
        moved += m->taken[i].type == WS_INPUT_POINTER ? m->taken[i].delta_x : 0;
        downs += m->taken[i].type == WS_INPUT_BUTTON && m->taken[i].down;
    }
    CHECK(moved == 6 && downs == 2);
    machine_free(m);
}

static void test_repeat(void)
{
    struct machine *m = machine_new();
    const uint64_t ms = 1000000;
    key(m, 0, 24000, A, true); // at 1 ms
    CHECK(run(m, 3 * ms) == 501 * ms && m->count == 1);
    CHECK(run(m, 500 * ms) == 501 * ms && m->count == 1);
    CHECK(run(m, 501 * ms) == 585 * ms && m->count == 2 && m->taken[1].repeat);
    // The key went up before the server had time for the repeat: there is none.
    key(m, 0, 24 * 590000, A, false);
    CHECK(run(m, 600 * ms) == 0 && m->count == 3 && is_key(&m->taken[2], A, false, 0));
    machine_free(m);
}

static void test_gone(void)
{
    struct machine *m = machine_new();
    struct ws_hid_device *device = &m->devices[0].device;
    key(m, 0, 10, LEFT_SHIFT, true);
    key(m, 0, 20, A, true);
    key(m, 1, 15, A, true);
    run(m, 1000000);
    CHECK(m->count == 2);
    key(m, 0, 30, B, true); // still in the queue when it is pulled out
    event_put(m, 0, 40, POINTER, 0, 0, 4);
    device->gone = true;
    m->refuse = 2;
    for (int i = 0; i < 1000 && (m->merge.keeps || !device->released); i++)
        run(m, 1000000);
    const struct ws_input *in = m->taken;
    CHECK(m->count == 7 && is_key(&in[2], B, true, WS_MOD_SHIFT));
    CHECK(in[3].type == WS_INPUT_BUTTON && in[3].down && in[4].type == WS_INPUT_BUTTON);
    CHECK(!in[4].down && is_key(&in[5], B, false, WS_MOD_SHIFT));
    CHECK(in[6].type == WS_INPUT_MODIFIERS && in[6].modifiers == 0);
    ws_hid_merge_remove(&m->merge, device);
    CHECK(m->merge.count == DEVICES - 1);
    m->refuse = 0;
    key(m, 1, 50, A, false); // which the other one held all the time
    run(m, 1000000);
    CHECK(m->count == 8 && is_key(&in[7], A, false, 0));
    machine_free(m);
}

static void test_loss(void)
{
    struct machine *m = machine_new();
    key(m, 0, 1, A, true);
    key(m, 0, 2, B, true);
    event_put(m, 0, 3, POINTER, 0, 0, 1);
    run(m, 1000000);
    CHECK(m->count == 3 && m->asked == 0 && m->merge.losses == 0);
    while (event_put(m, 0, 4, 1, 0, 0, 0))
        ;
    CHECK(!key(m, 0, 5, A, false));
    CHECK(!key(m, 0, 6, LEFT_SHIFT, true));
    run(m, 1000000);
    // The lost release and the lost shift are found; B and the button stay.
    CHECK(m->count == 5 && is_key(&m->taken[3], A, false, 0) && m->merge.losses == 1);
    CHECK(m->taken[4].type == WS_INPUT_MODIFIERS && m->taken[4].modifiers == WS_MOD_SHIFT);
    CHECK(m->asked == 10 && m->merge.mouse.buttons == 1);
    run(m, 1000000);
    CHECK(m->count == 5 && m->asked == 10);

    // A kernel that says nothing: let go of all rather than hold it for ever.
    while (event_put(m, 0, 7, 1, 0, 0, 0))
        ;
    m->devices[0].silent = true;
    run(m, 1000000);
    CHECK(m->count == 7 && ws_keyboard_modifiers(&m->merge.keyboard) == 0);
    machine_free(m);
}

static void test_many(void)
{
    struct machine *m = machine_new();
    struct ws_hid_device more[WS_HID_DEVICES_MAX - DEVICES + 1];
    memset(more, 0, sizeof more);
    for (size_t i = 0; i < WS_HID_DEVICES_MAX - DEVICES; i++)
        CHECK(ws_hid_merge_add(&m->merge, &more[i]));
    CHECK(!ws_hid_merge_add(&m->merge, &more[WS_HID_DEVICES_MAX - DEVICES]));
    machine_free(m);

    // One call ends, whatever the devices do.
    m = machine_new();
    free(m->devices[0].memory);
    uint32_t *memory = m->devices[0].memory = queue_new(200000);
    CHECK(ws_hid_queue_init(&m->devices[0].device.queue, memory, WORDS * 4 + 200000));
    for (uint32_t i = 0; i < WS_HID_EVENTS_MAX + 5; i++)
        CHECK(event_put(m, 0, i, POINTER, fixed(i % 2 == 0 ? 1 : -1), 0, 0));
    CHECK(run(m, 1000000) == 1000000 && m->count <= WS_HID_EVENTS_MAX &&
          m->count + 1 >= WS_HID_EVENTS_MAX); // the last may wait for a look at the others
    CHECK(run(m, 1000000) == 0 && m->count == WS_HID_EVENTS_MAX + 5);
    machine_free(m);
}

// Every key that goes down goes up, and times never go back. Returns the keys that are down.
static size_t story_check(const struct machine *m, bool down[65536])
{
    unsigned long wrong = m->count > TAKEN;
    size_t held = 0;
    uint64_t last = 0;
    memset(down, 0, 65536 * sizeof(bool));
    for (size_t i = 0; i < m->count && i < TAKEN; i++) {
        const struct ws_input *in = &m->taken[i];
        wrong += in->time_ns < last;
        last = in->time_ns;
        if (in->type != WS_INPUT_KEY)
            continue;
        wrong += down[in->key_code] != (in->repeat || !in->down);
        held += in->down && !in->repeat;
        held -= !in->down;
        down[in->key_code] = in->down;
    }
    CHECK(wrong == 0);
    return held;
}

// Two machines that hear the same, one with a server that is short of memory: both tell the same.
// Without room in the queues both end with what the keys do.
static void test_any(bool lossy)
{
    static bool down[65536];
    unsigned long drops = 0;
    unsigned long losses = 0;
    for (int round = 0; round < 60; round++) {
        struct machine *easy = machine_new();
        struct machine *hard = machine_new();
        uint64_t ticks = 0;
        for (int step = 0; step < 1500; step++) {
            const size_t device = dice(DEVICES);
            const uint8_t usage = (uint8_t)(dice(6) == 0 ? LEFT_SHIFT : A + dice(12));
            ticks += dice(50000);
            const uint64_t when = ticks - dice(2) * dice(1000) % (ticks + 1);
            switch (dice(5)) {
            case 0: {
                const uint32_t buttons = dice(8);
                const uint32_t x = fixed((int)dice(9) - 4);
                drops += !event_put(easy, device, when, POINTER, x, 0, buttons);
                event_put(hard, device, when, POINTER, x, 0, buttons);
                break;
            }
            default: {
                const bool now_down = !easy->devices[device].down[usage];
                drops += !key(easy, device, when, usage, now_down);
                key(hard, device, when, usage, now_down);
            }
            }
            if (lossy ? dice(300) != 0 : step % 25 != 0 && dice(12) != 0) // 25 have room
                continue;
            run(easy, ticks * 125 / 3);
            hard->refuse = 1 + dice(4);
            run(hard, ticks * 125 / 3);
            hard->refuse = 3;
            for (int i = 0; i < 100000 && hard->merge.keeps; i++)
                run(hard, ticks * 125 / 3);
        }
        run(easy, ticks * 125 / 3);
        hard->refuse = 0;
        run(hard, ticks * 125 / 3);
        losses += easy->merge.losses;
        const size_t held = story_check(easy, down);
        size_t really = 0;
        unsigned long wrong = 0;
        for (unsigned usage = A; usage < A + 12; usage++) {
            bool any = false;
            for (size_t i = 0; i < DEVICES; i++)
                any |= easy->devices[i].down[usage];
            really += any;
            // After a loss a key may be down that no event says; but none is down that is not.
            wrong += down[ws_key_code((uint8_t)usage)] && !any;
        }
        CHECK(wrong == 0 && (lossy ? held <= really : held == really));
        CHECK(easy->count == hard->count);
        CHECK(memcmp(easy->taken, hard->taken, easy->count * sizeof(struct ws_input)) == 0);
        machine_free(easy);
        machine_free(hard);
    }
    CHECK(lossy ? drops > 1000 && losses > 60 : drops == 0);
}

int merge_check(unsigned long *all)
{
    test_order();
    test_tablet();
    test_between();
    test_repeat();
    test_gone();
    test_loss();
    test_many();
    test_any(false);
    test_any(true);
    *all += checks;
    return (int)failed;
}
