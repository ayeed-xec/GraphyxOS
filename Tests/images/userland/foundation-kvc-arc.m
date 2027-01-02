/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Key-value coding of instance variables whose ownership the compiler wrote down: this file is
 * compiled with automatic reference counting, so its classes have the strong and weak layouts
 * that a direct read or set of a variable goes by.
 *
 * All of it is documented behaviour of the language (a strong variable owns its object, a weak
 * one is nil once the object is gone, an unretained one owns nothing); what key-value coding
 * does with a weak variable is "assumed" where it says so.
 */

#include "foundation.h"

static int gone;

@interface KeyedTracked : NSObject
@end

@implementation KeyedTracked

- (void)dealloc
{
    gone++;
}

@end

/* No accessors: every key is a variable. */
@interface KeyedVariables : NSObject {
  @public
    int before;
    KeyedTracked *strongOne;
    __weak KeyedTracked *weakOne;
    __unsafe_unretained KeyedTracked *looseOne;
    KeyedTracked *_underscored;
    __weak NSMutableArray *weakList;
    NSMutableArray *strongList;
}
@end

@implementation KeyedVariables
@end

static void strong_variables(void)
{
    KeyedVariables *const holder = [[KeyedVariables alloc] init];

    gone = 0;
    @autoreleasepool {
        [holder setValue:[[KeyedTracked alloc] init] forKey:@"strongOne"];
    }
    /* The variable owns the object now. */
    CHECK(gone == 0 && holder->strongOne != nil);
    @autoreleasepool {
        [holder setValue:[[KeyedTracked alloc] init] forKey:@"strongOne"];
    }
    /* The old object was released by the set. */
    CHECK(gone == 1);
    @autoreleasepool {
        KeyedTracked *const read = [holder valueForKey:@"strongOne"];

        /* The value read is the caller's for as long as its pool: a set does not take it
           away. */
        holder->strongOne = nil;
        CHECK(gone == 1 && read != nil);
    }
    CHECK(gone == 2);
    @autoreleasepool {
        [holder setValue:[[KeyedTracked alloc] init] forKey:@"underscored"];
        CHECK([holder valueForKey:@"underscored"] == holder->_underscored);
        [holder setValue:nil forKey:@"underscored"];
        CHECK(holder->_underscored == nil);
    }
    CHECK(gone == 3);
}

static void weak_variables(void)
{
    KeyedVariables *const holder = [[KeyedVariables alloc] init];

    gone = 0;
    @autoreleasepool {
        KeyedTracked *one = [[KeyedTracked alloc] init];

        [holder setValue:one forKey:@"weakOne"];
        CHECK(holder->weakOne == one);
        CHECK([holder valueForKey:@"weakOne"] == one);
        one = nil;
    }
    /* A weak variable owns nothing, and reads as nil once its object is gone: it was
       registered as weak by the set, not just stored. */
    CHECK(gone == 1);
    CHECK(holder->weakOne == nil);
    CHECK([holder valueForKey:@"weakOne"] == nil);
    @autoreleasepool {
        KeyedTracked *const one = [[KeyedTracked alloc] init];
        KeyedTracked *const two = [[KeyedTracked alloc] init];

        [holder setValue:one forKey:@"weakOne"];
        [holder setValue:two forKey:@"weakOne"];
        CHECK(holder->weakOne == two);
        [holder setValue:nil forKey:@"weakOne"];
        CHECK(holder->weakOne == nil);
    }
    CHECK(gone == 3);
}

static void loose_variables(void)
{
    KeyedVariables *const holder = [[KeyedVariables alloc] init];

    gone = 0;
    @autoreleasepool {
        KeyedTracked *const one = [[KeyedTracked alloc] init];

        [holder setValue:one forKey:@"looseOne"];
        CHECK(holder->looseOne == one);
        CHECK([holder valueForKey:@"looseOne"] == one);
        [holder setValue:nil forKey:@"looseOne"];
    }
    /* Nothing was retained by the set, and nothing released by the set of nil. */
    CHECK(gone == 1 && holder->looseOne == nil);
}

static void variable_proxies(void)
{
    KeyedVariables *const holder = [[KeyedVariables alloc] init];

    @autoreleasepool {
        [[holder mutableArrayValueForKey:@"strongList"] addObject:@"a"];
    }
    /* The proxy made the collection and the strong variable keeps it. */
    CHECK([holder->strongList count] == 1);
    @autoreleasepool {
        NSMutableArray *const proxy = [holder mutableArrayValueForKey:@"weakList"];

        [proxy addObject:@"a"];
        /* assumed (entry ivar-proxy-weak): the collection made for a weak variable lives as
           long as the caller's pool. */
        CHECK([holder->weakList count] == 1);
    }
    CHECK(holder->weakList == nil);
}

struct tally kvc_arc_checks(void)
{
    strong_variables();
    weak_variables();
    loose_variables();
    variable_proxies();
    return (struct tally){checks, failures};
}
