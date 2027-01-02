// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_hid_events.h"

#include <string.h>

// ---- the queue ----

#define QUEUE_SIZE 0u // places of the three numbers
#define QUEUE_HEAD 4u
#define QUEUE_TAIL 8u
#define QUEUE_BYTES 12u
#define ENTRY_HEADER 4u // an entry's length, before it

static uint32_t *number_at(const struct ws_hid_queue *queue, size_t place)
{
    return (uint32_t *)(void *)(queue->memory + place);
}

static uint32_t entry_length(const struct ws_hid_queue *queue, uint32_t at)
{
    uint32_t length;
    memcpy(&length, queue->memory + QUEUE_BYTES + at, sizeof length);
    return length;
}

bool ws_hid_queue_init(struct ws_hid_queue *queue, void *memory, size_t mapped)
{
    if (memory == NULL || (uintptr_t)memory % sizeof(uint32_t) != 0 || mapped < QUEUE_BYTES)
        return false;
    *queue = (struct ws_hid_queue){.memory = memory};
    queue->size = *number_at(queue, QUEUE_SIZE);
    return queue->size >= ENTRY_HEADER && queue->size <= mapped - QUEUE_BYTES;
}

// Where the entry at `head` is, for one that had no room at the end is at the start. false: it is
// not all between head and tail.
static bool entry_find(const struct ws_hid_queue *queue, uint32_t head, uint32_t tail, uint32_t *at,
                       uint32_t *length)
{
    const uint32_t end = tail > head ? tail : queue->size;
    if (end - head >= ENTRY_HEADER) {
        *at = head;
        *length = entry_length(queue, head);
        if (*length <= end - head - ENTRY_HEADER)
            return true;
    }
    if (tail > head || tail < ENTRY_HEADER)
        return false;
    *at = 0;
    *length = entry_length(queue, 0);
    return *length <= tail - ENTRY_HEADER;
}

bool ws_hid_queue_take(struct ws_hid_queue *queue, void *out, size_t room, size_t *length)
{
    uint32_t *const head_place = number_at(queue, QUEUE_HEAD);
    const uint32_t *const tail_place = number_at(queue, QUEUE_TAIL);
    const uint32_t head = __atomic_load_n(head_place, __ATOMIC_RELAXED);
    uint32_t tail = __atomic_load_n(tail_place, __ATOMIC_ACQUIRE);
    if (tail == head) {
        // The kernel writes the tail and then looks whether the head was there, to send a message.
        // So the head that the last call wrote must be seen before this tail is read.
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        tail = __atomic_load_n(tail_place, __ATOMIC_ACQUIRE);
        if (tail == head)
            return false;
    }
    uint32_t at = 0;
    uint32_t bytes = 0;
    if (head > queue->size || tail > queue->size || !entry_find(queue, head, tail, &at, &bytes)) {
        queue->crowded = true;
        *length = 0; // as an entry that is no event: there may be more behind it
        __atomic_store_n(head_place, tail, __ATOMIC_RELEASE);
        return true;
    }
    const uint32_t used = tail > head ? tail - head : queue->size - head + tail;
    queue->crowded |= used > queue->size / 2;
    *length = bytes;
    if (room > bytes)
        room = bytes;
    memcpy(out, queue->memory + QUEUE_BYTES + at + ENTRY_HEADER, room);
    __atomic_store_n(head_place, at + ENTRY_HEADER + bytes, __ATOMIC_RELEASE);
    return true;
}

// ---- an event ----

// Places in an entry: what is said of all of it, then the first event. The others are parts of
// that.
#define AT_TIME 0u
#define AT_EVENT 28u
#define AT_SIZE AT_EVENT
#define AT_TYPE 32u
#define AT_OPTIONS 36u
#define AT_BODY 44u
#define AT_USAGE_PAGE 44u
#define AT_USAGE 46u
#define AT_DOWN 48u
#define AT_X 44u
#define AT_Y 48u
#define AT_BUTTONS 56u

#define TYPE_KEYBOARD 3u
#define TYPE_SCROLL 6u
#define TYPE_POINTER 17u
#define OPTION_ABSOLUTE 1u

static uint32_t u32_at(const uint8_t *bytes, size_t place)
{
    uint32_t value;
    memcpy(&value, bytes + place, sizeof value);
    return value;
}

static uint16_t u16_at(const uint8_t *bytes, size_t place)
{
    uint16_t value;
    memcpy(&value, bytes + place, sizeof value);
    return value;
}

// 16 bits before the point and 16 after it. The lowest number of all is the kernel's "not a
// number".
static bool fixed_at(const uint8_t *bytes, size_t place, double *out)
{
    const int32_t value = (int32_t)u32_at(bytes, place);
    *out = value / 65536.0;
    return value != INT32_MIN;
}

bool ws_hid_event_read(const void *bytes, size_t length, struct ws_hid_event *out)
{
    const uint8_t *b = bytes;
    if (length < AT_BODY || u32_at(b, AT_SIZE) < AT_BODY - AT_EVENT)
        return false;
    *out = (struct ws_hid_event){.type = WS_HID_EVENT_OTHER};
    memcpy(&out->time, b + AT_TIME, sizeof out->time);
    size_t need = AT_BODY;
    switch (u32_at(b, AT_TYPE)) {
    case TYPE_KEYBOARD:
        out->type = WS_HID_EVENT_KEY;
        need = AT_DOWN + 4;
        break;
    case TYPE_POINTER:
        out->type = WS_HID_EVENT_POINTER;
        need = AT_BUTTONS + 4;
        break;
    case TYPE_SCROLL:
        out->type = WS_HID_EVENT_SCROLL;
        need = AT_Y + 4;
        break;
    default:
        return true;
    }
    if (length < need || u32_at(b, AT_SIZE) < need - AT_EVENT)
        return false;
    if (out->type == WS_HID_EVENT_KEY) {
        out->usage_page = u16_at(b, AT_USAGE_PAGE);
        out->usage = u16_at(b, AT_USAGE);
        out->down = u32_at(b, AT_DOWN) != 0;
        return true;
    }
    if (out->type == WS_HID_EVENT_POINTER) {
        out->absolute = (u32_at(b, AT_OPTIONS) & OPTION_ABSOLUTE) != 0;
        out->buttons = u32_at(b, AT_BUTTONS);
    }
    return fixed_at(b, AT_X, &out->x) && fixed_at(b, AT_Y, &out->y);
}
