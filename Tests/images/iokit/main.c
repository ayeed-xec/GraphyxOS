// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "test.h"

#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

int checks, failures;

void check(bool good, const char *file, int line, const char *text)
{
    __atomic_add_fetch(&checks, 1, __ATOMIC_RELAXED);
    if (good)
        return;
    __atomic_add_fetch(&failures, 1, __ATOMIC_RELAXED);
    printf("%s:%d: failed: %s\n", file, line, text);
}

void check_is(uint64_t is, uint64_t wanted, const char *file, int line, const char *text)
{
    check(is == wanted, file, line, text);
    if (is != wanted)
        printf("    it is 0x%llx, not 0x%llx\n", is, wanted);
}

io_service_t device(void)
{
    static io_service_t found;

    // The kernel matches drivers while the program starts.
    for (int tries = 0; found == IO_OBJECT_NULL && tries < 300; tries++) {
        found =
            IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(kTestDeviceClass));
        if (found == IO_OBJECT_NULL)
            usleep(100000);
    }
    return found;
}

io_connect_t connect_to(uint32_t type)
{
    io_connect_t connection = IO_OBJECT_NULL;

    if (IOServiceOpen(device(), mach_task_self(), type, &connection) != KERN_SUCCESS)
        return IO_OBJECT_NULL;
    return connection;
}

bool eventually(bool (^happened)(void))
{
    const CFAbsoluteTime end = CFAbsoluteTimeGetCurrent() + 10;

    while (!happened()) {
        if (CFAbsoluteTimeGetCurrent() > end)
            return false;
        if (CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.02, true) == kCFRunLoopRunFinished)
            usleep(20000);
    }
    return true;
}

int64_t number_of(io_registry_entry_t entry, CFStringRef key)
{
    CFTypeRef value = IORegistryEntryCreateCFProperty(entry, key, kCFAllocatorDefault, 0);
    int64_t number = -1;

    if (value == NULL)
        return -1;
    if (CFGetTypeID(value) == CFNumberGetTypeID())
        (void)CFNumberGetValue(value, kCFNumberSInt64Type, &number);
    CFRelease(value);
    return number;
}

int main(int argc, char **argv)
{
    (void)argv;
    if (argc == 2)
        return other();
    if (open("/dev/console", O_RDWR | O_NOCTTY) != 0 || dup(0) != 1 || dup(0) != 2)
        return 1;
    setvbuf(stdout, NULL, _IOLBF, 0);
    CHECK(device() != IO_OBJECT_NULL);
    registry();
    printf("iokit: registry, %d checks so far\n", checks);
    if (device() != IO_OBJECT_NULL) {
        calls();
        printf("iokit: calls, %d checks so far\n", checks);
        queues();
        printf("iokit: queues, %d checks so far\n", checks);
        notifications();
        printf("iokit: notifications, %d checks so far\n", checks);
        descriptor();
        printf("iokit: descriptor, %d checks so far\n", checks);
        tools();
        printf("iokit: tools, %d checks so far\n", checks);
    }
    bridge();
    printf("iokit: bridge, %d checks so far\n", checks);
    power();
    printf("iokit: power, %d checks so far\n", checks);
    sleep_notice();
    printf("iokit: %d checks, %d failed\n", checks, failures);
    printf("iokit: done\n");
    for (;;)
        pause();
}
