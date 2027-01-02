// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// CFFileDescriptor, which iostat waits with (ADR-1286).

#include "test.h"

#include <fcntl.h>
#include <unistd.h>

static int reads, writes, kept;

static void *keep(void *info)
{
    kept++;
    return info;
}

static void let_go(void *info)
{
    (void)info;
    kept--;
}

static void told(CFFileDescriptorRef f, CFOptionFlags types, void *info)
{
    CHECK(info == &kept);
    CHECK(CFFileDescriptorIsValid(f));
    reads += (types & kCFFileDescriptorReadCallBack) != 0;
    writes += (types & kCFFileDescriptorWriteCallBack) != 0;
}

static void turn(void)
{
    (void)CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.3, false);
}

void descriptor(void)
{
    CFFileDescriptorContext context = {0, &kept, keep, let_go, NULL}, given = {0};
    CFFileDescriptorRef in, out;
    CFRunLoopSourceRef source, again;
    int ends[2];

    CHECK(CFFileDescriptorCreate(NULL, 1000, false, told, NULL) == NULL);
    CHECK_IS(pipe(ends), 0);
    in = CFFileDescriptorCreate(NULL, ends[0], true, told, &context);
    out = CFFileDescriptorCreate(NULL, ends[1], false, told, &context);
    CHECK(in != NULL && out != NULL);
    if (in == NULL || out == NULL)
        return;
    CHECK_IS(CFGetTypeID(in), CFFileDescriptorGetTypeID());
    CHECK_IS(CFFileDescriptorGetNativeDescriptor(in), ends[0]);
    CFFileDescriptorGetContext(in, &given);
    CHECK(given.info == &kept && given.retain == keep && given.release == let_go);
    CHECK_IS(kept, 2);

    source = CFFileDescriptorCreateRunLoopSource(NULL, in, 0);
    again = CFFileDescriptorCreateRunLoopSource(NULL, in, 0);
    CHECK(source != NULL && source == again);
    CFRelease(again);
    CFRunLoopAddSource(CFRunLoopGetCurrent(), source, kCFRunLoopDefaultMode);

    // Nothing to read, and then nobody who asked.
    CFFileDescriptorEnableCallBacks(in, kCFFileDescriptorReadCallBack);
    turn();
    CHECK_IS(reads, 0);
    CFFileDescriptorDisableCallBacks(in, kCFFileDescriptorReadCallBack);
    CHECK_IS(write(ends[1], "a", 1), 1);
    turn();
    CHECK_IS(reads, 0);

    // One callback for each time it is enabled, as long as there is something to read.
    CFFileDescriptorEnableCallBacks(in, kCFFileDescriptorReadCallBack);
    turn();
    CHECK_IS(reads, 1);
    CFFileDescriptorEnableCallBacks(in, kCFFileDescriptorReadCallBack);
    turn();
    CHECK_IS(reads, 2);
    turn();
    CHECK_IS(reads, 2);

    // An event that comes before there is a source to carry it.
    CFFileDescriptorEnableCallBacks(out, kCFFileDescriptorWriteCallBack);
    usleep(200000);
    again = CFFileDescriptorCreateRunLoopSource(NULL, out, 0);
    CFRunLoopAddSource(CFRunLoopGetCurrent(), again, kCFRunLoopDefaultMode);
    turn();
    CHECK_IS(writes, 1);

    // The end: the source goes with it, the descriptor only where that was asked for.
    CFFileDescriptorInvalidate(in);
    CFFileDescriptorInvalidate(in);
    CFFileDescriptorInvalidate(out);
    CHECK(!CFFileDescriptorIsValid(in));
    CHECK(!CFRunLoopSourceIsValid(source));
    CHECK(CFFileDescriptorCreateRunLoopSource(NULL, in, 0) == NULL);
    CHECK_IS(fcntl(ends[0], F_GETFD), -1);
    CHECK(fcntl(ends[1], F_GETFD) != -1);
    CHECK_IS(kept, 0);
    CFRelease(source);
    CFRelease(again);
    CFRelease(in);
    CFRelease(out);
    close(ends[1]);
}
