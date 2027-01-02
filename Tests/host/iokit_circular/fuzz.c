// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A queue whose description and memory the input may change, before it is opened and between the
// calls. What a call gives back is inside the memory.
#include "memory.h"

int LLVMFuzzerTestOneInput(const uint8_t *from, size_t size);

static const uint8_t *in;
static size_t left;
static uint32_t take(size_t bytes)
{
    uint32_t value = 0;

    for (; bytes != 0 && left != 0; bytes--, left--)
        value = value << 8 | *in++;
    return value;
}

static void change(unsigned char *bytes, uint32_t size)
{
    const uint32_t where = take(2) % size;

    for (uint32_t i = take(1) % 17; i != 0 && left != 0; i--)
        bytes[(where + i) % size] = (unsigned char)take(1);
}

int LLVMFuzzerTestOneInput(const uint8_t *from, size_t size)
{
    IOCircularDataQueue *queue = NULL;
    unsigned char data[256];
    void *there = NULL;

    in = from;
    left = size;
    answer_queue(1 + take(1) % 8, 1 + take(1) % 100);
    for (uint32_t i = take(1) % 4; i != 0; i--)
        change(answer.description, answer.description_size);
    if (take(1) % 8 == 0)
        answer.description_size = take(1) % sizeof(answer.description);
    if (IOCircularDataQueueCreateWithConnection(kIOCircularDataQueueCreateConsumer, 1, 1, &queue) !=
        kIOReturnSuccess) {
        if (queue != NULL)
            abort();
        answer_end();
        return 0;
    }
    for (int step = 0; step < 64 && left != 0; step++) {
        const uint32_t what = take(1);
        size_t room = take(1);
        IOReturn result = kIOReturnError;
        bool copied = true;

        memset(data, (int)what, sizeof(data));
        switch (what % 13) {
        case 0:
            result = IOCircularDataQueueCopyLatest(queue, data, &room);
            break;
        case 1:
            result = IOCircularDataQueueCopyNext(queue, data, &room);
            break;
        case 2:
            result = IOCircularDataQueueCopyPrevious(queue, data, &room);
            break;
        case 3:
            result = IOCircularDataQueueCopyCurrent(queue, data, &room);
            break;
        case 4:
            result = IOCircularDataQueueGetLatest(queue, &there, &room);
            copied = false;
            break;
        case 5:
            result = IOCircularDataQueueGetNext(queue, &there, &room);
            copied = false;
            break;
        case 6:
            result = IOCircularDataQueueGetPrevious(queue, &there, &room);
            copied = false;
            break;
        case 7:
            result = IOCircularDataQueueGetCurrent(queue, &there, &room);
            copied = false;
            break;
        case 8:
            (void)IOCircularDataQueueIsCurrentDataValid(queue);
            break;
        case 9:
            (void)IOCircularDataQueueSetCursorLatest(queue);
            break;
        case 10:
            (void)IOCircularDataQueueEnqueue(queue, data, room);
            break;
        default:
            change(answer.memory, answer.size);
            break;
        }
        if (result != kIOReturnSuccess)
            continue;
        if (room > sizeof(data))
            abort();
        if (!copied && ((unsigned char *)there < answer.memory ||
                        (unsigned char *)there + room > answer.memory + answer.size))
            abort();
    }
    (void)IOCircularDataQueueDestroy(&queue);
    answer_end();
    return 0;
}
