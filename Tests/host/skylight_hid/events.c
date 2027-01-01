// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// ws_hid_events.c against a model of the kernel's half of the queue, as IOHIDEventServiceQueue
// describes it, and against any bytes at all.

#include "ws_hid_events.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int events_check(unsigned long *all); // how many failed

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
    static uint64_t state = UINT64_C(0x9E3779B97F4A7C15);
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)(state >> 32) % sides;
}

// ---- the kernel's half ----

enum { SIZE, HEAD, TAIL, WORDS };

static uint8_t *bytes_of(uint32_t *memory)
{
    return (uint8_t *)(memory + WORDS);
}

static uint32_t *queue_new(uint32_t size) // malloc, so that a sanitizer sees what is past it
{
    uint32_t *memory = calloc(1, WORDS * 4 + size);
    if (memory == NULL)
        abort();
    memory[SIZE] = size;
    return memory;
}

static bool put(uint32_t *memory, const void *entry, uint32_t length)
{
    const uint32_t size = memory[SIZE];
    const uint32_t head = memory[HEAD];
    const uint32_t tail = memory[TAIL];
    const uint32_t whole = length + 4;
    uint32_t at = tail;
    if (tail >= head && size - tail < whole) {
        if (head <= whole)
            return false;
        if (size - tail >= 4)
            memcpy(bytes_of(memory) + tail, &length, 4);
        at = 0;
    }
    else if (tail < head && head - tail <= whole) {
        return false;
    }
    memcpy(bytes_of(memory) + at, &length, 4);
    memcpy(bytes_of(memory) + at + 4, entry, length);
    memory[TAIL] = at + whole;
    return true;
}

// ---- the tests ----

// All come, whole and in order; and a loss is never without a sign of it.
static void test_order(uint32_t size, uint32_t longest)
{
    uint32_t *memory = queue_new(size);
    struct ws_hid_queue queue;
    uint8_t entry[256];
    size_t length = 0;
    CHECK(ws_hid_queue_init(&queue, memory, WORDS * 4 + size) && !queue.crowded);
    CHECK(!ws_hid_queue_take(&queue, entry, sizeof entry, &length));

    uint32_t lengths[4096]; // of what is in the queue, by number
    uint32_t first = 0;
    uint32_t next = 0;
    unsigned long wrong = 0;
    unsigned long unseen = 0;
    unsigned long losses = 0;
    bool lost = false;
    for (int step = 0; step < 200000; step++) {
        const bool filling = step / 500 % 2 == 0;
        if (dice(8) < (filling ? 5u : 3u)) {
            const uint32_t bytes = 4 * (1 + dice(longest / 4));
            memset(entry, (uint8_t)next, sizeof entry);
            if (put(memory, entry, bytes)) {
                lengths[next++ % 4096] = bytes;
            }
            else {
                lost = true;
                losses++;
            }
            continue;
        }
        uint8_t out[256];
        memset(out, 0xEE, sizeof out);
        if (!ws_hid_queue_take(&queue, out, sizeof out, &length)) {
            wrong += first != next;
            unseen += lost;
            continue;
        }
        unseen += lost && !queue.crowded;
        lost = false;
        queue.crowded = false;
        const uint32_t bytes = lengths[first % 4096];
        wrong += first == next || length != bytes;
        for (uint32_t i = 0; i < sizeof out; i++)
            wrong += out[i] != (i < bytes ? (uint8_t)first : 0xEE);
        first++;
    }
    CHECK(wrong == 0);
    CHECK(unseen == 0);
    CHECK(losses > 100);
    free(memory);
}

static void test_small(void)
{
    uint32_t *memory = queue_new(64);
    struct ws_hid_queue queue;
    uint8_t out[8];
    size_t length = 0;
    CHECK(!ws_hid_queue_init(&queue, NULL, 100));
    CHECK(!ws_hid_queue_init(&queue, memory, 11));
    CHECK(!ws_hid_queue_init(&queue, memory, WORDS * 4 + 63));
    CHECK(!ws_hid_queue_init(&queue, (uint8_t *)memory + 1, WORDS * 4 + 63));
    memory[SIZE] = 0;
    CHECK(!ws_hid_queue_init(&queue, memory, WORDS * 4 + 64));
    memory[SIZE] = 64;
    CHECK(ws_hid_queue_init(&queue, memory, WORDS * 4 + 64));
    memory[SIZE] = UINT32_MAX; // not asked again

    // Longer than there is room for: what fits is copied, and the next one is right.
    static const uint8_t twelve[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    memory[SIZE] = 64;
    CHECK(put(memory, twelve, 12) && put(memory, twelve, 4));
    memory[SIZE] = UINT32_MAX;
    memset(out, 0, sizeof out);
    CHECK(ws_hid_queue_take(&queue, out, 5, &length) && length == 12);
    CHECK(memcmp(out, twelve, 5) == 0 && out[5] == 0);
    CHECK(ws_hid_queue_take(&queue, out, sizeof out, &length) && length == 4);
    CHECK(!ws_hid_queue_take(&queue, out, sizeof out, &length) && !queue.crowded);

    // An entry that goes past the tail empties the queue, and is a sign of a loss.
    memory[HEAD] = 0;
    memory[TAIL] = 20;
    bytes_of(memory)[0] = 17;
    CHECK(ws_hid_queue_take(&queue, out, sizeof out, &length) && length == 0 && queue.crowded);
    CHECK(memory[HEAD] == 20 && !ws_hid_queue_take(&queue, out, sizeof out, &length));
    free(memory);
}

// Any bytes: it ends, and stays in the queue's memory.
static void test_any_queue(void)
{
    unsigned long endless = 0;
    for (int round = 0; round < 100000; round++) {
        const uint32_t size = 4 + dice(80);
        uint32_t *memory = queue_new(size);
        for (uint32_t i = 0; i < size; i++)
            bytes_of(memory)[i] = (uint8_t)(dice(4) == 0 ? dice(256) : dice(3) * 4);
        memory[HEAD] = dice(20) == 0 ? dice(UINT32_MAX) : dice(size + 2);
        memory[TAIL] = dice(20) == 0 ? dice(UINT32_MAX) : dice(size + 2);
        struct ws_hid_queue queue;
        uint8_t out[16];
        size_t length;
        uint32_t taken = 0;
        if (ws_hid_queue_init(&queue, memory, WORDS * 4 + size)) {
            while (taken <= size && ws_hid_queue_take(&queue, out, sizeof out, &length))
                taken++;
        }
        endless += taken > size;
        free(memory);
    }
    CHECK(endless == 0);
}

struct bytes {
    uint8_t at[64];
};

static void set32(struct bytes *b, size_t place, uint32_t value)
{
    memcpy(b->at + place, &value, 4);
}

// The places are those of Tests/images/input, which reads the kernel's own.
static struct bytes event_new(uint32_t type, uint32_t size)
{
    struct bytes b = {{0}};
    const uint64_t time = UINT64_C(0x1122334455667788);
    memcpy(b.at, &time, 8);
    set32(&b, 24, 1);
    set32(&b, 28, size);
    set32(&b, 32, type);
    return b;
}

static void test_events(void)
{
    struct ws_hid_event event;
    struct bytes key = event_new(3, 32);
    set32(&key, 44, 0x00E10007);
    set32(&key, 48, 1);
    CHECK(ws_hid_event_read(key.at, 60, &event));
    CHECK(event.type == WS_HID_EVENT_KEY && event.time == UINT64_C(0x1122334455667788));
    CHECK(event.usage_page == 7 && event.usage == 0xE1 && event.down);
    set32(&key, 48, 0);
    CHECK(ws_hid_event_read(key.at, 52, &event) && !event.down);

    struct bytes pointer = event_new(17, 32);
    set32(&pointer, 44, 0xFFFE8000u); // -1.5
    set32(&pointer, 48, 0x7FFFFFFFu);
    set32(&pointer, 56, 0x80000001u);
    CHECK(ws_hid_event_read(pointer.at, 60, &event) && event.type == WS_HID_EVENT_POINTER);
    CHECK(event.x == -1.5 && event.y > 32767.99 && event.y < 32768.0);
    CHECK(event.buttons == 0x80000001u && !event.absolute);
    set32(&pointer, 36, 1);
    CHECK(ws_hid_event_read(pointer.at, 60, &event) && event.absolute);
    set32(&pointer, 48, 0x80000000u); // not a number
    CHECK(!ws_hid_event_read(pointer.at, 60, &event));

    struct bytes scroll = event_new(6, 28);
    set32(&scroll, 48, 0xFFFF0000u);
    CHECK(ws_hid_event_read(scroll.at, 56, &event) && event.type == WS_HID_EVENT_SCROLL);
    CHECK(event.x == 0 && event.y == -1.0);

    struct bytes other = event_new(1, 16);
    CHECK(ws_hid_event_read(other.at, 44, &event) && event.type == WS_HID_EVENT_OTHER);

    // Cut at every place, and with every size that it can give itself.
    const struct {
        const struct bytes *bytes;
        size_t need;
    } all[] = {{&key, 52}, {&scroll, 52}, {&other, 44}};
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) {
        for (size_t length = 0; length <= 60; length++) {
            uint8_t *exact = malloc(length == 0 ? 1 : length);
            if (exact == NULL)
                abort();
            memcpy(exact, all[i].bytes, length);
            CHECK(ws_hid_event_read(exact, length, &event) == (length >= all[i].need));
            free(exact);
        }
        for (uint32_t size = 0; size <= 40; size++) {
            struct bytes b = *all[i].bytes;
            set32(&b, 28, size);
            CHECK(ws_hid_event_read(b.at, 60, &event) == (size + 28 >= all[i].need));
        }
    }
}

int events_check(unsigned long *all)
{
    test_order(1024, 96);
    test_order(1030, 96); // a size that no entry fills to the end
    test_order(16384, 240);
    test_small();
    test_any_queue();
    test_events();
    *all += checks;
    return (int)failed;
}
