// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A loop that runs when the test says so. See CFBase.h.

#ifndef STAND_IN_CFRUNLOOP_H
#define STAND_IN_CFRUNLOOP_H

#include <CoreFoundation/CFString.h>

typedef struct stand_in_loop *CFRunLoopRef;
extern const CFStringRef kCFRunLoopCommonModes;

#ifdef __BLOCKS__
void CFRunLoopPerformBlock(CFRunLoopRef loop, CFTypeRef mode, void (^block)(void));
void CFRunLoopWakeUp(CFRunLoopRef loop);

CFRunLoopRef stand_in_loop(void); // has to be released
unsigned stand_in_loop_run(CFRunLoopRef loop);
#endif

#endif
