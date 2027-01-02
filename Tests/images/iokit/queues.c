// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The queues that a driver and a program share.

#include "test.h"

#include <IOKit/IOCircularDataQueue.h>
#include <IOKit/IODataQueueClient.h>
#include <IOKit/IODataQueueShared.h>
#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <string.h>

static uint64_t fill(io_connect_t connection, uint64_t first, uint64_t count, uint64_t size)
{
    const uint64_t in[] = {first, count, size};
    uint64_t done = 0;
    uint32_t one = 1;

    CHECK_IS(IOConnectCallScalarMethod(connection, kTestQueueFill, in, 3, &done, &one),
             KERN_SUCCESS);
    return done;
}

static bool take(IODataQueueMemory *queue, uint8_t byte, uint32_t size)
{
    uint8_t entry[kTestQueueEntrySize];
    uint32_t given = sizeof(entry);

    memset(entry, ~byte, sizeof(entry));
    return IODataQueueDequeue(queue, entry, &given) == kIOReturnSuccess && given == size &&
           entry[0] == byte && entry[size - 1] == byte;
}

static void data_queue(io_connect_t connection)
{
    mach_port_t port = IODataQueueAllocateNotificationPort();
    mach_vm_address_t address = 0;
    mach_vm_size_t size = 0;
    IODataQueueMemory *queue;
    uint8_t entry[kTestQueueEntrySize];
    uint32_t given = sizeof(entry);
    uint64_t room;
    bool good = true;

    CHECK(port != MACH_PORT_NULL);
    CHECK_IS(IOConnectSetNotificationPort(connection, 99, port, 0), kIOReturnUnsupported);
    CHECK_IS(IOConnectSetNotificationPort(connection, kTestMemoryQueue, port, 0), KERN_SUCCESS);
    CHECK_IS(IOConnectMapMemory64(connection, kTestMemoryQueue, mach_task_self(), &address, &size,
                                  kIOMapAnywhere),
             KERN_SUCCESS);
    if (address == 0)
        return;
    queue = (IODataQueueMemory *)address;
    CHECK(!IODataQueueDataAvailable(queue));
    CHECK(IODataQueuePeek(queue) == NULL);
    CHECK_IS(IODataQueueDequeue(queue, entry, &given), kIOReturnUnderrun);

    CHECK_IS(fill(connection, 1, 3, 10), 3);
    CHECK_IS(IODataQueueWaitForAvailableData(queue, port), kIOReturnSuccess);
    CHECK(IODataQueueDataAvailable(queue));
    CHECK(IODataQueuePeek(queue) != NULL && IODataQueuePeek(queue)->size == 10 &&
          IODataQueuePeek(queue)->data[0] == 1);
    given = 9; // too small: the entry stays
    CHECK_IS(IODataQueueDequeue(queue, entry, &given), kIOReturnNoSpace);
    CHECK(take(queue, 1, 10) && take(queue, 2, 10) && take(queue, 3, 10));
    CHECK(!IODataQueueDataAvailable(queue));

    // Full, and round its end many times with entries of different sizes.
    room = fill(connection, 0, 1000, kTestQueueEntrySize);
    CHECK(room >= kTestQueueEntries - 1 && room <= kTestQueueEntries);
    for (uint64_t i = 0; i < room; i++)
        good = good && take(queue, (uint8_t)i, kTestQueueEntrySize);
    CHECK(good && !IODataQueueDataAvailable(queue));
    for (uint32_t round = 0; round < 500 && good; round++) {
        const uint32_t length = 1 + round % kTestQueueEntrySize;
        good = fill(connection, round, 5, length) == 5;
        for (uint32_t i = 0; i < 5 && good; i++)
            good = take(queue, (uint8_t)(round + i), length);
    }
    CHECK(good);

    // Waiting before there is anything.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 200 * NSEC_PER_MSEC),
                   dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
                     (void)fill(connection, 77, 1, 4);
                   });
    while (!IODataQueueDataAvailable(queue)) // messages of the rounds above come first
        CHECK_IS(IODataQueueWaitForAvailableData(queue, port), kIOReturnSuccess);
    CHECK(take(queue, 77, 4));

    // A head or an entry that cannot be: an answer, and no read outside the queue.
    CHECK_IS(fill(connection, 5, 1, 8), 1);
    const uint32_t head = queue->head, tail = queue->tail;
    queue->head = 0xfffffff0;
    given = sizeof(entry);
    CHECK(IODataQueuePeek(queue) == NULL);
    CHECK(IODataQueueDequeue(queue, entry, &given) != kIOReturnSuccess);
    queue->head = head;
    queue->tail = tail;
    CHECK_IS(IOConnectUnmapMemory64(connection, kTestMemoryQueue, mach_task_self(), address),
             KERN_SUCCESS);
    CHECK_IS(mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1), KERN_SUCCESS);
}

#if defined(__arm64__)
static IOReturn put(io_connect_t connection, uint8_t byte, size_t size)
{
    uint8_t entry[kTestCircularEntry + 1];

    memset(entry, byte, sizeof(entry));
    return IOConnectCallStructMethod(connection, kTestCircularEnqueue, entry, size, NULL, NULL);
}

typedef IOReturn (*copier)(IOCircularDataQueue *queue, void *data, size_t *size);

static bool copies(copier copy, IOCircularDataQueue *queue, uint8_t byte, size_t size)
{
    uint8_t entry[kTestCircularEntry];
    size_t given = sizeof(entry);

    memset(entry, ~byte, sizeof(entry));
    return copy(queue, entry, &given) == kIOReturnSuccess && given == size && entry[0] == byte &&
           entry[size - 1] == byte;
}

static IOReturn refuses(copier copy, IOCircularDataQueue *queue, size_t room)
{
    uint8_t entry[kTestCircularEntry];

    return copy(queue, entry, &room);
}

static void circular_queue(io_connect_t connection)
{
    IOCircularDataQueue *queue = NULL, *writer = NULL;
    uint8_t *data = NULL;
    size_t size = 0;

    CHECK(IOCircularDataQueueCreateWithConnection(kIOCircularDataQueueCreateConsumer, connection,
                                                  99, &queue) != kIOReturnSuccess);
    CHECK(queue == NULL);
    // Memory of the driver that is no such queue.
    CHECK(IOCircularDataQueueCreateWithConnection(kIOCircularDataQueueCreateConsumer, connection,
                                                  kTestMemoryShared, &queue) != kIOReturnSuccess);
    CHECK(queue == NULL);
    CHECK_IS(IOCircularDataQueueCreateWithConnection(kIOCircularDataQueueCreateConsumer, connection,
                                                     kTestMemoryCircular, &queue),
             kIOReturnSuccess);
    if (queue == NULL)
        return;
    CHECK_IS(refuses(IOCircularDataQueueCopyLatest, queue, 40), kIOReturnUnderrun);
    CHECK_IS(refuses(IOCircularDataQueueCopyNext, queue, 40), kIOReturnAborted);
    CHECK_IS(IOCircularDataQueueSetCursorLatest(queue), kIOReturnUnderrun);

    CHECK_IS(put(connection, 1, 1), KERN_SUCCESS);
    CHECK_IS(put(connection, 2, 17), KERN_SUCCESS);
    CHECK_IS(put(connection, 3, kTestCircularEntry), KERN_SUCCESS);
    CHECK_IS(put(connection, 4, kTestCircularEntry + 1), kIOReturnBadArgument);
    CHECK_IS(IOCircularDataQueueSetCursorLatest(queue), kIOReturnSuccess);
    CHECK(copies(IOCircularDataQueueCopyCurrent, queue, 3, kTestCircularEntry));
    CHECK_IS(refuses(IOCircularDataQueueCopyCurrent, queue, 39), kIOReturnOverrun);
    CHECK(copies(IOCircularDataQueueCopyPrevious, queue, 2, 17));
    CHECK(copies(IOCircularDataQueueCopyPrevious, queue, 1, 1));
    CHECK_IS(refuses(IOCircularDataQueueCopyPrevious, queue, 40), kIOReturnOverrun);
    CHECK(copies(IOCircularDataQueueCopyNext, queue, 2, 17));
    CHECK_IS(IOCircularDataQueueGetNext(queue, (void **)&data, &size), kIOReturnSuccess);
    CHECK(size == kTestCircularEntry && data != NULL && data[0] == 3 && data[39] == 3);
    CHECK_IS(IOCircularDataQueueIsCurrentDataValid(queue), kIOReturnSuccess);
    CHECK_IS(refuses(IOCircularDataQueueCopyNext, queue, 40), kIOReturnUnderrun);

    // The writer comes round and takes the place of what was read.
    for (uint8_t i = 0; i < kTestCircularEntries; i++)
        CHECK_IS(put(connection, 10 + i, 8), KERN_SUCCESS);
    CHECK_IS(IOCircularDataQueueIsCurrentDataValid(queue), kIOReturnOverrun);
    CHECK(copies(IOCircularDataQueueCopyNext, queue, 10, 8)); // the oldest is still there
    CHECK_IS(put(connection, 30, 8), KERN_SUCCESS);
    CHECK_IS(put(connection, 31, 8), KERN_SUCCESS);
    CHECK_IS(put(connection, 32, 8), KERN_SUCCESS);
    CHECK_IS(refuses(IOCircularDataQueueCopyNext, queue, 40), kIOReturnOverrun);
    CHECK(copies(IOCircularDataQueueCopyLatest, queue, 32, 8));

    // This program may write as well: it has the entitlement.
    CHECK_IS(IOCircularDataQueueCreateWithConnection(kIOCircularDataQueueCreateProducer, connection,
                                                     kTestMemoryCircularWritable, &writer),
             kIOReturnSuccess);
    if (writer != NULL) {
        CHECK_IS(IOCircularDataQueueEnqueue(writer, "written", 8), kIOReturnSuccess);
        CHECK_IS(IOCircularDataQueueGetLatest(queue, (void **)&data, &size), kIOReturnSuccess);
        CHECK(size == 8 && data != NULL && memcmp(data, "written", 8) == 0);
        CHECK_IS(IOCircularDataQueueDestroy(&writer), kIOReturnSuccess);
        CHECK(writer == NULL);
    }
    CHECK_IS(IOCircularDataQueueDestroy(&queue), kIOReturnSuccess);
    CHECK(queue == NULL);
    CHECK_IS(IOCircularDataQueueDestroy(NULL), kIOReturnBadArgument);
}
#else
// Apple's library has it on arm64 only.
static void circular_queue(io_connect_t connection)
{
    IOCircularDataQueue *queue = NULL;

    CHECK_IS(IOCircularDataQueueCreateWithConnection(kIOCircularDataQueueCreateConsumer, connection,
                                                     kTestMemoryCircular, &queue),
             kIOReturnUnsupported);
    CHECK(queue == NULL);
}
#endif

void queues(void)
{
    io_connect_t connection = connect_to(kTestTypeOpen);

    CHECK(connection != IO_OBJECT_NULL);
    if (connection == IO_OBJECT_NULL)
        return;
    data_queue(connection);
    circular_queue(connection);
    CHECK_IS(IOServiceClose(connection), KERN_SUCCESS);
}
