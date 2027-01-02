// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Any message. The callbacks are ours, as a registration makes them; all else is the input's.
#include "deliver.h"

#include <stdlib.h>

int LLVMFuzzerTestOneInput(const uint8_t *from, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *from, size_t size)
{
    static uint64_t room[64];
    char *bytes = (char *)room;
    size &= ~(size_t)3; // a message is whole words
    if (size < sizeof(mach_msg_header_t) || size > sizeof(room))
        return 0;
    memcpy(bytes, from, size);
    mach_msg_header_t *msg = (mach_msg_header_t *)bytes;
    port_refs[1] = port_refs[2] = 1;
    msg->msgh_size = (mach_msg_size_t)size;
    msg->msgh_id = kOSNotificationMessageID;
    msg->msgh_remote_port %= PORTS;
    size_t offset = sizeof(*msg);
    if (msg->msgh_bits & MACH_MSGH_BITS_COMPLEX && size >= offset + 4) {
        uint32_t count;
        memcpy(&count, bytes + offset, 4);
        offset += 4;
        mach_msg_port_descriptor_t *ports = (mach_msg_port_descriptor_t *)(bytes + offset);
        for (uint32_t i = 0; i < count && offset + sizeof(*ports) <= size;
             i++, offset += sizeof(*ports))
            ports[i].name %= PORTS;
    }
    if (size >= offset + sizeof(struct OSNotificationHeader64)) {
        uint32_t type;
        memcpy(&type, bytes + offset + 4, 4);
        uint32_t kind = type & kIOKitNoticationTypeMask;
        size_t args = (size - offset - sizeof(struct OSNotificationHeader64)) / 4;
        uint32_t cut = type >> kIOKitNoticationTypeSizeAdjShift;
        args = args * 4 > cut + 4 ? (args * 4 - cut - 4) / 8 : 0;
        void *func = kind == kIOServiceMessageNotificationType    ? (void *)on_interest
                     : kind == kIOAsyncCompletionNotificationType ? completions[args < 3 ? args : 3]
                                                                  : (void *)on_matching;
        memcpy(bytes + offset + 8 + 8, &func, 8);
    }
    if (!deliver(bytes, size))
        abort();

    char *copy = malloc(size);
    if (!copy)
        abort();
    memcpy(copy, bytes, size);
    void *content = NULL;
    vm_size_t length = 0;
    if (OSGetNotificationFromMessage((mach_msg_header_t *)copy, 0, NULL, NULL, &content, &length) ==
            kIOReturnSuccess &&
        content) {
        volatile char sum = 0;
        for (vm_size_t i = 0; i < length; i++)
            sum ^= ((char *)content)[i];
    }
    free(copy);
    return 0;
}
