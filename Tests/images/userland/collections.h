/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the files of the collections program share. Each file checks one kind of collection and
 * gives its count back; collections.m adds them up.
 *
 * A reading method is run on every class that can hold the same objects, and its answer is compared
 * with the one worked out here from a C array. A changing method is run many times at random on
 * every mutable class, and next to it on a C array with the plainest code there is.
 *
 * Where an expected value comes from is written beside it:
 *   measured    a line of Tests/probes/results: macOS 26.3, build 25D125, arm64
 *   documented  Apple's public documentation, or the published CoreFoundation source
 *   assumed     neither; Tests/probes/foundation/collections (R40) asks a Mac for it
 * A check without such a word is of something documented, or of a rule of this project, such as
 * the class and the ownership of an object.
 */

#ifndef COLLECTIONS_TEST_H
#define COLLECTIONS_TEST_H

#include <CoreFoundation/CoreFoundation.h>
#include <Foundation/Foundation.h>
#include <errno.h>
#include <malloc/malloc.h>
#include <objc/runtime.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "check.h"

/* Wrong input is part of what is checked. */
#pragma clang diagnostic ignored "-Wnonnull"

struct tally {
    int checks;
    int failures;
};

struct tally array_checks(void);
struct tally dictionary_checks(void);
struct tally set_checks(void);
struct tally ordered_checks(void);
struct tally data_checks(void);
struct tally bridge_checks(void);
struct tally callback_checks(void);
struct tally index_checks(void);
struct tally memory_checks(void);

#define COUNT_OF(list) (sizeof(list) / sizeof((list)[0]))

/* An object that is equal to every other one with the same value, and counts those that live. */
@interface Item : NSObject <NSCopying> {
  @public
    long _value;
}
+ (Item *)item:(long)value;
- (NSComparisonResult)compare:(Item *)other;
@end

extern _Atomic long living;
/* What -dealloc and -isEqual: of an Item do besides. */
extern void (^on_dealloc)(Item *item);
extern void (^on_equal)(Item *item);

/* Classes of a program's own, each with only what its public class asks for. */
@interface ProbeArray : NSArray {
    id *_objects;
    NSUInteger _count;
}
@end
@interface ProbeMutableArray : NSMutableArray {
    id *_objects;
    NSUInteger _count;
}
@end
@interface ProbeDictionary : NSDictionary {
    id *_keys;
    id *_objects;
    NSUInteger _count;
}
@end
@interface ProbeMutableDictionary : NSMutableDictionary {
    id *_keys;
    id *_objects;
    NSUInteger _count;
}
@end
@interface ProbeSet : NSSet {
    id *_objects;
    NSUInteger _count;
}
@end
@interface ProbeMutableSet : NSMutableSet {
    id *_objects;
    NSUInteger _count;
}
@end
@interface ProbeOrderedSet : NSOrderedSet {
    id *_objects;
    NSUInteger _count;
}
@end
@interface ProbeMutableOrderedSet : NSMutableOrderedSet {
    id *_objects;
    NSUInteger _count;
}
@end
@interface ProbeData : NSData {
    uint8_t *_bytes;
    NSUInteger _length;
}
@end
@interface ProbeMutableData : NSMutableData {
    uint8_t *_bytes;
    NSUInteger _length;
}
@end

/* The same generator everywhere, so that a failure comes again. */
static inline uint32_t random_below(uint32_t *seed, uint32_t limit)
{
    *seed = *seed * 1664525u + 1013904223u;
    return limit == 0 ? 0 : (*seed >> 8) % limit;
}

/* "Name: reason" of what the block raises, or "nothing". */
NSString *raised(void (^body)(void));

/* Writes %p for each address. */
NSString *without_addresses(NSString *text);

/* Whether the two are equal; it prints them when they are not. */
int same_text(NSString *got, NSString *want);

/* Whether the block raises this. A %p in the text stands for any address. */
int raises(const char *want, void (^body)(void));

/* A check that the code raises `want`. */
#define CHECK_RAISES(want, ...)                                                                    \
    CHECK(raises(want, ^{                                                                          \
      __VA_ARGS__;                                                                                 \
    }))

NSComparisonResult (^by_value(void))(id, id);

enum { CHILD_DONE = 40, CHILD_RAISED };

/* How a child process ends that runs the block: a number of the enum, or 128 and its signal. */
static inline int child(void (^body)(void))
{
    int status = 0;
    pid_t process;

    fflush(stdout);
    process = fork();
    if (process == 0) {
        int code = CHILD_DONE;

        @try {
            body();
        }
        @catch (NSException *exception) {
            code = CHILD_RAISED;
        }
        fflush(stdout);
        _exit(code);
    }
    if (process < 0 || waitpid(process, &status, 0) != process)
        return -1;
    return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
}

#endif
