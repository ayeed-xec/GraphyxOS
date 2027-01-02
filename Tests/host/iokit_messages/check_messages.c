// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The messages the kernel sends (IOUserClient.cpp, IOServiceUserNotification), and ones that are
// not as long as they say.
#include "deliver.h"

#include <stdio.h>

static int failures;
#define CHECK(what)                                                                                \
    do {                                                                                           \
        if (!(what)) {                                                                             \
            fprintf(stderr, "check_messages.c:%d: %s\n", __LINE__, #what);                         \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

enum { ITERATOR = 2, SERVICE = 3 };
static char buffer[512];
static size_t length;

// Starts a message with <ports> descriptors and the header of a notification.
static void start(uint32_t ports, uint32_t type, void *func, void *refcon)
{
    memset(buffer, 0, sizeof(buffer));
    mach_msg_header_t msg = {.msgh_bits = ports ? MACH_MSGH_BITS_COMPLEX : 0,
                             .msgh_remote_port = ITERATOR,
                             .msgh_id = kOSNotificationMessageID};
    memcpy(buffer, &msg, sizeof(msg));
    length = sizeof(msg);
    if (ports) {
        mach_msg_body_t body = {ports};
        memcpy(buffer + length, &body, sizeof(body));
        length += sizeof(body);
        for (uint32_t i = 0; i < ports; i++) {
            mach_msg_port_descriptor_t d = {.name = SERVICE + i, .type = MACH_MSG_PORT_DESCRIPTOR};
            memcpy(buffer + length, &d, sizeof(d));
            length += sizeof(d);
        }
    }
    struct OSNotificationHeader64 h = {.type = type};
    h.reference[1] = (uint64_t)func;
    h.reference[2] = (uint64_t)refcon;
    h.reference[3] = 5; // the service, for a message that carries no port
    memcpy(buffer + length, &h, sizeof(h));
    length += sizeof(h);
}
static void add(const void *bytes, size_t size)
{
    memcpy(buffer + length, bytes, size);
    length += size;
}
static bool send(void)
{
    ((mach_msg_header_t *)buffer)->msgh_size = (mach_msg_size_t)length;
    return deliver(buffer, length);
}

int main(void)
{
    int refcon;
    port_refs[ITERATOR] = 1; // the one who registered holds it

    for (uint32_t type = kIOServicePublishNotificationType;
         type <= kIOServiceTerminatedNotificationType; type++) {
        start(0, type, (void *)on_matching, &refcon);
        CHECK(send() && called.calls == 1 && called.kind == 100 && called.refcon == &refcon &&
              called.object == ITERATOR);
    }

    // A completion has a result and up to 16 arguments.
    for (uint32_t n = 0; n <= 16; n++) {
        start(0, kIOAsyncCompletionNotificationType, completions[n < 3 ? n : 3], &refcon);
        uint32_t result = 0xe00002c0;
        add(&result, sizeof(result));
        for (uint64_t i = 0; i < n; i++)
            add(&(uint64_t){0x1122334400000000 + i}, sizeof(i));
        CHECK(send() && called.calls == 1 && called.count == n && called.type == result &&
              called.refcon == &refcon);
        for (uint32_t i = 0; i < n; i++)
            CHECK(called.args[i] == 0x1122334400000000 + i);
    }
    start(0, kIOAsyncCompletionNotificationType, completions[0], &refcon);
    CHECK(send() && called.calls == 0); // no result

    // An interest message: the argument itself up to the size of a pointer, its address beyond.
    uint32_t what = 0xe0000280;
    for (uint32_t size = 0; size <= 64; size += 4) {
        start(1, kIOServiceMessageNotificationType, (void *)on_interest, &refcon);
        add(&what, sizeof(what));
        unsigned char argument[64];
        memset(argument, 0xa5, sizeof(argument));
        add(argument, size);
        CHECK(send() && called.calls == 1 && called.kind == 200 && called.object == SERVICE &&
              called.type == what);
        uint64_t want = size == 0 ? 0 : size == 4 ? 0xa5a5a5a5 : 0xa5a5a5a5a5a5a5a5;
        if (size < 16)
            CHECK((uint64_t)called.argument == want);
        else
            CHECK(called.argument != NULL && (uint64_t)called.argument != want);
    }
    // The kernel rounds five bytes up to eight, and says so in the type.
    start(1, kIOServiceMessageNotificationType | 3u << kIOKitNoticationTypeSizeAdjShift,
          (void *)on_interest, &refcon);
    add(&what, sizeof(what));
    add("\1\2\3\4\5\0\0", 8);
    CHECK(send() && (uint64_t)called.argument == 0x0504030201);
    start(0, kIOServiceMessageNotificationType, (void *)on_interest, &refcon);
    add(&what, sizeof(what));
    CHECK(send() && called.object == 5); // no port: the service of the registration

    // Nobody is called once the iterator is released, and the message's right goes back.
    port_refs[ITERATOR] = 0;
    start(1, kIOServiceMessageNotificationType, (void *)on_interest, &refcon);
    add(&what, sizeof(what));
    CHECK(send() && called.calls == 0);
    port_refs[ITERATOR] = 1;

    // Every shorter length of a good message is refused and keeps nothing.
    start(1, kIOServiceMessageNotificationType, (void *)on_interest, &refcon);
    add(&what, sizeof(what));
    for (size_t whole = length; length > sizeof(mach_msg_header_t);) {
        length -= 4;
        CHECK(send() && called.calls == 0);
        (void)whole;
    }
    // More descriptors than there are, one of another kind, and a round-up of nothing.
    start(1, kIOServiceMessageNotificationType, (void *)on_interest, &refcon);
    add(&what, sizeof(what));
    memcpy(buffer + sizeof(mach_msg_header_t), &(uint32_t){0x15555556}, 4);
    CHECK(send() && called.calls == 0);
    start(1, kIOServiceMessageNotificationType, (void *)on_interest, &refcon);
    add(&what, sizeof(what));
    ((mach_msg_port_descriptor_t *)(buffer + 28))->type = 1;
    CHECK(send() && called.calls == 0);
    start(0, kIOServicePublishNotificationType | 3u << kIOKitNoticationTypeSizeAdjShift,
          (void *)on_matching, &refcon);
    CHECK(send() && called.calls == 0);

    // OSGetNotificationFromMessage: the size is that of the content, never more than arrived.
    start(0, kIOServiceMessageNotificationType, NULL, NULL);
    uint32_t content = 7;
    add(&content, sizeof(content));
    mach_msg_header_t *msg = (mach_msg_header_t *)buffer;
    msg->msgh_size = (mach_msg_size_t)length;
    struct OSNotificationHeader64 *h = (struct OSNotificationHeader64 *)(msg + 1);
    h->reference[0] = 99;
    uint32_t type;
    uintptr_t reference;
    void *at;
    vm_size_t size;
    h->size = 100;
    CHECK(OSGetNotificationFromMessage(msg, 0, &type, &reference, &at, &size) == kIOReturnSuccess);
    CHECK(type == kIOServiceMessageNotificationType && reference == 99 && at == h->content &&
          size == 4);
    h->size = 0;
    CHECK(OSGetNotificationFromMessage(msg, 0, NULL, NULL, &at, &size) == kIOReturnSuccess &&
          at == NULL && size == 0);
    CHECK(OSGetNotificationFromMessage(msg, 1, NULL, NULL, NULL, NULL) == kIOReturnNoResources);
    msg->msgh_size = sizeof(*msg) + sizeof(*h) - 1;
    CHECK(OSGetNotificationFromMessage(msg, 0, NULL, NULL, NULL, NULL) == kIOReturnNoResources);
    msg->msgh_id = 1;
    CHECK(OSGetNotificationFromMessage(msg, 0, NULL, NULL, NULL, NULL) == kIOReturnBadMessageID);

    if (failures)
        return 1;
    puts("messages: all right");
    return 0;
}
