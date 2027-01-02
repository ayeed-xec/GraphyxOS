// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A driver's answer to the mapping call. The memory is exactly as long as it says, so that the
// sanitizer sees a read behind it.
#pragma once

#include <IOKit/IOCircularDataQueue.h>

struct queue_answer {
    kern_return_t result;
    unsigned char description[64];
    uint32_t description_size;
    uint32_t size; // of the memory, 0 for none
    int maps;      // mappings that there are
    unsigned char *memory;
};
extern struct queue_answer answer;

struct queue_layout { // IOCircularDataQueueDescription
    uint64_t sentinel;
    uint32_t total, entry, entries, count, data, padding;
};

// What the kernel makes for <count> entries of <data> bytes, empty.
void answer_queue(uint32_t count, uint32_t data);
struct queue_layout answer_layout(void);
void answer_end(void);
