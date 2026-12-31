/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A program's own code in the middle of a method: a comparison, a copy, a block or a -dealloc that
 * changes the collection or raises, and subclasses that a method reaches back into. An exception is
 * a good end; a use of an object that is gone is not, and the second run of this program, with
 * MallocScribble, makes that a crash.
 */

#include "collections.h"

static NSMutableArray *items(Class cls, NSUInteger count)
{
    NSMutableArray *const array = [[[cls alloc] initWithCapacity:count] autorelease];
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

    /* The array has the only reference to each. */
    for (NSUInteger i = 0; i < count; i++)
        [array addObject:[Item item:(long)(i * 7 % count)]];
    [pool drain];
    return array;
}

static CFComparisonResult by_value_function(const void *a, const void *b, void *context)
{
    (void)context;
    return (CFComparisonResult)[(Item *)a compare:(Item *)b];
}

static BOOL is_mutation(NSString *text)
{
    return [text hasPrefix:@"NSGenericException: *** Collection <"] &&
           [text hasSuffix:@"> was mutated while being enumerated."];
}

/* ---- Arrays ---- */

typedef void (^Change)(void);

static void sort_array(NSMutableArray *array, NSArray *same, Change change)
{
    (void)same;
    [array sortUsingComparator:^NSComparisonResult(Item *a, Item *b) {
      NSComparisonResult const order = [a compare:b];

      change();
      return order;
    }];
}

static void sorted_array(NSMutableArray *array, NSArray *same, Change change)
{
    (void)same;
    (void)[array sortedArrayUsingComparator:^NSComparisonResult(Item *a, Item *b) {
      NSComparisonResult const order = [a compare:b];

      change();
      return order;
    }];
}

/* The others ask the items if they are equal. */
static void find_item(NSMutableArray *array, NSArray *same, Change change)
{
    (void)same;
    on_equal = ^(Item *item) {
      (void)item;
      change();
    };
    (void)[array indexOfObject:[Item item:-1]];
}

static void remove_item(NSMutableArray *array, NSArray *same, Change change)
{
    (void)same;
    on_equal = ^(Item *item) {
      (void)item;
      change();
    };
    [array removeObject:[Item item:-1]];
}

static void compare_array(NSMutableArray *array, NSArray *same, Change change)
{
    on_equal = ^(Item *item) {
      (void)item;
      change();
    };
    (void)[array isEqualToArray:same];
}

static void compare_with_array(NSMutableArray *array, NSArray *same, Change change)
{
    on_equal = ^(Item *item) {
      (void)item;
      change();
    };
    (void)[same isEqualToArray:array];
}

static void comparing_arrays(void)
{
    static NSUInteger const counts[] = {5, 20, 100, 5000};
    static struct {
        const char *name;
        void (*work)(NSMutableArray *array, NSArray *same, Change change);
    } const rows[] = {
        {"sort", sort_array},     {"sorted", sorted_array},
        {"index", find_item},     {"remove", remove_item},
        {"equal", compare_array}, {"equal the other way", compare_with_array},
    };

    for (size_t c = 0; c < COUNT_OF(counts); c++) {
        NSUInteger const count = counts[c];
        NSArray *const same = [NSArray arrayWithArray:items([NSMutableArray class], count)];

        for (size_t i = 0; i < COUNT_OF(rows); i++) {
            for (int which = 0; which < 3; which++) {
                NSMutableArray *const array = items([NSMutableArray class], count);
                NSString *const text = raised(^{
                  rows[i].work(array, same, ^{
                    if (which == 0 && [array count] > 0)
                        [array removeAllObjects];
                    else if (which == 1 && [array count] > 0)
                        [array removeLastObject];
                    else if (which == 2 && [array count] < 3 * count)
                        [array addObjectsFromArray:same];
                  });
                });

                on_equal = nil;
                CHECK(is_mutation(text));
                if (!is_mutation(text))
                    printf("%s, %d, %lu: %s\n", rows[i].name, which, (unsigned long)count,
                           [text UTF8String]);
            }
        }
    }
}

/* The base class changes a subclass one object at a time, which may let go of the last reference to
   one that is still to come. */
static void changing_subclasses(void)
{
    NSMutableArray *const array = items([ProbeMutableArray class], 30);
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    CFArraySortValues((CFMutableArrayRef)array, CFRangeMake(0, 30), by_value_function, NULL);
    [pool drain];
    for (NSUInteger i = 0; i < 30; i++)
        CHECK(((Item *)[array objectAtIndex:i])->_value == (long)i);

    pool = [[NSAutoreleasePool alloc] init];
    [array replaceObjectsInRange:NSMakeRange(1, 20)
            withObjectsFromArray:array
                           range:NSMakeRange(0, 20)];
    [pool drain];
    CHECK([array count] == 30 && ((Item *)[array objectAtIndex:20])->_value == 19);

    pool = [[NSAutoreleasePool alloc] init];
    [array exchangeObjectAtIndex:0 withObjectAtIndex:29];
    CHECK([raised(^{
      [array exchangeObjectAtIndex:0 withObjectAtIndex:99];
    }) hasPrefix:@"NSRangeException"]);
    [pool drain];
    CHECK(((Item *)[array objectAtIndex:0])->_value == 29);
}

/* ---- Making objects ---- */

/* An initializer that calls the other one, as designated initializers of a program do. */
#define EACH_CALLS_THE_OTHER(Name, Base)                                                           \
    @interface Name : Base {                                                                       \
        NSUInteger _capacity;                                                                      \
    }                                                                                              \
    @end                                                                                           \
    @implementation Name                                                                           \
    -(instancetype)init                                                                            \
    {                                                                                              \
        return [self initWithCapacity:7];                                                          \
    }                                                                                              \
    -(instancetype)initWithCapacity : (NSUInteger)capacity                                         \
    {                                                                                              \
        if ((self = [super initWithCapacity:capacity]) != nil)                                     \
            _capacity = capacity;                                                                  \
        return self;                                                                               \
    }                                                                                              \
    -(NSUInteger)count                                                                             \
    {                                                                                              \
        return _capacity;                                                                          \
    }                                                                                              \
    @end

EACH_CALLS_THE_OTHER(CapacityArray, NSMutableArray)
EACH_CALLS_THE_OTHER(CapacityDictionary, NSMutableDictionary)
EACH_CALLS_THE_OTHER(CapacitySet, NSMutableSet)
EACH_CALLS_THE_OTHER(CapacityOrderedSet, NSMutableOrderedSet)

@interface BareArray : NSArray
@end
@implementation BareArray
@end
@interface BareDictionary : NSDictionary
@end
@implementation BareDictionary
@end
@interface BareSet : NSSet
@end
@implementation BareSet
@end
@interface BareOrderedSet : NSOrderedSet
@end
@implementation BareOrderedSet
@end

static void making(void)
{
    NSArray *const three = @[ @"a", @"b", @"c" ];
    CFArrayRef const cf = CFArrayCreate(NULL, NULL, 0, &kCFTypeArrayCallBacks);
    CFDictionaryRef const cf_dictionary = CFDictionaryCreate(
        NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFSetRef const cf_set = CFSetCreate(NULL, NULL, 0, &kCFTypeSetCallBacks);

    CHECK([[[[CapacityArray alloc] init] autorelease] count] == 7);
    CHECK([[[[CapacityDictionary alloc] init] autorelease] count] == 7);
    CHECK([[[[CapacitySet alloc] init] autorelease] count] == 7);
    CHECK([[[[CapacityOrderedSet alloc] init] autorelease] count] == 7);

    /* The class of an object, which may be a hidden one, makes others like it. */
    NSArray *const arrays[] = {
        @[],
        @[ @1 ],
        three,
        [[three mutableCopy] autorelease],
        [NSMutableArray array],
        (NSArray *)cf
    };
    for (size_t i = 0; i < COUNT_OF(arrays); i++) {
        Class const cls = [arrays[i] class];

        CHECK([[cls array] count] == 0);
        CHECK([[[[cls alloc] init] autorelease] count] == 0);
        CHECK([[cls arrayWithArray:three] isEqual:three]);
        CHECK([[cls arrayWithObject:@"z"] isEqual:@[ @"z" ]]);
        if ([arrays[i] isKindOfClass:[NSMutableArray class]]) {
            NSMutableArray *const made = [cls array];

            [made addObjectsFromArray:three];
            CHECK([made isEqual:three]);
            CHECK([[cls arrayWithCapacity:4] count] == 0);
        }
    }
    NSDictionary *const two = @{@"a" : @1, @"b" : @2};
    NSDictionary *const dictionaries[] = {
        @{},
        @{@1 : @2},
        two,
        [[two mutableCopy] autorelease],
        [NSMutableDictionary dictionary],
        (NSDictionary *)cf_dictionary
    };
    for (size_t i = 0; i < COUNT_OF(dictionaries); i++) {
        Class const cls = [dictionaries[i] class];

        CHECK([[cls dictionary] count] == 0);
        CHECK([[cls dictionaryWithDictionary:two] isEqual:two]);
        CHECK([[cls dictionaryWithObject:@1 forKey:@"k"] isEqual:@{@"k" : @1}]);
        if ([dictionaries[i] isKindOfClass:[NSMutableDictionary class]]) {
            NSMutableDictionary *const made = [cls dictionary];

            [made addEntriesFromDictionary:two];
            CHECK([made isEqual:two]);
        }
    }
    NSSet *const pair = [NSSet setWithObjects:@"a", @"b", nil];
    NSSet *const sets[] = {
        [NSSet set],
        [NSSet setWithObject:@1],
        pair,
        [[pair mutableCopy] autorelease],
        [NSMutableSet set],
        (NSSet *)cf_set
    };
    for (size_t i = 0; i < COUNT_OF(sets); i++) {
        Class const cls = [sets[i] class];

        CHECK([[cls set] count] == 0);
        CHECK([[cls setWithSet:pair] isEqual:pair]);
        CHECK([[cls setWithObject:@1] isEqual:[NSSet setWithObject:@1]]);
        if ([sets[i] isKindOfClass:[NSMutableSet class]]) {
            NSMutableSet *const made = [cls set];

            [made unionSet:pair];
            CHECK([made isEqual:pair]);
        }
    }
    NSOrderedSet *const ordered = [NSOrderedSet orderedSetWithArray:three];
    NSOrderedSet *const ordered_sets[] = {
        [NSOrderedSet orderedSet], ordered, [[ordered mutableCopy] autorelease]};
    for (size_t i = 0; i < COUNT_OF(ordered_sets); i++) {
        Class const cls = [ordered_sets[i] class];

        CHECK([[cls orderedSet] count] == 0);
        CHECK([[cls orderedSetWithArray:three] isEqual:ordered]);
        if ([ordered_sets[i] isKindOfClass:[NSMutableOrderedSet class]]) {
            NSMutableOrderedSet *const made = [cls orderedSet];

            [made addObjectsFromArray:three];
            CHECK([made isEqual:ordered]);
        }
    }
    CFRelease(cf);
    CFRelease(cf_dictionary);
    CFRelease(cf_set);

    id const list[] = {@"a"};
    id const *const one = list;
    CHECK_RAISES(
        "NSInvalidArgumentException: *** initialization method -initWithObjects:count: cannot be "
        "sent to an abstract object of class BareArray: Create a concrete instance!",
        (void)[[BareArray alloc] initWithObjects:one count:1]);
    CHECK_RAISES(
        "NSInvalidArgumentException: *** initialization method -initWithObjects:forKeys:count: "
        "cannot be sent to an abstract object of class BareDictionary: Create a concrete "
        "instance!",
        (void)[[BareDictionary alloc] initWithObjects:one
                                              forKeys:(id<NSCopying> const *)one
                                                count:1]);
    CHECK_RAISES(
        "NSInvalidArgumentException: *** initialization method -initWithObjects:count: cannot be "
        "sent to an abstract object of class BareSet: Create a concrete instance!",
        (void)[[BareSet alloc] initWithObjects:one count:1]);
    CHECK_RAISES(
        "NSInvalidArgumentException: *** initialization method -initWithObjects:count: cannot be "
        "sent to an abstract object of class BareOrderedSet: Create a concrete instance!",
        (void)[[BareOrderedSet alloc] initWithObjects:one count:1]);
    CHECK_RAISES(
        "NSRangeException: *** -[__NSArrayM replaceObjectsInRange:withObjectsFromArray:range:]: "
        "range {0, 3} extends beyond bounds for empty array",
        NSArray *const none = nil;
        [[[three mutableCopy] autorelease] replaceObjectsInRange:NSMakeRange(0, 1)
                                            withObjectsFromArray:(NSArray *_Nonnull)none
                                                           range:NSMakeRange(0, 3)]);
}

/* ---- One pass ---- */

/* Half of a large array goes; with one removal for each this would take minutes. */
static void removing_many(void)
{
    enum { MANY = 200000 };
    NSMutableArray *const array = [NSMutableArray arrayWithCapacity:MANY];
    NSUInteger *const indices = malloc(MANY / 2 * sizeof(NSUInteger));
    BOOL right = YES;

    for (NSUInteger i = 0; i < MANY; i++)
        [array addObject:[NSNumber numberWithUnsignedInteger:i]];
    for (NSUInteger i = 0; i < MANY / 2; i++)
        indices[i] = 2 * i;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [array removeObjectsFromIndices:indices numIndices:MANY / 2];
#pragma clang diagnostic pop
    free(indices);
    CHECK([array count] == MANY / 2);
    for (NSUInteger i = 0; i < MANY / 2; i++)
        right = right && [[array objectAtIndex:i] unsignedIntegerValue] == 2 * i + 1;
    CHECK(right);
}

/* ---- Hash tables ---- */

static void sort_set(NSMutableOrderedSet *set, NSComparator comparator)
{
    [set sortUsingComparator:comparator];
}

static void sort_range(NSMutableOrderedSet *set, NSComparator comparator)
{
    [set sortRange:NSMakeRange(1, [set count] - 1) options:0 usingComparator:comparator];
}

static void sorted_set(NSMutableOrderedSet *set, NSComparator comparator)
{
    (void)[set sortedArrayUsingComparator:comparator];
}

static void sorted_proxy(NSMutableOrderedSet *set, NSComparator comparator)
{
    (void)[[set array] sortedArrayUsingComparator:comparator];
}

static void changing_others(void)
{
    static NSUInteger const counts[] = {6, 100, 3000};
    static void (*const sorts[])(NSMutableOrderedSet *, NSComparator) = {sort_set, sort_range,
                                                                         sorted_set, sorted_proxy};

    for (size_t c = 0; c < COUNT_OF(counts); c++) {
        NSUInteger const count = counts[c];
        NSArray *const some = items([NSMutableArray class], count);

        for (size_t i = 0; i < COUNT_OF(sorts); i++) {
            NSMutableOrderedSet *const set = [NSMutableOrderedSet orderedSetWithCapacity:count];
            NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

            for (NSUInteger k = 0; k < count; k++)
                [set addObject:[Item item:(long)(k * 7 % count)]];
            [pool drain];
            CHECK(is_mutation(raised(^{
              sorts[i](set, ^NSComparisonResult(Item *a, Item *b) {
                NSComparisonResult const order = [a compare:b];

                [set removeAllObjects];
                return order;
              });
            })));
        }

        NSMutableDictionary *const dictionary = [NSMutableDictionary dictionary];
        NSMutableSet *const set = [NSMutableSet set];
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

        for (NSUInteger k = 0; k < count; k++) {
            [dictionary setObject:[Item item:(long)(k * 7 % count)] forKey:[Item item:(long)k]];
            [set addObject:[Item item:(long)k]];
        }
        [pool drain];
        CHECK(is_mutation(raised(^{
          (void)[dictionary keysSortedByValueUsingComparator:^NSComparisonResult(Item *a, Item *b) {
            NSComparisonResult const order = [a compare:b];

            [dictionary removeAllObjects];
            return order;
          }];
        })));
        /* The questions to the other set change this one. */
        NSSet *const other = [NSSet setWithArray:some];
        on_equal = ^(Item *item) {
          (void)item;
          [set removeAllObjects];
        };
        CHECK(is_mutation(raised(^{
          [set intersectSet:other];
        })));
        on_equal = nil;
    }
}

/* Objects that are not equal to themselves of before. What a lookup says is not defined; that no
   object is used after its end, and that each is released once, is. */
static void changing_members(void)
{
    NSArray *const others = items([NSMutableArray class], 30);

    for (NSUInteger count = 6; count <= 40; count += 17) {
        for (int which = 0; which < 6; which++) {
            NSMutableOrderedSet *const set = [[NSMutableOrderedSet alloc] init];
            NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

            for (NSUInteger i = 0; i < count; i++)
                [set addObject:[NSMutableArray
                                   arrayWithObject:[NSNumber numberWithInteger:(long)i]]];
            for (NSUInteger i = 0; i < count; i += 2) {
                NSMutableArray *const member = [set objectAtIndex:i];
                /* Some become equal to each other. */
                if (i % 4 == 0)
                    [member removeAllObjects];
                else
                    [member addObject:@"more"];
            }
            [pool drain];
            pool = [[NSAutoreleasePool alloc] init];
            if (which == 0)
                [set removeObjectAtIndex:0];
            else if (which == 1)
                [set replaceObjectAtIndex:2 withObject:@"new"];
            else if (which == 2)
                [set removeObjectsInRange:NSMakeRange(1, 4)];
            else if (which == 3)
                [set replaceObjectsInRange:NSMakeRange(1, 3)
                               withObjects:(id const[]){@"x", @"y", @"x"}
                                     count:3];
            else if (which == 4)
                [set removeObjectsInArray:@[ @[], @[ @1 ] ]];
            else
                [set sortUsingComparator:^NSComparisonResult(NSArray *a, NSArray *b) {
                  return [a count] < [b count] ? NSOrderedAscending
                                               : (NSComparisonResult)([a count] > [b count]);
                }];
            [pool drain];
            pool = [[NSAutoreleasePool alloc] init];
            for (NSUInteger i = 0; i < 100; i++)
                [set addObject:[NSArray arrayWithObject:[NSNumber numberWithInteger:(long)i]]];
            for (id object in others)
                [set containsObject:object];
            for (NSUInteger i = 0; i < 100; i++)
                [set indexOfObject:[NSArray arrayWithObject:[NSNumber numberWithInteger:(long)i]]];
            while ([set count] > 0)
                [set removeObjectAtIndex:[set count] / 2];
            CHECK([set count] == 0 && [[set array] count] == 0);
            [pool drain];
            [set release];
        }
    }
}

/* An object whose -hash raises when it is told to. */
static BOOL hash_raises;

@interface Fragile : NSObject <NSCopying> {
  @public
    long _value;
    BOOL _bad;
}
@end
@implementation Fragile
+ (Fragile *)value:(long)value bad:(BOOL)bad
{
    Fragile *const object = [[[Fragile alloc] init] autorelease];

    object->_value = value;
    object->_bad = bad;
    return object;
}
- (id)copyWithZone:(NSZone *)zone
{
    (void)zone;
    return [self retain];
}
- (BOOL)isEqual:(id)other
{
    return [other isKindOfClass:[Fragile class]] && ((Fragile *)other)->_value == _value;
}
- (NSUInteger)hash
{
    if (_bad && hash_raises)
        [NSException raise:@"Fragile" format:@"no hash"];
    return (NSUInteger)_value;
}
@end

static void raising_hashes(void)
{
    /* One of the first objects raises, so a table that grows, or the first table of an ordered set,
       stops in the middle. */
    for (long count = 1; count < 200; count++) {
        NSMutableSet *const set = [NSMutableSet set];
        NSMutableDictionary *const dictionary = [NSMutableDictionary dictionary];
        NSMutableOrderedSet *const ordered = [NSMutableOrderedSet orderedSet];
        BOOL whole = YES;

        hash_raises = NO;
        for (long i = 0; i < count; i++) {
            Fragile *const object = [Fragile value:i bad:i == count / 2];

            [set addObject:object];
            [dictionary setObject:object forKey:object];
            [ordered addObject:object];
        }
        hash_raises = YES;
        Fragile *const more = [Fragile value:count bad:NO];
        NSUInteger const a = [raised(^{
          [set addObject:more];
        }) isEqualToString:@"nothing"];
        NSUInteger const b = [raised(^{
          [dictionary setObject:more forKey:more];
        }) isEqualToString:@"nothing"];
        NSUInteger const c = [raised(^{
          [ordered addObject:more];
        }) isEqualToString:@"nothing"];
        /* Removing makes tables smaller, which may not raise for another object. */
        if (count > 1)
            CHECK(same_text(raised(^{
                              for (long i = 0; i < count; i++) {
                                  if (i != count / 2 && i % 3 != 0) {
                                      Fragile *const object = [Fragile value:i bad:NO];
                                      [set removeObject:object];
                                      [dictionary removeObjectForKey:object];
                                      [ordered removeObject:object];
                                  }
                              }
                            }),
                            @"nothing"));
        hash_raises = NO;
        long left = 0;
        for (long i = 0; i < count; i++) {
            BOOL const stays = i == count / 2 || i % 3 == 0;
            Fragile *const object = [Fragile value:i bad:NO];

            left += stays;
            whole = whole && [set containsObject:object] == stays &&
                    ([dictionary objectForKey:object] != nil) == stays &&
                    [ordered containsObject:object] == stays;
        }
        CHECK(whole);
        CHECK([set count] == (NSUInteger)left + a && [set containsObject:more] == (BOOL)a);
        CHECK([dictionary count] == (NSUInteger)left + b);
        CHECK([ordered count] == (NSUInteger)left + c && [ordered containsObject:more] == (BOOL)c);

        /* What replaces everything replaces nothing if it fails. */
        NSSet *const bad = [NSSet
            setWithObjects:[Fragile value:1000 bad:YES], [Fragile value:1001 bad:YES], @"x", nil];
        NSDictionary *const badKeys = [NSDictionary
            dictionaryWithObjectsAndKeys:@1, [Fragile value:1000 bad:YES], @2, @"y", nil];
        NSUInteger const before = [set count], beforeKeys = [dictionary count];
        hash_raises = YES;
        CHECK([raised(^{
          [set setSet:bad];
        }) isEqualToString:@"Fragile: no hash"]);
        CHECK([raised(^{
          [dictionary setDictionary:badKeys];
        }) isEqualToString:@"Fragile: no hash"]);
        hash_raises = NO;
        CHECK([set count] == before && [dictionary count] == beforeKeys);
        [set setSet:bad];
        [dictionary setDictionary:badKeys];
        CHECK([set isEqual:bad] && [dictionary isEqual:badKeys]);
    }
}

static void other_tables(void)
{
    const void *const keys[] = {(void *)5, (void *)6, (void *)7};
    const void *const values[] = {(void *)15, (void *)16, (void *)17};
    NSDictionary *const dictionary = (NSDictionary *)CFDictionaryCreate(
        NULL, (const void **)keys, (const void **)values, 3, NULL, NULL);
    NSSet *const set = (NSSet *)CFSetCreate(NULL, (const void **)keys, 3, NULL);
    NSDictionary *const three = @{@1 : @1, @2 : @2, @3 : @3};
    NSSet *const threeObjects = [NSSet setWithObjects:@1, @2, @3, nil];
    NSDictionary *const same = [[dictionary mutableCopy] autorelease];
    NSSet *const sameSet = [[set mutableCopy] autorelease];

    /* No method may send a message to one of the numbers. */
    CHECK([[@[ dictionary, set ] description] length] > 0);
    CHECK([[dictionary descriptionWithLocale:@"x"] length] > 0);
    CHECK([[set descriptionWithLocale:@"x"] length] > 0);
    CHECK([dictionary isEqual:same] && [dictionary isEqualToDictionary:same]);
    CHECK([set isEqual:sameSet] && [set isEqualToSet:sameSet]);
    CHECK(CFEqual(dictionary, same) && CFEqual(set, sameSet));
    CHECK(![dictionary isEqual:three] && ![three isEqualToDictionary:dictionary]);
    CHECK(![three isEqual:dictionary] && ![dictionary isEqualToDictionary:three]);
    CHECK(![set isEqual:threeObjects] && ![threeObjects isEqualToSet:set]);
    CHECK(![threeObjects isEqual:set] && ![set isEqualToSet:threeObjects]);
    CHECK(!CFEqual(dictionary, three) && !CFEqual(threeObjects, set));
    [dictionary release];
    [set release];

    /* Keys without a copy method. */
    NSObject *const key = [[[NSObject alloc] init] autorelease];
    CFMutableDictionaryRef const plain = CFDictionaryCreateMutable(
        NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(plain, key, @"value");
    NSDictionary *const copies[] = {
        [[(NSDictionary *)plain mutableCopy] autorelease],
        [[(NSDictionary *)plain copy] autorelease],
        [NSMutableDictionary dictionaryWithDictionary:(NSDictionary *)plain],
        [NSDictionary dictionaryWithDictionary:(NSDictionary *)plain],
    };
    for (size_t i = 0; i < COUNT_OF(copies); i++)
        CHECK([[copies[i] objectForKey:key] isEqual:@"value"]);
    CFRelease(plain);
}

/* ---- Ordered sets ---- */

static void moving_members(void)
{
    enum { MANY = 100000 };
    NSMutableOrderedSet *const set = [NSMutableOrderedSet orderedSetWithObject:@"first"];
    uint32_t seed = 11;
    BOOL right = YES;

    /* Each search from the index of long ago would take minutes. */
    for (long i = 0; i < MANY; i++)
        [set insertObject:[NSNumber numberWithLong:i] atIndex:1];
    for (long i = 0; i < MANY; i++)
        right = right && [set indexOfObject:[NSNumber numberWithLong:i]] == (NSUInteger)(MANY - i);
    CHECK(right);
    [set removeObjectsInRange:NSMakeRange(100, 1000)];
    [set removeObjectsInRange:NSMakeRange([set count] - 2000, 1500)];
    for (int i = 0; i < 2000; i++) {
        [set removeObjectAtIndex:random_below(&seed, (uint32_t)[set count])];
        [set insertObject:[NSNumber numberWithLong:MANY + i]
                  atIndex:random_below(&seed, (uint32_t)[set count] + 1)];
    }
    for (NSUInteger i = 0; i < [set count]; i += 7)
        right = right && [set indexOfObject:[set objectAtIndex:i]] == i;
    CHECK(right);

    /* Its own array is a view of it. */
    [set removeObjectsInArray:[[set array] subarrayWithRange:NSMakeRange(0, 5)]];
    [set removeObjectsInArray:[set array]];
    CHECK([set count] == 0);

    /* A loop sees the change, also when a pool inside it ends. */
    for (NSUInteger count = 3; count < 60; count += 25) {
        NSMutableOrderedSet *const changed = [NSMutableOrderedSet orderedSet];
        for (NSUInteger i = 0; i < count; i++)
            [changed addObject:[Item item:(long)i]];
        CHECK(is_mutation(raised(^{
          for (id object in changed) {
              @autoreleasepool {
                  (void)object;
                  [changed replaceObjectsInRange:NSMakeRange(0, 1)
                                     withObjects:(id const[]){@"p", @"q"}
                                           count:2];
              }
          }
        })));
        CHECK([changed count] == count + 1 && [[changed objectAtIndex:1] isEqual:@"q"]);
    }
}

struct tally callback_checks(void)
{
    comparing_arrays();
    changing_subclasses();
    making();
    removing_many();
    changing_others();
    changing_members();
    raising_hashes();
    other_tables();
    moving_members();
    return (struct tally){checks, failures};
}
