// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The kernel's half of an event queue, as IOHIDEventServiceQueue::enqueueEvent does it.

#ifndef KERNEL_QUEUE_H
#define KERNEL_QUEUE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { SIZE, HEAD, TAIL, WORDS };

static inline uint8_t *bytes_of(uint32_t *memory)
{
    return (uint8_t *)(memory + WORDS);
}

static inline uint32_t *queue_new(uint32_t size) // malloc, so that a sanitizer sees what is past it
{
    uint32_t *memory = calloc(1, WORDS * 4 + size);
    if (memory == NULL)
        abort();
    memory[SIZE] = size;
    return memory;
}

// false: there is no room, and the kernel drops it.
static inline bool put(uint32_t *memory, const void *entry, uint32_t length)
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

#endif
