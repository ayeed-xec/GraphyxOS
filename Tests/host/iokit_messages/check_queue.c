// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The shared data queue: what goes in comes out, in order, whatever the sizes; and the other
// side may write anything at any time without a reader leaving the queue.
#include "IODataQueueClientPrivate.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(what)                                                                                \
    do {                                                                                           \
        if (!(what)) {                                                                             \
            fprintf(stderr, "check_queue.c:%d: %s\n", __LINE__, #what);                            \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

// A queue of <size> bytes in memory of its own size, with the appendix behind it.
static IODataQueueMemory *queue(uint32_t size)
{
    IODataQueueMemory *q =
        calloc(1, DATA_QUEUE_MEMORY_HEADER_SIZE + size + sizeof(IODataQueueAppendix));
    if (!q)
        abort();
    q->queueSize = size;
    return q;
}

static uint32_t seed = 1;
static uint32_t any(void)
{
    seed = seed * 1664525 + 1013904223;
    return seed >> 8;
}

static void in_and_out(uint32_t size)
{
    IODataQueueMemory *q = queue(size);
    enum { MOST = 64 };
    uint32_t sizes[MOST], first = 0, held = 0;
    unsigned char next_in = 0, next_out = 0;
    for (int step = 0; step < 20000; step++) {
        unsigned char data[300];
        if (any() % 2 && held < MOST) {
            uint32_t n = any() % (size / 2 < sizeof(data) ? size / 2 : sizeof(data));
            for (uint32_t i = 0; i < n; i++)
                data[i] = (unsigned char)(next_in + i);
            IOReturn r = IODataQueueEnqueue(q, data, n);
            if (r == kIOReturnSuccess) {
                sizes[(first + held++) % MOST] = n;
                next_in = (unsigned char)(next_in + n);
            }
            else {
                // Also in an empty queue, if its offset leaves too little on both sides.
                CHECK(r == kIOReturnOverrun);
            }
        }
        else {
            CHECK(IODataQueueDataAvailable(q) == (held > 0));
            IODataQueueEntry *entry = IODataQueuePeek(q);
            CHECK((entry != NULL) == (held > 0));
            uint32_t got = sizeof(data);
            if (held && entry && sizes[first]) {
                CHECK(entry->size == sizes[first] && entry->data[0] == next_out);
                got = sizes[first] - 1; // one short: nothing is taken
                CHECK(IODataQueueDequeue(q, data, &got) == kIOReturnNoSpace);
                got = sizeof(data);
            }
            IOReturn r = IODataQueueDequeue(q, data, &got);
            if (!held) {
                CHECK(r == kIOReturnUnderrun);
                continue;
            }
            CHECK(r == kIOReturnSuccess && got == sizes[first]);
            for (uint32_t i = 0; i < got; i++)
                CHECK(data[i] == (unsigned char)(next_out + i));
            next_out = (unsigned char)(next_out + got);
            first = (first + 1) % MOST;
            held--;
        }
    }
    free(q);
}

static atomic_bool stop;
static void *scribble(void *at)
{
    IODataQueueMemory *q = at;
    static const uint32_t values[] = {0,  4,  8,  12,   16,         40,         44,
                                      60, 64, 65, 1000, 0x7fffffff, 0xfffffffb, 0xffffffff};
    for (uint32_t n = 1; !atomic_load(&stop); n = n * 1664525 + 1013904223) {
        uint32_t value = values[(n >> 8) % 14];
        switch (n >> 30) {
        case 0:
            atomic_store_explicit((_Atomic uint32_t *)&q->head, value, memory_order_relaxed);
            break;
        case 1:
            atomic_store_explicit((_Atomic uint32_t *)&q->tail, value, memory_order_relaxed);
            break;
        default:
            atomic_store_explicit((_Atomic uint32_t *)((char *)q->queue + (n >> 20) % 16 * 4),
                                  value, memory_order_relaxed);
            break;
        }
    }
    return NULL;
}

int main(void)
{
    static const uint32_t sizes[] = {32, 60, 64, 128, 512, 4096};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(*sizes); i++)
        in_and_out(sizes[i]);

    // Something in an empty queue sends one message with no body to the port.
    IODataQueueMemory *q = queue(64);
    CHECK(IODataQueueEnqueue(q, "abcd", 4) == kIOReturnSuccess && sends == 0);
    CHECK(IODataQueueDequeue(q, NULL, NULL) == kIOReturnSuccess);
    mach_port_t port = IODataQueueAllocateNotificationPort();
    CHECK(port != MACH_PORT_NULL);
    CHECK(IODataQueueSetNotificationPort(q, port) == kIOReturnSuccess);
    IODataQueueAppendix *appendix = (IODataQueueAppendix *)((char *)q->queue + 64);
    appendix->msgh.msgh_size = 4096; // the other side writes here too
    appendix->msgh.msgh_bits |= MACH_MSGH_BITS_COMPLEX;
    CHECK(IODataQueueEnqueue(q, "abcd", 4) == kIOReturnSuccess && sends == 1);
    CHECK(last_sent.msgh_remote_port == port && last_sent_size == sizeof(mach_msg_header_t) &&
          last_sent.msgh_size == last_sent_size);
    CHECK(last_sent.msgh_bits == MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0));
    CHECK(IODataQueueEnqueue(q, "abcd", 4) == kIOReturnSuccess && sends == 1);
    CHECK(IODataQueueDequeue(NULL, NULL, NULL) == kIOReturnBadArgument);
    CHECK(IODataQueueDequeue(q, &port, NULL) == kIOReturnBadArgument);
    free(q);

    // A writer that changes offsets and sizes while they are read.
    q = queue(64);
    pthread_t other;
    if (pthread_create(&other, NULL, scribble, q))
        abort();
    for (int i = 0; i < 300000; i++) {
        unsigned char *data = malloc(48);
        uint32_t room = 48;
        if (!data)
            abort();
        if (_IODataQueueDequeue(q, 64, data, &room) == kIOReturnSuccess)
            CHECK(room <= 48);
        free(data);
        size_t size = 0;
        IODataQueueEntry *entry = _IODataQueuePeek(q, 64, &size);
        if (entry)
            CHECK((char *)entry->data + size <= (char *)q->queue + 64);
    }
    atomic_store(&stop, true);
    pthread_join(other, NULL);
    free(q);

    if (failures)
        return 1;
    puts("queue: all right");
    return 0;
}
