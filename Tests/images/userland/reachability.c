/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SCNetworkReachability as a program holds it: who keeps a target alive while it is scheduled on
 * a run loop, and that asking for its flags comes back in bounded time. The flags themselves are
 * not judged here: this image configures no network.
 */

#include <CoreFoundation/CoreFoundation.h>
#include <SystemConfiguration/SCNetworkReachability.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "check.h"

static int64_t now_ms(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* The watch lets go of its target on a queue of its own, so the count is given five seconds. */
static int count_becomes(CFTypeRef object, CFIndex count)
{
    int tries;

    for (tries = 0; tries < 500; tries++) {
        if (CFGetRetainCount(object) == count) {
            return 1;
        }
        usleep(10 * 1000);
    }
    return 0;
}

static void changed(SCNetworkReachabilityRef target, SCNetworkReachabilityFlags flags, void *info)
{
    (void)target;
    (void)flags;
    (void)info;
}

int main(void)
{
    SCNetworkReachabilityContext context = {.version = 0};
    SCNetworkReachabilityFlags flags = 0;
    SCNetworkReachabilityRef target;
    CFRunLoopRef loop = CFRunLoopGetCurrent();
    struct sockaddr_in address;
    int64_t start;

    memset(&address, 0, sizeof(address));
    address.sin_len = sizeof(address);
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    target = SCNetworkReachabilityCreateWithAddress(NULL, (const struct sockaddr *)&address);
    CHECK(target != NULL);
    if (target == NULL) {
        return finish("reachability");
    }
    CHECK(CFGetTypeID(target) == SCNetworkReachabilityGetTypeID());
    CHECK(CFGetRetainCount(target) == 1);

    /* An answer or an error, but no wait without end. */
    start = now_ms();
    (void)SCNetworkReachabilityGetFlags(target, &flags);
    CHECK(now_ms() - start < 3000);

    /*
     * Scheduled, the target is kept by two more holders: its watch and its run loop source. A
     * second mode uses the same source.
     */
    CHECK(SCNetworkReachabilitySetCallback(target, changed, &context));
    CHECK(SCNetworkReachabilityScheduleWithRunLoop(target, loop, kCFRunLoopDefaultMode));
    CHECK(CFGetRetainCount(target) == 3);
    CHECK(SCNetworkReachabilityScheduleWithRunLoop(target, loop, kCFRunLoopCommonModes));
    CHECK(CFGetRetainCount(target) == 3);
    CHECK(!SCNetworkReachabilitySetDispatchQueue(target, dispatch_get_main_queue()));

    /* The client lets go of one reference of its own and the run loop runs: the target stays. */
    CFRetain(target);
    CFRelease(target);
    CHECK(CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.2, false) == kCFRunLoopRunTimedOut);
    CHECK(CFGetRetainCount(target) == 3);

    /* Out of one mode it is still scheduled; out of both, only the client holds it. */
    CHECK(SCNetworkReachabilityUnscheduleFromRunLoop(target, loop, kCFRunLoopCommonModes));
    CHECK(CFGetRetainCount(target) == 3);
    CHECK(!SCNetworkReachabilityUnscheduleFromRunLoop(target, loop, kCFRunLoopCommonModes));
    CHECK(SCNetworkReachabilityUnscheduleFromRunLoop(target, loop, kCFRunLoopDefaultMode));
    CHECK(count_becomes(target, 1));

    /* And once more from the start, so nothing of the first round was left behind. */
    CHECK(SCNetworkReachabilityScheduleWithRunLoop(target, loop, kCFRunLoopDefaultMode));
    CHECK(CFGetRetainCount(target) == 3);
    CHECK(SCNetworkReachabilityUnscheduleFromRunLoop(target, loop, kCFRunLoopDefaultMode));
    CHECK(count_becomes(target, 1));

    CFRelease(target);
    return finish("reachability");
}
