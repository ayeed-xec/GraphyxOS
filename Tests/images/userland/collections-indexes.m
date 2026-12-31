/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Index sets, index paths, the counted set, and the methods of arrays and ordered sets that take an
 * index set. The answers of an index set are compared with those of a table of booleans.
 */

#include "collections.h"

enum { SPACE = 300 };

static NSUInteger next_in(BOOL const *model, NSUInteger from)
{
    for (; from < SPACE; from++) {
        if (model[from])
            return from;
    }
    return NSNotFound;
}

/* The last before `end`. */
static NSUInteger last_in(BOOL const *model, NSUInteger end)
{
    for (end = MIN(end, SPACE); end > 0; end--) {
        if (model[end - 1])
            return end - 1;
    }
    return NSNotFound;
}

static NSUInteger count_in(BOOL const *model, NSUInteger from, NSUInteger end)
{
    NSUInteger count = 0;

    for (; from < end && from < SPACE; from++)
        count += model[from];
    return count;
}

/* Every question, against the table. */
static BOOL same_set(NSIndexSet *set, BOOL const *model, uint32_t *seed)
{
    NSUInteger const count = count_in(model, 0, SPACE);
    NSUInteger const from = random_below(seed, SPACE), length = random_below(seed, SPACE - 1);
    NSUInteger buffer[SPACE], limit = 1 + random_below(seed, 20), filled, wanted = 0;
    NSRange rest = NSMakeRange(from, length);
    __block NSUInteger at = 0, end = SPACE, ranges = 0, seen = 0;
    __block BOOL right = YES;

    right = [set count] == count && [set firstIndex] == next_in(model, 0) &&
            [set lastIndex] == last_in(model, SPACE);
    for (NSUInteger i = 0; i < SPACE; i++)
        right = right && [set containsIndex:i] == model[i];
    for (NSUInteger i = from; i < SPACE && i < from + 5; i++) {
        right = right && [set indexGreaterThanOrEqualToIndex:i] == next_in(model, i) &&
                [set indexGreaterThanIndex:i] == next_in(model, i + 1) &&
                [set indexLessThanIndex:i] == last_in(model, i) &&
                [set indexLessThanOrEqualToIndex:i] == last_in(model, i + 1);
    }
    right =
        right &&
        [set countOfIndexesInRange:NSMakeRange(from, length)] ==
            count_in(model, from, from + length) &&
        [set intersectsIndexesInRange:NSMakeRange(from, length)] ==
            (count_in(model, from, from + length) > 0) &&
        [set containsIndexesInRange:NSMakeRange(from, 3)] == (count_in(model, from, from + 3) == 3);

    [set enumerateIndexesUsingBlock:^(NSUInteger index, BOOL *stop) {
      (void)stop;
      right = right && index == next_in(model, at);
      at = index + 1;
    }];
    right = right && next_in(model, at) == NSNotFound;
    [set enumerateIndexesWithOptions:NSEnumerationReverse
                          usingBlock:^(NSUInteger index, BOOL *stop) {
                            (void)stop;
                            right = right && index == last_in(model, end);
                            end = index;
                          }];
    right = right && last_in(model, end) == NSNotFound;
    [set enumerateIndexesInRange:NSMakeRange(from, length)
                         options:NSEnumerationReverse
                      usingBlock:^(NSUInteger index, BOOL *stop) {
                        (void)stop;
                        right = right && model[index] && index >= from && index < from + length;
                        seen++;
                      }];
    right = right && seen == count_in(model, from, from + length);
    seen = 0;
    [set enumerateRangesUsingBlock:^(NSRange range, BOOL *stop) {
      (void)stop;
      right = right && count_in(model, range.location, NSMaxRange(range)) == range.length &&
              (range.location == 0 || !model[range.location - 1]) &&
              (NSMaxRange(range) == SPACE || !model[NSMaxRange(range)]);
      seen += range.length;
      ranges++;
    }];
    right = right && seen == count;
    [set enumerateRangesWithOptions:NSEnumerationReverse
                         usingBlock:^(NSRange range, BOOL *stop) {
                           (void)range;
                           (void)stop;
                           ranges--;
                         }];
    right = right && ranges == 0;

    filled = [set getIndexes:buffer maxCount:limit inIndexRange:&rest];
    for (NSUInteger i = next_in(model, from); i < from + length && wanted < limit;
         i = next_in(model, i + 1))
        right = right && wanted < filled && buffer[wanted++] == i;
    return right && filled == wanted && NSMaxRange(rest) == from + length &&
           count_in(model, from, rest.location) == filled;
}

static void random_sets(void)
{
    uint32_t seed = 499;

    for (int round = 0; round < 60; round++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
        NSMutableIndexSet *const set = [NSMutableIndexSet indexSet];
        BOOL model[SPACE] = {NO};
        BOOL right = YES;

        for (int step = 0; step < 60; step++) {
            NSUInteger const from = random_below(&seed, SPACE - 40);
            NSUInteger const length = random_below(&seed, round % 2 == 0 ? 3 : 40);
            NSRange const range = NSMakeRange(from, length);
            uint32_t const kind = random_below(&seed, 9);

            if (kind < 3) {
                [set addIndexesInRange:range];
                memset(model + from, YES, length);
            }
            else if (kind < 5) {
                [set removeIndexesInRange:range];
                memset(model + from, NO, length);
            }
            else if (kind < 7) {
                NSMutableIndexSet *const other = [NSMutableIndexSet indexSet];

                for (uint32_t n = random_below(&seed, 30); n > 0; n--)
                    [other addIndex:random_below(&seed, SPACE)];
                if (kind == 5)
                    [set addIndexes:other];
                else
                    [set removeIndexes:other];
                for (NSUInteger i = 0; i < SPACE; i++) {
                    if ([other containsIndex:i])
                        model[i] = kind == 5;
                }
                right = right && [set containsIndexes:other] == (kind == 5 || [other count] == 0);
            }
            else if (kind == 7 && length <= from) {
                [set shiftIndexesStartingAtIndex:from by:-(NSInteger)length];
                memmove(model + from - length, model + from, SPACE - from);
                memset(model + SPACE - length, NO, length);
            }
            else if ([set count] == 0 || [set lastIndex] + length < SPACE) {
                [set shiftIndexesStartingAtIndex:from by:(NSInteger)length];
                memmove(model + from + length, model + from, SPACE - from - length);
                memset(model + from, NO, length);
            }
            right = right && same_set(set, model, &seed);
        }
        CHECK(right);
        NSIndexSet *const copy = [[set copy] autorelease];
        NSMutableIndexSet *const changed = [[set mutableCopy] autorelease];
        CHECK([copy isEqual:set] && [set isEqual:copy] && [copy hash] == [set hash]);
        CHECK(object_getClass(copy) == [NSIndexSet class] && same_set(copy, model, &seed));
        [changed addIndex:SPACE];
        CHECK(![changed isEqual:set] && ![set containsIndex:SPACE]);
        [set removeAllIndexes];
        CHECK([set count] == 0 && same_set(copy, model, &seed));
        [pool drain];
    }
}

static NSIndexSet *indexes(NSUInteger first, ...)
{
    NSMutableIndexSet *const set = [NSMutableIndexSet indexSet];
    va_list rest;

    va_start(rest, first);
    for (NSUInteger index = first; index != NSNotFound; index = va_arg(rest, NSUInteger))
        [set addIndex:index];
    va_end(rest);
    return set;
}
#define INDEXES(...) indexes(__VA_ARGS__, (NSUInteger)NSNotFound)

/* At each end of many ranges, and then both by turns: minutes if every change moved them all. */
static void scattered_indexes(void)
{
    enum { MANY = 300000 };
    NSMutableIndexSet *const set = [NSMutableIndexSet indexSet];
    BOOL right = YES;

    for (NSUInteger i = MANY; i > 0; i--)
        [set addIndex:2 * i];
    CHECK([set count] == MANY && [set firstIndex] == 2 && [set lastIndex] == 2ul * MANY);
    for (NSUInteger i = 1; i <= MANY; i++) {
        right = right && [set firstIndex] == 2 * i;
        [set removeIndex:2 * i];
    }
    CHECK(right && [set count] == 0);
    for (NSUInteger i = 0; i < MANY / 2; i++) {
        [set addIndex:2ul * MANY + 2 * i];
        [set addIndex:2ul * MANY - 2 - 2 * i];
    }
    CHECK([set count] == MANY && [set firstIndex] == MANY && [set lastIndex] == 3ul * MANY - 2);
    for (NSUInteger i = 0; i < MANY; i++)
        right = right && [set containsIndex:MANY + 2 * i] && ![set containsIndex:MANY + 2 * i + 1];
    for (NSUInteger i = 0; i < MANY / 2; i++) {
        right = right && [set firstIndex] == MANY + 2 * i;
        [set removeIndex:[set firstIndex]];
        [set removeIndex:[set lastIndex]];
    }
    CHECK(right && [set count] == 0);
}

static void index_sets(void)
{
    NSUInteger const last = NSNotFound - 1;
    NSIndexSet *const none = [NSIndexSet indexSet];
    NSIndexSet *const all = [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, NSNotFound)];
    NSMutableIndexSet *const mutable = [NSMutableIndexSet indexSetWithIndex:5];
    __block NSUInteger calls = 0;

    CHECK([none count] == 0 && [none firstIndex] == NSNotFound && [none lastIndex] == NSNotFound);
    CHECK([NSIndexSet indexSet] == none && [none copy] == none);
    CHECK([[NSIndexSet indexSetWithIndex:3] isEqual:[NSMutableIndexSet indexSetWithIndex:3]]);
    CHECK([all count] == NSNotFound && [all lastIndex] == last && [all containsIndex:last]);
    CHECK([all indexGreaterThanIndex:last] == NSNotFound && ![all containsIndex:NSNotFound]);
    CHECK([all indexGreaterThanIndex:NSUIntegerMax] == NSNotFound);
    CHECK([all indexLessThanIndex:0] == NSNotFound && [all indexLessThanIndex:NSNotFound] == last);
    CHECK([all countOfIndexesInRange:NSMakeRange(10, NSUIntegerMax)] == NSNotFound - 10);
    CHECK(![all containsIndexesInRange:NSMakeRange(4, 0)]);
    CHECK([all containsIndexes:none] && ![none containsIndexes:all]);

    /* A block that changes the set goes on with what is then in it. */
    [mutable addIndexesInRange:NSMakeRange(0, 20)];
    [mutable enumerateIndexesUsingBlock:^(NSUInteger index, BOOL *stop) {
      (void)stop;
      calls++;
      [mutable removeIndex:index + 1];
    }];
    CHECK(calls == 10 && [mutable count] == 10);
    calls = 0;
    [mutable enumerateIndexesWithOptions:NSEnumerationReverse
                              usingBlock:^(NSUInteger index, BOOL *stop) {
                                (void)index;
                                (void)stop;
                                calls++;
                                [mutable removeAllIndexes];
                              }];
    CHECK(calls == 1);

    /* Each index once, on any thread. */
    enum { MANY = 5000 };
    _Atomic int *const times = calloc(MANY, sizeof(*times));
    NSIndexSet *const many = [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, MANY)];
    int wrong = 0;
    [many enumerateIndexesWithOptions:NSEnumerationConcurrent
                           usingBlock:^(NSUInteger index, BOOL *stop) {
                             (void)stop;
                             atomic_fetch_add(&times[index], 1);
                           }];
    for (int i = 0; i < MANY; i++)
        wrong += times[i] != 1;
    free(times);
    CHECK(wrong == 0);
    CHECK([[many indexesWithOptions:NSEnumerationConcurrent
                        passingTest:^BOOL(NSUInteger index, BOOL *stop) {
                          (void)stop;
                          return index % 3 == 0;
                        }] count] == MANY / 3 + 1);
    CHECK([many indexWithOptions:NSEnumerationConcurrent | NSEnumerationReverse
                     passingTest:^BOOL(NSUInteger index, BOOL *stop) {
                       (void)stop;
                       return index < 100;
                     }] == 99);
    CHECK([many indexPassingTest:^BOOL(NSUInteger index, BOOL *stop) {
            *stop = index == 7;
            return NO;
          }] == NSNotFound);

    /* assumed */
    CHECK(same_text(without_addresses([INDEXES(1ul, 2ul, 3ul, 9ul) description]),
                    @"<NSMutableIndexSet: %p>[number of indexes: 4 (in 2 ranges), indexes: "
                    @"(1-3 9)]"));
    CHECK(same_text(without_addresses([none description]), @"<NSIndexSet: %p>(no indexes)"));

    CHECK([raised(^{
      [mutable addIndex:NSNotFound];
    }) hasPrefix:@"NSRangeException: *** -[NSMutableIndexSet addIndex:]: "]);
    CHECK([raised(^{
      [mutable addIndexesInRange:NSMakeRange(5, NSUIntegerMax)];
    }) hasPrefix:@"NSRangeException: "]);
    CHECK([raised(^{
      (void)[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(last, 2)];
    }) hasPrefix:@"NSRangeException: "]);
    CHECK([raised(^{
      [mutable shiftIndexesStartingAtIndex:3 by:-4];
    }) hasPrefix:@"NSRangeException: "]);
    CHECK([raised(^{
      [mutable shiftIndexesStartingAtIndex:3 by:NSIntegerMin];
    }) hasPrefix:@"NSRangeException: "]);
    CHECK([raised(^{
      [mutable addIndex:last];
      [mutable shiftIndexesStartingAtIndex:3 by:1];
    }) hasPrefix:@"NSRangeException: "]);
    CHECK([raised(^{
      [mutable enumerateIndexesUsingBlock:(id _Nonnull)nil];
    }) hasPrefix:@"NSInvalidArgumentException: "]);
}

/* ---- Index paths ---- */

static void index_paths(void)
{
    static NSUInteger const values[] = {0,
                                        1,
                                        (1ul << 14) - 1,
                                        1ul << 14,
                                        (1ul << 19) - 1,
                                        1ul << 19,
                                        (1ul << 28) - 1,
                                        1ul << 28,
                                        (1ul << 57) - 1,
                                        1ul << 57,
                                        NSNotFound,
                                        NSUIntegerMax};
    uint32_t seed = 4;
    BOOL right = YES;

    for (int round = 0; round < 3000; round++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
        NSUInteger list[2][8], lengths[2], out[8];
        NSIndexPath *paths[2];
        NSComparisonResult order = NSOrderedSame;

        for (int p = 0; p < 2; p++) {
            lengths[p] = random_below(&seed, 7);
            for (NSUInteger i = 0; i < 8; i++)
                list[p][i] = p == 1 && random_below(&seed, 3) > 0
                                 ? list[0][i]
                                 : values[random_below(&seed, COUNT_OF(values))];
            paths[p] = [NSIndexPath indexPathWithIndexes:list[p] length:lengths[p]];
        }
        for (NSUInteger i = 0; order == NSOrderedSame && i < 7; i++) {
            if (i == lengths[0] || i == lengths[1]) {
                order = lengths[0] == lengths[1]  ? NSOrderedSame
                        : lengths[0] < lengths[1] ? NSOrderedAscending
                                                  : NSOrderedDescending;
                break;
            }
            if (list[0][i] != list[1][i])
                order = list[0][i] < list[1][i] ? NSOrderedAscending : NSOrderedDescending;
        }
        right = right && [paths[0] compare:paths[1]] == order &&
                [paths[1] compare:paths[0]] == -order &&
                [paths[0] isEqual:paths[1]] == (order == NSOrderedSame) &&
                (order != NSOrderedSame || [paths[0] hash] == [paths[1] hash]) &&
                [paths[0] length] == lengths[0] && [[paths[0] copy] autorelease] == paths[0] &&
                object_getClass(paths[0]) == [NSIndexPath class];
        [paths[0] getIndexes:out range:NSMakeRange(0, lengths[0])];
        right = right && memcmp(out, list[0], lengths[0] * sizeof(NSUInteger)) == 0 &&
                [paths[0] indexAtPosition:lengths[0]] == NSNotFound &&
                (lengths[0] == 0 || [paths[0] indexAtPosition:0] == list[0][0]);
        NSIndexPath *const longer = [paths[0] indexPathByAddingIndex:list[0][lengths[0]]];
        right = right &&
                [longer isEqual:[NSIndexPath indexPathWithIndexes:list[0] length:lengths[0] + 1]] &&
                [[longer indexPathByRemovingLastIndex] isEqual:paths[0]];
        /* Also when the first is let go of. */
        NSIndexPath *const own = [[NSIndexPath alloc] initWithIndexes:list[0] length:lengths[0]];
        right = right && [own isEqual:paths[0]];
        [own release];
        [pool drain];
    }
    CHECK(right);

    NSIndexPath *const path = [NSIndexPath indexPathWithIndexes:(NSUInteger[]){1, 4} length:2];
    CHECK([[NSIndexPath indexPathWithIndex:2] hash] == 526); /* measured */
    CHECK(same_text(without_addresses([path description]),
                    @"<NSIndexPath: %p> {length = 2, path = 1 - 4}"));
    CHECK([[[[NSIndexPath alloc] init] autorelease] length] == 0);
    CHECK([[[[[NSIndexPath alloc] init] autorelease] indexPathByRemovingLastIndex] length] == 0);
    CHECK([[NSDictionary dictionaryWithObject:@"x" forKey:path]
              objectForKey:[[NSIndexPath indexPathWithIndex:1] indexPathByAddingIndex:4]] != nil);
    CHECK([raised(^{
      NSUInteger two[2];
      [path getIndexes:two range:NSMakeRange(1, 2)];
    }) hasPrefix:@"NSRangeException: "]);
    CHECK([raised(^{
      (void)[path compare:(id _Nonnull)nil];
    }) hasPrefix:@"NSInvalidArgumentException: "]);
    CHECK([raised(^{
      (void)[NSIndexPath indexPathWithIndexes:NULL length:3];
    }) hasPrefix:@"NSInvalidArgumentException: "]);
    CHECK([raised(^{
      (void)[NSIndexPath indexPathWithIndexes:(NSUInteger[]){1} length:NSUIntegerMax / 4];
    }) hasPrefix:@"NSMallocException: "]);
}

/* ---- The counted set ---- */

static void counted_sets(void)
{
    enum { VALUES = 40 };
    uint32_t seed = 17;
    long const before = living;

    for (int round = 0; round < 20; round++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
        NSCountedSet *const set = [[NSCountedSet alloc] init];
        NSUInteger model[VALUES] = {0};
        NSUInteger different = 0, seen = 0;
        BOOL right = YES;

        for (int step = 0; step < 400; step++) {
            uint32_t const value = random_below(&seed, VALUES);

            if (random_below(&seed, 5) < 3) {
                [set addObject:[Item item:value]];
                model[value]++;
            }
            else {
                [set removeObject:[Item item:value]];
                model[value] -= model[value] > 0;
            }
        }
        for (uint32_t value = 0; value < VALUES; value++) {
            different += model[value] > 0;
            right = right && [set countForObject:[Item item:value]] == model[value] &&
                    [set containsObject:[Item item:value]] == (model[value] > 0) &&
                    CFSetContainsValue((CFSetRef)set, [Item item:value]) == (model[value] > 0);
        }
        for (Item *item in set)
            seen += model[item->_value] > 0;
        CHECK(right && [set count] == different && seen == different &&
              [[set allObjects] count] == different &&
              CFSetGetCount((CFSetRef)set) == (CFIndex)different);
        NSCountedSet *const copy = [[set copy] autorelease];
        CHECK([copy isEqual:set] && object_getClass(copy) == [NSCountedSet class]);
        for (Item *item in set)
            CHECK([copy member:item] == item);
        CHECK([[NSSet setWithSet:set] isEqualToSet:set]);
        [copy addObject:[Item item:VALUES]];
        CHECK(![copy isEqual:set]);
        [copy minusSet:set];
        CHECK([copy count] > 0 && [set count] == different);
        [copy intersectSet:[NSSet setWithObject:[Item item:VALUES]]];
        CHECK([copy count] == 1);
        [set removeAllObjects];
        CHECK([set count] == 0 && [set anyObject] == nil);
        [set release];
        [pool drain];
    }
    CHECK(living == before);

    NSCountedSet *const set = [NSCountedSet setWithObjects:@"a", @"b", @"a", nil];
    CHECK([set countForObject:@"a"] == 2 && [set countForObject:@"b"] == 1);
    CHECK([[[[NSCountedSet alloc] initWithArray:@[ @"a", @"a" ]] autorelease]
              countForObject:@"a"] == 2);
    CHECK([[[[NSCountedSet alloc] initWithSet:[NSSet setWithObject:@"a"]] autorelease]
              countForObject:@"a"] == 1);
    [set unionSet:[NSSet setWithObjects:@"a", @"c", nil]];
    CHECK([set countForObject:@"a"] == 3 && [set countForObject:@"c"] == 1);
    [set minusSet:[NSSet setWithObject:@"a"]];
    CHECK([set countForObject:@"a"] == 2);
    CHECK([raised(^{
      [set addObject:(id _Nonnull)nil];
    }) hasPrefix:@"NSInvalidArgumentException: "]);
    CHECK([set countForObject:(id _Nonnull)nil] == 0);
    for (int i = 0; i < 100000; i++)
        [set addObject:@"b"];
    CHECK([set countForObject:@"b"] == 100001);
}

/* ---- Collections ---- */

static NSMutableArray *numbers(Class cls, NSUInteger count)
{
    NSMutableArray *const array = [[[cls alloc] init] autorelease];

    for (NSUInteger i = 0; i < count; i++)
        [array addObject:[NSNumber numberWithUnsignedInteger:i]];
    return array;
}

/* With few indexes and with many, which go two ways, on each class. */
static void index_methods(Class cls, NSUInteger count, NSUInteger every)
{
    BOOL const ordered = [cls isSubclassOfClass:[NSMutableOrderedSet class]];
    NSMutableArray *const array = numbers(cls, count);
    NSMutableArray *const plain = numbers([NSMutableArray class], count);
    NSMutableIndexSet *const some = [NSMutableIndexSet indexSet];
    NSMutableArray *const others = [NSMutableArray array];
    NSMutableArray *const picked = [NSMutableArray array];
    NSUInteger next = 0;

    for (NSUInteger i = 0; i < count; i += every) {
        [some addIndex:i];
        [picked addObject:[NSNumber numberWithUnsignedInteger:i]];
        [others addObject:[NSString stringWithFormat:@"%lu", (unsigned long)i]];
    }
    CHECK([[array objectsAtIndexes:some] isEqual:picked]);
    CHECK([[array indexesOfObjectsPassingTest:^BOOL(id object, NSUInteger index, BOOL *stop) {
      (void)stop;
      return [object unsignedIntegerValue] == index && index % every == 0;
    }] isEqual:some]);
    CHECK([[array indexesOfObjectsWithOptions:NSEnumerationConcurrent
                                  passingTest:^BOOL(id object, NSUInteger index, BOOL *stop) {
                                    (void)index;
                                    (void)stop;
                                    return [object unsignedIntegerValue] % every == 0;
                                  }] isEqual:some]);
    CHECK([array indexOfObjectAtIndexes:some
                                options:NSEnumerationReverse
                            passingTest:^BOOL(id object, NSUInteger index, BOOL *stop) {
                              (void)index;
                              (void)stop;
                              return [object unsignedIntegerValue] < 2 * every;
                            }] == every);
    CHECK([[array indexesOfObjectsAtIndexes:some
                                    options:0
                                passingTest:^BOOL(id object, NSUInteger index, BOOL *stop) {
                                  (void)object;
                                  (void)stop;
                                  return index > 0;
                                }] count] == [some count] - 1);

    [array insertObjects:others atIndexes:some];
    CHECK([array count] == count + [some count]);
    CHECK([[array objectsAtIndexes:some] isEqual:others]);
    [array removeObjectsAtIndexes:some];
    CHECK([array isEqual:ordered ? (id)[NSOrderedSet orderedSetWithArray:plain] : plain]);
    [array replaceObjectsAtIndexes:some withObjects:others];
    CHECK([[array objectsAtIndexes:some] isEqual:others] && [array count] == count);
    [array removeObjectsAtIndexes:some];
    for (NSUInteger i = 0; i < count; i++) {
        if (i % every != 0)
            next += [[array objectAtIndex:next] unsignedIntegerValue] == i;
    }
    CHECK(next == count - [some count] && [array count] == next);

    CHECK([raised(^{
      [array removeObjectsAtIndexes:[NSIndexSet indexSetWithIndex:count]];
    }) hasPrefix:@"NSRangeException: "]);
    CHECK([raised(^{
      [array insertObjects:@[ @"x" ] atIndexes:[NSIndexSet indexSetWithIndex:count + 1]];
    }) hasPrefix:@"NSRangeException: "]);
    CHECK([raised(^{
      [array insertObjects:@[ @"x", @"y" ] atIndexes:[NSIndexSet indexSetWithIndex:0]];
    }) hasPrefix:@"NSInvalidArgumentException: "]);
    CHECK([raised(^{
      [array replaceObjectsAtIndexes:some withObjects:@[]];
    }) hasPrefix:@"NSInvalidArgumentException: "]);
    CHECK([array count] == next);
}

static void collections_with_indexes(void)
{
    Class const classes[] = {[NSMutableArray class],
                             [ProbeMutableArray class],
                             [NSMutableOrderedSet class],
                             [ProbeMutableOrderedSet class]};

    for (size_t i = 0; i < COUNT_OF(classes); i++) {
        index_methods(classes[i], 12, 4);
        index_methods(classes[i], 300, 3);
        index_methods(classes[i], 300, 1);
    }
    /* One pass, not one for each index: that would take minutes. */
    index_methods([NSMutableArray class], 200000, 2);
    index_methods([NSMutableOrderedSet class], 100000, 2);

    NSMutableOrderedSet *const set = [NSMutableOrderedSet orderedSetWithArray:@[ @0, @1, @2, @3 ]];
    [set moveObjectsAtIndexes:INDEXES(0ul, 2ul) toIndex:2];
    CHECK([[set array] isEqual:@[ @1, @3, @0, @2 ]]);
    CHECK([raised(^{
      [set moveObjectsAtIndexes:INDEXES(0ul, 2ul) toIndex:3];
    }) hasPrefix:@"NSRangeException: "]);
    CHECK([set count] == 4);
    [set insertObjects:@[ @"a", @3, @"b" ] atIndexes:INDEXES(0ul, 2ul, 3ul)];
    CHECK([set count] == 6 && [set indexOfObject:@"a"] == 0 && [set indexOfObject:@"b"] == 2);

    /* Many, with one that is there and one that comes twice: still in one pass. */
    enum { MANY = 100000 };
    NSMutableArray *const others = numbers([NSMutableArray class], MANY);
    NSMutableOrderedSet *const big = [NSMutableOrderedSet orderedSetWithArray:@[ @"x", @5, @"y" ]];
    [others replaceObjectAtIndex:9 withObject:@8];
    [big insertObjects:others
             atIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(1, MANY)]];
    [others removeObjectAtIndex:9];
    [others removeObjectAtIndex:5];
    [others insertObject:@"x" atIndex:0];
    [others addObjectsFromArray:@[ @5, @"y" ]];
    CHECK([[big array] isEqual:others]);
}

/* ---- Errors ---- */

/* An error of a program, with a text of its own. */
@interface ProbeError : NSError
@end
@implementation ProbeError
- (NSString *)localizedFailureReason
{
    return @"its own reason";
}
@end

/* The CF functions with an NSError. */
static void errors_in_cf(Class cls, NSString *reason)
{
    NSError *const error = [[cls alloc] initWithDomain:@"Domain"
                                                  code:-9
                                              userInfo:@{NSLocalizedFailureReasonErrorKey : @"r"}];
    CFErrorRef const cf = (CFErrorRef)error;
    CFDictionaryRef const info = CFErrorCopyUserInfo(cf);
    CFStringRef const why = CFErrorCopyFailureReason(cf), what = CFErrorCopyDescription(cf);
    CFStringRef const advice = CFErrorCopyRecoverySuggestion(cf);

    CHECK(CFGetTypeID(cf) == CFErrorGetTypeID() && CFErrorGetCode(cf) == -9);
    CHECK(CFEqual(CFErrorGetDomain(cf), CFSTR("Domain")));
    CHECK([(NSDictionary *)info isEqual:[error userInfo]]);
    CHECK([(NSString *)why isEqualToString:reason]);
    CHECK([(NSString *)what isEqualToString:[error localizedDescription]] && advice == NULL);
    [error release];
    /* A copy is the caller's, also when the error is gone. */
    CHECK(CFDictionaryGetCount(info) == 1);
    CFRelease(info);
    CFRelease(why);
    CFRelease(what);
}

static void cf_errors(void)
{
    CFStringRef const keys[] = {kCFErrorLocalizedFailureReasonKey};
    CFStringRef const values[] = {CFSTR("because")};
    CFErrorRef const cf = CFErrorCreateWithUserInfoKeysAndValues(
        NULL, CFSTR("Domain"), 7, (const void *const *)keys, (const void *const *)values, 1);
    CFErrorRef const plain = CFErrorCreate(NULL, kCFErrorDomainPOSIX, 2, NULL);
    NSError *const error = (NSError *)cf;
    NSError *const same =
        [NSError errorWithDomain:@"Domain"
                            code:7
                        userInfo:@{NSLocalizedFailureReasonErrorKey : @"because"}];

    CHECK(strcmp(object_getClassName(error), "__NSCFError") == 0); /* measured */
    CHECK([error isKindOfClass:[NSError class]]);
    CHECK([[error domain] isEqual:@"Domain"] && [error code] == 7);
    CHECK([[error localizedFailureReason] isEqual:@"because"]);
    CHECK([[error userInfo] isEqual:[same userInfo]]);
    CHECK([error isEqual:same] && [same isEqual:error] && [error hash] == [same hash]);
    CHECK(CFEqual(cf, same) && CFEqual(same, cf) && CFHash(cf) == CFHash(same));
    CHECK([[error description] isEqual:[same description]]);
    CHECK([[error localizedDescription] isEqual:[same localizedDescription]]);
    CHECK([error copy] == error);
    CFRelease(cf);
    CHECK([[(NSError *)plain userInfo] count] == 0);
    CHECK([[(NSError *)plain localizedDescription]
        isEqual:[[NSError errorWithDomain:NSPOSIXErrorDomain code:2
                                 userInfo:nil] localizedDescription]]);
    CHECK([[[[object_getClass((id)plain) alloc] initWithDomain:@"D" code:1
                                                      userInfo:nil] autorelease] code] == 1);
    CHECK([(NSError *)plain retainCount] == 1);
    CFRelease(cf);
    CFRelease(plain);
}

struct tally index_checks(void)
{
    random_sets();
    index_sets();
    scattered_indexes();
    index_paths();
    counted_sets();
    collections_with_indexes();
    cf_errors();
    errors_in_cf([NSError class], @"r");
    errors_in_cf([ProbeError class], @"its own reason");
    return (struct tally){checks, failures};
}
