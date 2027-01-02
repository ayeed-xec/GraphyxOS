// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "test.h"

#include <fcntl.h>
#include <stdio.h>
#include <time.h>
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

uint64_t now_ns(void)
{
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

IOSurfaceRef surface_make(int width, int height, int row)
{
    NSMutableDictionary *properties = [NSMutableDictionary dictionary];
    properties[(id)kIOSurfaceWidth] = @(width);
    properties[(id)kIOSurfaceHeight] = @(height);
    properties[(id)kIOSurfaceBytesPerElement] = @4;
    properties[(id)kIOSurfacePixelFormat] = @(0x42475241); // 'BGRA'
    if (row != 0)
        properties[(id)kIOSurfaceBytesPerRow] = @(row);
    return IOSurfaceCreate((CFDictionaryRef)properties);
}

int main(int argc, char **argv)
{
    if (argc == 2)
        return other(argv[1]);
    if (open("/dev/console", O_RDWR | O_NOCTTY) != 0 || dup(0) != 1 || dup(0) != 2)
        return 1;
    setvbuf(stdout, NULL, _IOLBF, 0);
    @autoreleasepool {
        alone();
    }
    @autoreleasepool {
        shared();
    }
    printf("iosurface: %d checks, %d failed\n", checks, failures);
    printf("iosurface: done\n");
    for (;;)
        pause();
}
