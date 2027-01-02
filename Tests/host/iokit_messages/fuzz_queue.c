// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A queue whose memory is the input's, and then a few operations on it.
#include "IODataQueueClientPrivate.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *from, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *from, size_t size)
{
    if (size < 4)
        return 0;
    uint32_t steps = from[0], length = (uint32_t)((size - 4) & ~(size_t)3);
    // exactly the queue, so that the sanitizer sees a read behind it; the appendix is ours
    char *map = calloc(1, DATA_QUEUE_MEMORY_HEADER_SIZE + length + sizeof(IODataQueueAppendix));
    if (!map)
        abort();
    IODataQueueMemory *q = (IODataQueueMemory *)map;
    // The first two words are the offsets, and the rest the entries.
    memcpy(map + offsetof(IODataQueueMemory, head), from + 4, length);
    q->queueSize = length;
    for (int i = 0; i < 4; i++, steps >>= 2) {
        char data[64];
        uint32_t room = sizeof(data);
        size_t held = 0;
        IODataQueueEntry *entry = NULL;
        switch (steps & 3) {
        case 0:
            if (_IODataQueueDequeue(q, length, data, &room) == kIOReturnSuccess &&
                room > sizeof(data))
                abort();
            break;
        case 1:
            entry = _IODataQueuePeek(q, length, &held);
            if (entry && (char *)entry->data + held > (char *)q->queue + length)
                abort();
            break;
        case 2:
            IODataQueueDequeue(q, NULL, NULL);
            break;
        default:
            IODataQueueEnqueue(q, memset(data, 1, sizeof(data)), from[1] % sizeof(data));
            break;
        }
        if (q->queueSize != length)
            abort(); // no entry reaches the header
    }
    free(map);
    return 0;
}
