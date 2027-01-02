// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The circular data queue of a program: what it accepts from a driver, what comes out of it, and
// a reader beside a writer.
#include "memory.h"

#include <pthread.h>
#include <stdio.h>

static int failures;
#define CHECK(what)                                                                                \
    do {                                                                                           \
        if (!(what)) {                                                                             \
            fprintf(stderr, "check.c:%d: %s\n", __LINE__, #what);                                  \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static IOCircularDataQueue *open_queue(IOReturn wanted)
{
    IOCircularDataQueue *queue = (void *)1;
    const IOReturn result =
        IOCircularDataQueueCreateWithConnection(kIOCircularDataQueueCreateConsumer, 1, 1, &queue);

    CHECK(result == wanted);
    CHECK((queue != NULL) == (wanted == kIOReturnSuccess));
    CHECK(answer.maps == (wanted == kIOReturnSuccess));
    return queue;
}

static void refuse(const struct queue_layout *layout)
{
    memcpy(answer.description, layout, sizeof(*layout));
    (void)open_queue(kIOReturnBadArgument);
}

static void descriptions(void)
{
    answer_queue(4, 40);
    const struct queue_layout good = answer_layout();
    struct queue_layout bad;

    answer.result = kIOReturnNotReady;
    (void)open_queue(kIOReturnNotReady);
    answer.result = 0;
    answer.size = 0; // success, and no memory
    (void)open_queue(kIOReturnNoMemory);
    answer.size = good.total;
    for (uint32_t size = 0; size <= 64; size++) {
        answer.description_size = size;
        if (size != sizeof(good))
            (void)open_queue(kIOReturnBadArgument);
    }
    answer.description_size = sizeof(good);

#define BAD(field, value)                                                                          \
    bad = good;                                                                                    \
    bad.field = value;                                                                             \
    refuse(&bad)
    BAD(sentinel, 1);
    BAD(total, good.total - 1);
    BAD(total, good.total + 1);
    BAD(entry, 0);
    BAD(entry, 32);
    BAD(entry, good.entry + 8);
    BAD(entry, good.entry + 16);
    BAD(entry, 0xfffffff0);
    BAD(count, 0);
    BAD(count, good.count + 1);
    BAD(count, UINT32_MAX);
    BAD(data, 0);
    BAD(data, good.entry - 32 + 1);
    BAD(data, UINT32_MAX);
    memcpy(answer.description, &good, sizeof(good));
    IOCircularDataQueue *queue = open_queue(kIOReturnSuccess);
    CHECK(IOCircularDataQueueDestroy(&queue) == kIOReturnSuccess && queue == NULL);
    answer_end();
}

typedef IOReturn (*copier)(IOCircularDataQueue *queue, void *data, size_t *size);

static bool gives(copier copy, IOCircularDataQueue *queue, unsigned char byte, size_t size)
{
    unsigned char data[64] = {0};
    size_t room = sizeof(data);

    return copy(queue, data, &room) == kIOReturnSuccess && room == size && data[0] == byte &&
           data[size - 1] == byte;
}

static void entries(void)
{
    answer_queue(4, 40);
    IOCircularDataQueue *queue = open_queue(kIOReturnSuccess);
    unsigned char data[64];
    size_t size = 40;

    CHECK(IOCircularDataQueueCopyLatest(queue, data, &size) == kIOReturnUnderrun);
    size = 40;
    CHECK(IOCircularDataQueueCopyNext(queue, data, &size) == kIOReturnAborted);
    for (int i = 1; i <= 40; i++) { // ten times round
        memset(data, i, sizeof(data));
        CHECK(IOCircularDataQueueEnqueue(queue, data, (size_t)i) == kIOReturnSuccess);
        CHECK(gives(IOCircularDataQueueCopyLatest, queue, (unsigned char)i, (size_t)i));
        CHECK(IOCircularDataQueueIsCurrentDataValid(queue) == kIOReturnSuccess);
    }
    CHECK(IOCircularDataQueueEnqueue(queue, data, 41) == kIOReturnBadArgument);
    CHECK(gives(IOCircularDataQueueCopyPrevious, queue, 39, 39));
    CHECK(gives(IOCircularDataQueueCopyPrevious, queue, 38, 38));
    CHECK(gives(IOCircularDataQueueCopyPrevious, queue, 37, 37));
    size = 40;
    CHECK(IOCircularDataQueueCopyPrevious(queue, data, &size) == kIOReturnOverrun);
    CHECK(gives(IOCircularDataQueueCopyNext, queue, 38, 38));
    size = 37;
    CHECK(IOCircularDataQueueCopyCurrent(queue, data, &size) == kIOReturnOverrun);

    // The last place, with a size that fits an entry only together with its header.
    const struct queue_layout layout = answer_layout();
    CHECK(IOCircularDataQueueSetCursorLatest(queue) == kIOReturnSuccess);
    unsigned char *last = answer.memory + 32 + 3 * layout.entry;
    for (uint32_t wrong = 41; wrong <= layout.entry; wrong++) {
        memcpy(last + 8, &wrong, sizeof(wrong));
        size = sizeof(data);
        CHECK(IOCircularDataQueueCopyCurrent(queue, data, &size) != kIOReturnSuccess);
        size = sizeof(data);
        CHECK(IOCircularDataQueueCopyLatest(queue, data, &size) != kIOReturnSuccess);
    }
    CHECK(IOCircularDataQueueDestroy(&queue) == kIOReturnSuccess);
    answer_end();
}

static void *write_entries(void *queue)
{
    unsigned char data[40];

    for (int i = 0; i < 300000; i++) {
        memset(data, i, sizeof(data));
        if (IOCircularDataQueueEnqueue(queue, data, 40) != kIOReturnSuccess)
            abort();
    }
    return NULL;
}

// A copy that succeeded is of one entry and not of two.
static void beside_a_writer(void)
{
    pthread_t writer;
    int torn = 0, good = 0;

    answer_queue(2, 40);
    IOCircularDataQueue *queue = open_queue(kIOReturnSuccess);
    answer.maps = 0;
    IOCircularDataQueue *other = open_queue(kIOReturnSuccess);
    if (pthread_create(&writer, NULL, write_entries, other) != 0)
        abort();
    for (int i = 0; i < 300000; i++) {
        unsigned char data[40];
        size_t size = sizeof(data);
        if (IOCircularDataQueueCopyLatest(queue, data, &size) != kIOReturnSuccess)
            continue;
        good++;
        for (size_t j = 1; j < size; j++)
            torn += data[j] != data[0];
    }
    pthread_join(writer, NULL);
    CHECK(good > 0 && torn == 0);
    answer.maps = 2;
    CHECK(IOCircularDataQueueDestroy(&queue) == kIOReturnSuccess);
    CHECK(IOCircularDataQueueDestroy(&other) == kIOReturnSuccess);
    answer_end();
}

int main(void)
{
    descriptions();
    entries();
    beside_a_writer();
    if (failures != 0)
        return 1;
    puts("circular queue: all right");
    return 0;
}
