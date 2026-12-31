/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * /bin/objects of the volume of Tests/boot/bench-collections.sh: the same work as in cf.c with the
 * methods, and what only the classes have.
 */

#include "speed.h"

#include <Foundation/Foundation.h>

static volatile uintptr_t sink;

static void arrays(NSUInteger n)
{
    id const *const objects = (id const *)keys;
    NSArray *const array = [[NSArray alloc] initWithObjects:objects count:n];
    NSMutableArray *const mutable = [array mutableCopy];
    CFIndex const size = (CFIndex)n;
    CFTypeRef (^const grow)(void) = ^CFTypeRef {
      NSMutableArray *const made = [[NSMutableArray alloc] init];

      for (NSUInteger i = 0; i < n; i++)
          [made addObject:objects[i]];
      return made;
    };

    speed("ns", "array create", size, size, ^{
      [[[NSArray alloc] initWithObjects:objects count:n] release];
    });
    speed("ns", "array add", size, size, ^{
      CFRelease(grow());
    });
    speed("ns", "array insert first", size, size, ^{
      NSMutableArray *const made = [[NSMutableArray alloc] init];

      for (NSUInteger i = 0; i < n; i++)
          [made insertObject:objects[i] atIndex:0];
      [made release];
    });
    speed("ns", "array read", size, size, ^{
      for (NSUInteger i = 0; i < n; i++)
          sink = (uintptr_t)[array objectAtIndex:i];
    });
    speed("ns", "mutable array read", size, size, ^{
      for (NSUInteger i = 0; i < n; i++)
          sink = (uintptr_t)[mutable objectAtIndex:i];
    });
    speed("ns", "array read with a CF function", size, size, ^{
      for (CFIndex i = 0; i < size; i++)
          sink = (uintptr_t)CFArrayGetValueAtIndex((CFArrayRef)array, i);
    });
    speed("ns", "array find missing", size, size, ^{
      sink = [array indexOfObject:@"no"];
    });
    speed("ns", "array enumerate", size, size, ^{
      for (id each in array)
          sink = (uintptr_t)each;
    });
    speed("ns", "array enumerate with a block", size, size, ^{
      [array enumerateObjectsUsingBlock:^(id each, NSUInteger index, BOOL *stop) {
        (void)index;
        (void)stop;
        sink = (uintptr_t)each;
      }];
    });
    speed("ns", "array copy", size, size, ^{
      [[array mutableCopy] release];
    });
    speed("ns", "mutable array copy", size, size, ^{
      [[mutable copy] release];
    });
    if (n <= 1000)
        speed("ns", "array sort", size, size, ^{
          NSMutableArray *const made = [[NSMutableArray alloc] init];

          for (NSUInteger i = 0; i < n; i++)
              [made addObject:objects[i * 389 % n]];
          [made sortUsingSelector:@selector(compare:)];
          [made release];
        });
    speed("ns", "array remove all of an array", size, size, ^{
      NSMutableArray *const made = [mutable mutableCopy];

      [made removeObjectsInArray:array];
      [made release];
    });
    memory("ns", "array", size, ^CFTypeRef {
      return [[NSArray alloc] initWithObjects:objects count:n];
    });
    memory("ns", "mutable array", size, grow);
    [mutable release];
    [array release];
}

static void dictionaries(NSUInteger n)
{
    id const *const objects = (id const *)keys;
    CFIndex const size = (CFIndex)n;
    CFTypeRef (^const make)(void) = ^CFTypeRef {
      return [[NSDictionary alloc] initWithObjects:objects
                                           forKeys:(id<NSCopying> const *)objects
                                             count:n];
    };
    CFTypeRef (^const grow)(void) = ^CFTypeRef {
      NSMutableDictionary *const made = [[NSMutableDictionary alloc] init];

      for (NSUInteger i = 0; i < n; i++)
          [made setObject:objects[i] forKey:objects[i]];
      return made;
    };
    NSDictionary *const dictionary = make();

    speed("ns", "dictionary create", size, size, ^{
      CFRelease(make());
    });
    speed("ns", "dictionary set", size, size, ^{
      CFRelease(grow());
    });
    speed("ns", "dictionary look up", size, size, ^{
      for (NSUInteger i = 0; i < n; i++)
          sink = (uintptr_t)[dictionary objectForKey:(id)equal_keys[i]];
    });
    speed("ns", "dictionary look up missing", size, 1, ^{
      sink = (uintptr_t)[dictionary objectForKey:@"no"];
    });
    speed("ns", "dictionary enumerate", size, size, ^{
      for (id each in dictionary)
          sink = (uintptr_t)each;
    });
    speed("ns", "dictionary enumerate with a block", size, size, ^{
      [dictionary enumerateKeysAndObjectsUsingBlock:^(id key, id each, BOOL *stop) {
        (void)stop;
        sink = (uintptr_t)key ^ (uintptr_t)each;
      }];
    });
    speed("ns", "dictionary copy", size, size, ^{
      [[dictionary mutableCopy] release];
    });
    speed("ns", "dictionary set and remove", size, size, ^{
      NSMutableDictionary *const made = (NSMutableDictionary *)grow();

      for (NSUInteger i = 0; i < n; i++)
          [made removeObjectForKey:objects[i]];
      [made release];
    });
    memory("ns", "dictionary", size, make);
    memory("ns", "mutable dictionary", size, grow);
    [dictionary release];
}

static void sets(NSUInteger n)
{
    id const *const objects = (id const *)keys;
    CFIndex const size = (CFIndex)n;
    CFTypeRef (^const make)(void) = ^CFTypeRef {
      return [[NSSet alloc] initWithObjects:objects count:n];
    };
    CFTypeRef (^const grow)(void) = ^CFTypeRef {
      NSMutableSet *const made = [[NSMutableSet alloc] init];

      for (NSUInteger i = 0; i < n; i++)
          [made addObject:objects[i]];
      return made;
    };
    NSSet *const set = make();

    speed("ns", "set create", size, size, ^{
      CFRelease(make());
    });
    speed("ns", "set add", size, size, ^{
      CFRelease(grow());
    });
    speed("ns", "set look up", size, size, ^{
      for (NSUInteger i = 0; i < n; i++)
          sink = [set containsObject:(id)equal_keys[i]];
    });
    speed("ns", "set enumerate", size, size, ^{
      for (id each in set)
          sink = (uintptr_t)each;
    });
    speed("ns", "set copy", size, size, ^{
      [[set mutableCopy] release];
    });
    memory("ns", "set", size, make);
    memory("ns", "mutable set", size, grow);
    [set release];
}

static void ordered_sets(NSUInteger n)
{
    id const *const objects = (id const *)keys;
    CFIndex const size = (CFIndex)n;
    CFTypeRef (^const make)(void) = ^CFTypeRef {
      return [[NSOrderedSet alloc] initWithObjects:objects count:n];
    };
    CFTypeRef (^const grow)(void) = ^CFTypeRef {
      NSMutableOrderedSet *const made = [[NSMutableOrderedSet alloc] init];

      for (NSUInteger i = 0; i < n; i++)
          [made addObject:objects[i]];
      return made;
    };
    NSOrderedSet *const set = make();

    speed("ns", "ordered set create", size, size, ^{
      CFRelease(make());
    });
    speed("ns", "ordered set add", size, size, ^{
      CFRelease(grow());
    });
    speed("ns", "ordered set insert first", size, size, ^{
      NSMutableOrderedSet *const made = [[NSMutableOrderedSet alloc] init];

      for (NSUInteger i = 0; i < n; i++)
          [made insertObject:objects[i] atIndex:0];
      [made release];
    });
    speed("ns", "ordered set look up", size, size, ^{
      for (NSUInteger i = 0; i < n; i++)
          sink = [set indexOfObject:(id)equal_keys[i]];
    });
    speed("ns", "ordered set remove first", size, size, ^{
      NSMutableOrderedSet *const made = [set mutableCopy];

      for (NSUInteger i = 0; i < n; i++)
          [made removeObject:objects[i]];
      [made release];
    });
    speed("ns", "ordered set enumerate", size, size, ^{
      for (id each in set)
          sink = (uintptr_t)each;
    });
    memory("ns", "ordered set", size, make);
    memory("ns", "mutable ordered set", size, grow);
    [set release];
}

static void data(NSUInteger n)
{
    uint8_t *const bytes = calloc(1, n + 1);
    CFIndex const size = (CFIndex)n;
    CFTypeRef (^const make)(void) = ^CFTypeRef {
      return [[NSData alloc] initWithBytes:bytes length:n];
    };
    CFTypeRef (^const grow)(void) = ^CFTypeRef {
      NSMutableData *const made = [[NSMutableData alloc] init];

      for (NSUInteger i = 0; i < n; i++)
          [made appendBytes:bytes length:1];
      return made;
    };
    NSData *const whole = make();
    NSString *const text = [[whole base64EncodedStringWithOptions:0] retain];

    speed("ns", "data create", size, 1, ^{
      CFRelease(make());
    });
    speed("ns", "data append", size, size, ^{
      CFRelease(grow());
    });
    speed("ns", "data to Base64", size, size, ^{
      NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

      sink = [[whole base64EncodedStringWithOptions:0] length];
      [pool drain];
    });
    speed("ns", "data from Base64", size, size, ^{
      [[[NSData alloc] initWithBase64EncodedString:text options:0] release];
    });
    memory("ns", "data", size, make);
    memory("ns", "mutable data", size, grow);
    [text release];
    [whole release];
    free(bytes);
}

/* Every other index, so that no two are in one range. */
static void index_sets(NSUInteger n)
{
    CFIndex const size = (CFIndex)n;
    CFTypeRef (^const grow)(void) = ^CFTypeRef {
      NSMutableIndexSet *const made = [[NSMutableIndexSet alloc] init];

      for (NSUInteger i = 0; i < n; i++)
          [made addIndex:2 * i];
      return made;
    };
    NSMutableIndexSet *const set = (NSMutableIndexSet *)grow();
    CFTypeRef (^const make)(void) = ^CFTypeRef {
      return [[NSIndexSet alloc] initWithIndexSet:set];
    };

    speed("ns", "index set add", size, size, ^{
      CFRelease(grow());
    });
    speed("ns", "index set add first", size, size, ^{
      NSMutableIndexSet *const made = [[NSMutableIndexSet alloc] init];

      for (NSUInteger i = n; i > 0; i--)
          [made addIndex:2 * i];
      [made release];
    });
    speed("ns", "index set remove first", size, size, ^{
      NSMutableIndexSet *const made = [set mutableCopy];

      for (NSUInteger i = 0; i < n; i++)
          [made removeIndex:2 * i];
      [made release];
    });
    speed("ns", "index set look up", size, size, ^{
      for (NSUInteger i = 0; i < n; i++)
          sink = [set containsIndex:2 * i];
    });
    speed("ns", "index set enumerate", size, size, ^{
      [set enumerateIndexesUsingBlock:^(NSUInteger index, BOOL *stop) {
        (void)stop;
        sink = index;
      }];
    });
    speed("ns", "index set copy", size, size, ^{
      CFRelease(make());
    });
    memory("ns", "index set", size, make);
    [set release];
}

/* A path with this many indexes, which begin with 0 and count up. */
static void index_paths(NSUInteger n)
{
    CFIndex const size = (CFIndex)n;
    NSUInteger *const indexes = malloc((n + 1) * sizeof(*indexes));

    for (NSUInteger i = 0; i < n; i++)
        indexes[i] = i;
    CFTypeRef (^const make)(void) = ^CFTypeRef {
      return [[NSIndexPath alloc] initWithIndexes:indexes length:n];
    };
    NSIndexPath *const path = (NSIndexPath *)make(), *const same = (NSIndexPath *)make();

    speed("ns", "index path create", size, size, ^{
      NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

      sink = (uintptr_t)[NSIndexPath indexPathWithIndexes:indexes length:n];
      [pool drain];
    });
    speed("ns", "index path read", size, size, ^{
      for (NSUInteger i = 0; i < n; i++)
          sink = [path indexAtPosition:i];
    });
    speed("ns", "index path compare", size, size, ^{
      sink = (uintptr_t)[path compare:same];
    });
    memory("ns", "index path", size, make);
    [path release];
    [same release];
    free(indexes);
}

static void counted_sets(NSUInteger n)
{
    id const *const objects = (id const *)keys;
    CFIndex const size = (CFIndex)n;
    CFTypeRef (^const grow)(void) = ^CFTypeRef {
      NSCountedSet *const made = [[NSCountedSet alloc] init];

      for (NSUInteger i = 0; i < n; i++)
          [made addObject:objects[i]];
      return made;
    };
    NSCountedSet *const set = (NSCountedSet *)grow();

    speed("ns", "counted set add", size, size, ^{
      CFRelease(grow());
    });
    speed("ns", "counted set look up", size, size, ^{
      for (NSUInteger i = 0; i < n; i++)
          sink = [set countForObject:(id)equal_keys[i]];
    });
    speed("ns", "counted set enumerate", size, size, ^{
      for (id each in set)
          sink = (uintptr_t)each;
    });
    speed("ns", "counted set copy", size, size, ^{
      [[set copy] release];
    });
    memory("ns", "counted set", size, grow);
    [set release];
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    make_keys();
    for (int i = 0; i < SIZES; i++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
        NSUInteger const n = (NSUInteger)sizes[i];

        arrays(n);
        dictionaries(n);
        sets(n);
        ordered_sets(n);
        data(n);
        index_sets(n);
        index_paths(n);
        counted_sets(n);
        [pool drain];
    }
    return 0;
}
