// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Process 1 sends a surface's right to another process, which does as it is told by its name,
// says so with a message, and waits to be ended or for its next one.

#include "test.h"

#include <mach/mach.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

struct message {
    mach_msg_header_t header;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t right;
    uint32_t number;
    uint32_t good; // from the other process: 0 or the line of what was not
};
struct received {
    struct message message;
    mach_msg_trailer_t trailer;
};

static mach_port_t port_new(void)
{
    mach_port_t port = MACH_PORT_NULL;
    mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port);
    mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND);
    return port;
}

static kern_return_t send(mach_port_t to, mach_port_t right, uint32_t number, uint32_t good)
{
    struct message message = {
        .header = {.msgh_bits =
                       MACH_MSGH_BITS_SET(MACH_MSG_TYPE_COPY_SEND, 0, 0, MACH_MSGH_BITS_COMPLEX),
                   .msgh_size = sizeof message,
                   .msgh_remote_port = to},
        .body = {1},
        .right = {.name = right,
                  .disposition = MACH_MSG_TYPE_COPY_SEND,
                  .type = MACH_MSG_PORT_DESCRIPTOR},
        .number = number,
        .good = good,
    };
    return mach_msg(&message.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof message, 0,
                    MACH_PORT_NULL, 10000, MACH_PORT_NULL);
}

static bool receive(mach_port_t from, struct received *in)
{
    return mach_msg(&in->message.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof *in, from,
                    120000, MACH_PORT_NULL) == KERN_SUCCESS;
}

// ---- the other process ----

#define NEED(...)                                                                                  \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            return __LINE__;                                                                       \
    } while (0)

static uint32_t share(const struct received *in, IOSurfaceRef *kept)
{
    const uint32_t number = in->message.number;
    NEED(IOSurfaceLookup(number) == NULL); // claim 26
    IOSurfaceRef s = IOSurfaceLookupFromMachPort(in->message.right.name);
    NEED(s != NULL && IOSurfaceGetID(s) == number);
    *kept = s;
    IOSurfaceRef again = IOSurfaceLookup(number); // now it has it
    NEED(again == s);
    CFRelease(again);
    NEED(IOSurfaceGetWidth(s) == 32 && IOSurfaceGetSeed(s) == 1);
    NEED(IOSurfaceIsInUse(s) && IOSurfaceGetUseCount(s) == 0); // claim 30, and the count is its own
    uint32_t *pixels = IOSurfaceGetBaseAddress(s);
    NEED(pixels != NULL && pixels[5] == 0xfeed0005);
    NEED(IOSurfaceLock(s, 0, NULL) == KERN_SUCCESS); // while the maker has its lock: claim 28
    pixels[6] = 0xfeed0006;
    NEED(IOSurfaceUnlock(s, 0, NULL) == KERN_SUCCESS);
    NEED([[(id)IOSurfaceCopyValue(s, CFSTR("from")) autorelease] isEqual:@"process 1"]);
    IOSurfaceSetValue(s, CFSTR("back"), @2);
    IOSurfaceIncrementUseCount(s);
    IOSurfaceLock(s, 0, NULL); // both are left to its end
    mach_port_deallocate(mach_task_self(), in->message.right.name);
    return 0;
}

int other(const char *part)
{
    const mach_port_t inbox = port_new();
    mach_port_t launchd = MACH_PORT_NULL;
    struct received in;
    IOSurfaceRef s = NULL;
    (void)part;
    if (task_get_bootstrap_port(mach_task_self(), &launchd) != KERN_SUCCESS ||
        send(launchd, inbox, 0, 0) != KERN_SUCCESS || !receive(inbox, &in))
        return 2;
    @autoreleasepool {
        send(launchd, MACH_PORT_NULL, 0, share(&in, &s));
    }
    if (!receive(inbox, &in)) // process 1 has nothing of it any more
        return 3;
    const uint32_t *pixels = s != NULL ? IOSurfaceGetBaseAddress(s) : NULL;
    const bool good = pixels != NULL && pixels[5] == 0xfeed0005 && pixels[6] == 0xfeed0006;
    send(launchd, MACH_PORT_NULL, 0, good ? 0 : __LINE__); // claim 29
    for (;;)
        pause();
}

// ---- process 1 ----

static pid_t start(mach_port_t bootstrap, mach_port_t *inbox)
{
    char *arguments[] = {"/sbin/launchd", "other", NULL};
    struct received in;
    pid_t child = 0;
    CHECK(posix_spawn(&child, arguments[0], NULL, NULL, arguments, environ) == 0);
    const bool heard = receive(bootstrap, &in);
    CHECK(heard);
    *inbox = heard ? in.message.right.name : MACH_PORT_NULL;
    return child;
}

static void answered(mach_port_t bootstrap)
{
    struct received in = {0};
    CHECK(receive(bootstrap, &in));
    CHECK(in.message.good == 0);
    if (in.message.good != 0)
        printf("iosurface: the other process: line %u\n", in.message.good);
}

static bool until_free(IOSurfaceRef s)
{
    for (int i = 0; i < 2000 && IOSurfaceIsInUse(s); i++)
        usleep(1000);
    return !IOSurfaceIsInUse(s);
}

void shared(void)
{
    const mach_port_t bootstrap = port_new();
    mach_port_t inbox;
    CHECK(task_set_bootstrap_port(mach_task_self(), bootstrap) == KERN_SUCCESS);

    for (int turn = 0; turn < 2; turn++) {
        IOSurfaceRef s = surface_make(32, 32, 0);
        IOSurfaceSetValue(s, CFSTR("from"), CFSTR("process 1"));
        IOSurfaceLock(s, 0, NULL);
        uint32_t *pixels = IOSurfaceGetBaseAddress(s);
        pixels[5] = 0xfeed0005;
        CHECK(!IOSurfaceIsInUse(s));
        const mach_port_t right = IOSurfaceCreateMachPort(s);
        CHECK(IOSurfaceIsInUse(s) && IOSurfaceGetUseCount(s) == 0); // claim 30

        const pid_t child = start(bootstrap, &inbox);
        CHECK(send(inbox, right, IOSurfaceGetID(s), 0) == KERN_SUCCESS);
        answered(bootstrap);
        CHECK(pixels[6] == 0xfeed0006); // claim 25
        CHECK(IOSurfaceGetSeed(s) == 3);
        CHECK([[(id)IOSurfaceCopyValue(s, CFSTR("back")) autorelease] isEqual:@2]);
        CHECK(IOSurfaceUnlock(s, 0, NULL) == KERN_SUCCESS);
        mach_port_deallocate(mach_task_self(), right);
        usleep(100000);
        CHECK(IOSurfaceIsInUse(s) && IOSurfaceGetUseCount(s) == 0); // the other one's count
        if (turn == 0) {
            kill(child, SIGKILL);
            waitpid(child, NULL, 0);
            CHECK(until_free(s)); // what it had done went with it
            CFRelease(s);
        }
        else {
            const IOSurfaceID number = IOSurfaceGetID(s);
            CFRelease(s);
            CHECK(IOSurfaceLookup(number) == NULL); // it lives, and is not ours
            CHECK(send(inbox, MACH_PORT_NULL, 0, 0) == KERN_SUCCESS);
            answered(bootstrap);
            kill(child, SIGKILL);
            waitpid(child, NULL, 0);
        }
        mach_port_deallocate(mach_task_self(), inbox);
    }
}
