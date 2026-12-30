/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the two programs of Tests/boot/bench-collections.sh share. QEMU runs with -icount, which
 * moves the clock one nanosecond with each instruction, so a time here is a count of instructions,
 * in user space and in the kernel together. It says nothing of caches or branches.
 */

#ifndef COLLECTIONS_SPEED_H
#define COLLECTIONS_SPEED_H

#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach_time.h>
#include <malloc/malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

enum { MOST = 1000000, SIZES = 5 };
static const CFIndex sizes[SIZES] = {0, 1, 10, 1000, MOST};

/* Strings too long for a tagged pointer. The second list has equal ones, which are not the same. */
static const void **keys, **equal_keys;

static CFStringRef make_key(CFIndex number)
{
    char text[64];

    snprintf(text, sizeof(text), "the key with number %07ld", (long)number);
    return CFStringCreateWithCString(NULL, text, kCFStringEncodingASCII);
}

static void make_keys(void)
{
    keys = malloc(MOST * sizeof(void *));
    equal_keys = malloc(MOST * sizeof(void *));
    for (CFIndex i = 0; i < MOST; i++) {
        keys[i] = make_key(i);
        equal_keys[i] = i < 1000 ? make_key(i) : keys[i];
    }
}

/* The instructions of `work`, which does `count` of what is measured, for each of them. The least
 * of the rounds, because an interrupt can fall into one. */
static void speed(const char *side, const char *what, CFIndex size, CFIndex count,
                  void (^work)(void))
{
    static mach_timebase_info_data_t base;
    uint64_t least = UINT64_MAX;
    /* Small ones many times, so that the clock is not part of the figure. */
    int const times = size <= 10 ? 500 : size <= 1000 ? 10 : 1;

    if (base.denom == 0)
        mach_timebase_info(&base);
    for (int round = 0; round < (size == MOST ? 1 : 4); round++) {
        uint64_t const start = mach_absolute_time();
        uint64_t took;

        for (int i = 0; i < times; i++)
            work();
        took = (mach_absolute_time() - start) * base.numer * 10 / base.denom;
        took /= (uint64_t)times * (uint64_t)(count == 0 ? 1 : count);
        if (took < least)
            least = took;
    }
    printf("speed: %s %s %ld: %llu.%llu\n", side, what, (long)size, least / 10, least % 10);
}

/* What the object takes of malloc() with all it has. */
static void memory(const char *side, const char *what, CFIndex size, CFTypeRef (^make)(void))
{
    malloc_statistics_t before, after;
    CFTypeRef object;

    /* The first one can also leave something behind for good. */
    CFRelease(make());
    malloc_zone_statistics(NULL, &before);
    object = make();
    malloc_zone_statistics(NULL, &after);
    printf("speed: %s %s %ld bytes: %ld\n", side, what, (long)size,
           (long)after.size_in_use - (long)before.size_in_use);
    CFRelease(object);
}

#endif
