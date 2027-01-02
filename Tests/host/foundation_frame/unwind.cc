/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * An exception passes through both entry points of NSInvocationTrampoline.c, which is what an
 * Objective-C exception from an invoked or a forwarded method does, and the registers that a
 * caller keeps across a call are what they were.
 */

#include <cstddef>
#include <cstdio>

extern "C" {
void NSInvocationInvokeFrame(void *frame, void (*function)(void), std::size_t stack_bytes,
                             void *result, unsigned long x87);
void NSFoundationForwardHandler(void);
void *NSFoundationForward(void *frame, void *stack, unsigned long stret);
}

static void thrower(void)
{
    throw 42;
}

void *NSFoundationForward(void *, void *, unsigned long)
{
    throw 43;
}

/* Kept in registers that the trampoline saves, if the compiler has any left to use. */
__attribute__((noinline)) static int through(int which, long a, long b, long c, long d)
{
    alignas(16) unsigned char frame[512] = {};
    alignas(16) unsigned char result[80];
    int caught = 0;

    try {
        if (which == 0)
            NSInvocationInvokeFrame(frame, thrower, 64, result, 0);
        else
            NSFoundationForwardHandler();
    }
    catch (int value) {
        caught = value;
    }
    return a == 1 && b == 2 && c == 3 && d == 4 ? caught : -1;
}

int main()
{
    int failures = 0;
    volatile long a = 1, b = 2, c = 3, d = 4;

    if (through(0, a, b, c, d) != 42) {
        std::printf("FAIL an exception did not pass through NSInvocationInvokeFrame\n");
        failures++;
    }
    if (through(1, a, b, c, d) != 43) {
        std::printf("FAIL an exception did not pass through NSFoundationForwardHandler\n");
        failures++;
    }
    std::printf("unwind: %d failed\n", failures);
    return failures;
}
