// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Being told: of a service that comes, of one that goes, and of what happens to it.

#include "test.h"

#include <IOKit/IOMessage.h>
#include <dispatch/dispatch.h>

static void tell(io_connect_t connection, uint32_t selector, uint64_t number, uint64_t second,
                 uint64_t third, uint32_t count)
{
    const uint64_t in[] = {number, second, third};

    CHECK_IS(IOConnectCallScalarMethod(connection, selector, in, count, NULL, NULL), KERN_SUCCESS);
}

struct seen {
    int count;      // services that came out of the iterator
    int64_t number; // of the last one
    io_service_t service;
};

// The iterator has to be emptied, or the next one is never told.
static void arrived(void *context, io_iterator_t iterator)
{
    struct seen *seen = context;
    io_service_t service;

    while ((service = IOIteratorNext(iterator)) != IO_OBJECT_NULL) {
        seen->count++;
        seen->number = number_of(service, CFSTR(kTestChildNumberKey));
        if (seen->service != IO_OBJECT_NULL)
            IOObjectRelease(seen->service);
        seen->service = service;
    }
}

struct heard {
    int messages, busy, ended, other;
    uint32_t type;
    uint64_t argument, most_busy;
};

static void happened(void *context, io_service_t service, natural_t type, void *argument)
{
    struct heard *heard = context;

    (void)service;
    heard->messages++;
    if (type == kIOMessageServiceBusyStateChange) {
        heard->busy++;
        if ((uint64_t)argument > heard->most_busy)
            heard->most_busy = (uint64_t)argument;
    }
    else if (type == kIOMessageServiceIsTerminated) {
        heard->ended++;
    }
    else {
        heard->other++;
        heard->type = type;
        heard->argument = (uint64_t)argument;
    }
}

static CFDictionaryRef child(int64_t number)
{
    CFMutableDictionaryRef matching = IOServiceMatching(kTestChildClass);
    CFMutableDictionaryRef inner = CFDictionaryCreateMutable(
        NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFNumberRef value = CFNumberCreate(NULL, kCFNumberSInt64Type, &number);

    CFDictionarySetValue(inner, CFSTR(kTestChildNumberKey), value);
    CFDictionarySetValue(matching, CFSTR(kIOPropertyMatchKey), inner);
    CFRelease(value);
    CFRelease(inner);
    return matching;
}

static void forget(struct seen *seen)
{
    if (seen->service != IO_OBJECT_NULL)
        IOObjectRelease(seen->service);
    seen->service = IO_OBJECT_NULL;
}

// A service comes, is opened up to messages, and goes: all of it through the run loop.
static void come_and_go(io_connect_t connection)
{
    static struct seen first, matched, gone, one;
    static struct heard general, busy;
    IONotificationPortRef port = IONotificationPortCreate(kIOMainPortDefault);
    io_iterator_t iterators[4] = {0};
    io_object_t interests[2] = {0};
    io_service_t lost;

    CHECK(port != NULL && IONotificationPortGetMachPort(port) != MACH_PORT_NULL);
    CFRunLoopAddSource(CFRunLoopGetCurrent(), IONotificationPortGetRunLoopSource(port),
                       kCFRunLoopDefaultMode);
    CHECK_IS(IOServiceAddMatchingNotification(port, kIOFirstMatchNotification,
                                              IOServiceMatching(kTestChildClass), arrived, &first,
                                              &iterators[0]),
             KERN_SUCCESS);
    CHECK_IS(IOServiceAddMatchingNotification(port, kIOMatchedNotification,
                                              IOServiceMatching(kTestChildClass), arrived, &matched,
                                              &iterators[1]),
             KERN_SUCCESS);
    CHECK_IS(IOServiceAddMatchingNotification(port, kIOTerminatedNotification,
                                              IOServiceMatching(kTestChildClass), arrived, &gone,
                                              &iterators[2]),
             KERN_SUCCESS);
    CHECK_IS(IOServiceAddMatchingNotification(port, kIOMatchedNotification, child(2), arrived, &one,
                                              &iterators[3]),
             KERN_SUCCESS);
    CHECK(IOServiceAddMatchingNotification(port, "NoSuchNotification",
                                           IOServiceMatching(kTestChildClass), arrived, &one,
                                           &lost) != KERN_SUCCESS);
    arrived(&first, iterators[0]);
    arrived(&matched, iterators[1]);
    arrived(&gone, iterators[2]);
    arrived(&one, iterators[3]);
    CHECK_IS(first.count + matched.count + gone.count + one.count, 0);

    tell(connection, kTestChildMake, 1, 0, 0, 1);
    CHECK(eventually(^bool {
      return first.count == 1 && matched.count == 1;
    }));
    CHECK_IS(first.number, 1);
    CHECK_IS(matched.number, 1);
    tell(connection, kTestChildMake, 2, 0, 0, 1);
    CHECK(eventually(^bool {
      return first.count == 2 && matched.count == 2 && one.count == 1;
    }));
    CHECK_IS(one.number, 2);
    CHECK_IS(gone.count, 0);

    CHECK_IS(IOServiceAddInterestNotification(port, one.service, kIOGeneralInterest, happened,
                                              &general, &interests[0]),
             KERN_SUCCESS);
    CHECK_IS(IOServiceAddInterestNotification(port, one.service, kIOBusyInterest, happened, &busy,
                                              &interests[1]),
             KERN_SUCCESS);
    tell(connection, kTestChildMessage, 2, kIOMessageServicePropertyChange, 0x1234, 3);
    CHECK(eventually(^bool {
      return general.other == 1;
    }));
    CHECK_IS(general.type, kIOMessageServicePropertyChange);
    CHECK_IS(general.argument, 0x1234);
    tell(connection, kTestChildMessage, 1, kIOMessageServicePropertyChange, 1, 3); // not ours
    tell(connection, kTestChildBusy, 2, 1, 0, 2);
    CHECK(eventually(^bool {
      return busy.busy >= 1;
    }));
    CHECK_IS(busy.most_busy, 1);
    mach_timespec_t moment = {0, 100 * 1000 * 1000};
    CHECK_IS(IOServiceWaitQuiet(one.service, &moment), kIOReturnTimeout);
    tell(connection, kTestChildBusy, 2, 0, 0, 2);
    moment.tv_sec = 10;
    CHECK_IS(IOServiceWaitQuiet(one.service, &moment), KERN_SUCCESS);

    tell(connection, kTestChildEnd, 2, 0, 0, 1);
    CHECK(eventually(^bool {
      return gone.count == 1 && general.ended == 1;
    }));
    CHECK_IS(gone.number, 2);
    CHECK_IS(general.other, 1);
    CHECK(IOObjectIsEqualTo(gone.service, one.service));

    // A notification that was let go says no more.
    CHECK_IS(IOObjectRelease(iterators[2]), KERN_SUCCESS);
    tell(connection, kTestChildEnd, 1, 0, 0, 1);
    CHECK(eventually(^bool {
      const io_service_t left =
          IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(kTestChildClass));
      if (left != IO_OBJECT_NULL)
          IOObjectRelease(left);
      return left == IO_OBJECT_NULL;
    }));
    CHECK(CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.2, false) != kCFRunLoopRunStopped);
    CHECK_IS(gone.count, 1);

    forget(&first);
    forget(&matched);
    forget(&gone);
    forget(&one);
    IOObjectRelease(iterators[0]);
    IOObjectRelease(iterators[1]);
    IOObjectRelease(iterators[3]);
    IOObjectRelease(interests[0]);
    IOObjectRelease(interests[1]);
    IONotificationPortDestroy(port);
}

// The same through a dispatch queue, many at once.
static void through_dispatch(io_connect_t connection)
{
    enum { kMany = 40 };
    static struct seen came, gone;
    IONotificationPortRef port = IONotificationPortCreate(kIOMainPortDefault);
    dispatch_queue_t queue = dispatch_queue_create("org.graphyx.test.iokit", NULL);
    static io_iterator_t iterators[2];
    bool all;

    IONotificationPortSetDispatchQueue(port, queue);
    dispatch_sync(queue, ^{
      CHECK_IS(IOServiceAddMatchingNotification(port, kIOMatchedNotification,
                                                IOServiceMatching(kTestChildClass), arrived, &came,
                                                &iterators[0]),
               KERN_SUCCESS);
      CHECK_IS(IOServiceAddMatchingNotification(port, kIOTerminatedNotification,
                                                IOServiceMatching(kTestChildClass), arrived, &gone,
                                                &iterators[1]),
               KERN_SUCCESS);
      arrived(&came, iterators[0]);
      arrived(&gone, iterators[1]);
    });
    for (uint64_t i = 0; i < kMany; i++)
        tell(connection, kTestChildMake, 100 + i, 0, 0, 1);
    all = eventually(^bool {
      __block int count;
      dispatch_sync(queue, ^{
        count = came.count;
      });
      return count == kMany;
    });
    CHECK(all);
    for (uint64_t i = 0; i < kMany; i++)
        tell(connection, kTestChildEnd, 100 + i, 0, 0, 1);
    all = eventually(^bool {
      __block int count;
      dispatch_sync(queue, ^{
        count = gone.count;
      });
      return count == kMany;
    });
    CHECK(all);
    CHECK_IS(came.count, kMany);
    dispatch_sync(queue, ^{
      forget(&came);
      forget(&gone);
      IOObjectRelease(iterators[0]);
      IOObjectRelease(iterators[1]);
      IONotificationPortDestroy(port);
    });
    dispatch_release(queue);
}

void notifications(void)
{
    io_connect_t connection = connect_to(kTestTypeOpen);

    CHECK(connection != IO_OBJECT_NULL);
    if (connection == IO_OBJECT_NULL)
        return;
    come_and_go(connection);
    through_dispatch(connection);
    CHECK_IS(IOServiceClose(connection), KERN_SUCCESS);
}
