// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "check.h"

#include <CoreFoundation/CoreFoundation.h>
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
