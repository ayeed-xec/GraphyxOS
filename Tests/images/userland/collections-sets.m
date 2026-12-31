/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* NSSet and NSMutableSet. */

#include "collections.h"

static NSSet *with_objects(id const *objects, NSUInteger count)
{
    return [NSSet setWithObjects:objects count:count];
}

static NSSet *mutable_set(id const *objects, NSUInteger count)
{
    return [NSMutableSet setWithObjects:objects count:count];
}

static NSSet *copied(id const *objects, NSUInteger count)
{
    return [[mutable_set(objects, count) copy] autorelease];
}

static NSSet *of_cf(id const *objects, NSUInteger count)
{
    return (NSSet *)CFAutorelease(
        CFSetCreate(NULL, (const void **)(uintptr_t)objects, (CFIndex)count, &kCFTypeSetCallBacks));
}

static NSSet *of_cf_mutable(id const *objects, NSUInteger count)
{
    CFMutableSetRef const set = CFSetCreateMutable(NULL, 0, &kCFTypeSetCallBacks);

    for (NSUInteger i = 0; i < count; i++)
        CFSetAddValue(set, objects[i]);
    return (NSSet *)CFAutorelease(set);
}

static NSSet *of_subclass(id const *objects, NSUInteger count)
{
    return [ProbeSet setWithObjects:objects count:count];
}

static NSSet *of_mutable_subclass(id const *objects, NSUInteger count)
{
    return [ProbeMutableSet setWithObjects:objects count:count];
}

static NSSet *of_ordered_set(id const *objects, NSUInteger count)
{
    return [[NSOrderedSet orderedSetWithObjects:objects count:count] set];
}

static const struct {
    const char *name;
    NSSet *(*make)(id const *objects, NSUInteger count);
    BOOL changes;
} kinds[] = {
    {"immutable", with_objects, NO},
    {"mutable", mutable_set, YES},
    {"copy", copied, NO},
    {"CFSet", of_cf, NO},
    {"mutable CFSet", of_cf_mutable, YES},
    {"subclass", of_subclass, NO},
    {"mutable subclass", of_mutable_subclass, YES},
    {"ordered set", of_ordered_set, NO},
};

/* The very objects, each once. */
static int holds(NSSet *set, id const *objects, NSUInteger count)
{
    if ([set count] != count)
        return 0;
    for (NSUInteger i = 0; i < count; i++)
        if ([set member:objects[i]] != objects[i])
            return 0;
    return 1;
}

static void reading_one(NSSet *set, id const *objects, NSUInteger count)
{
    Item *const missing = [Item item:-1], *const more = [Item item:5000];
    NSUInteger __block visited = 0, wrong = 0;
    _Atomic long __block sum = 0;
    NSEnumerator *enumerator = [set objectEnumerator];
    NSMutableArray *const all = [NSMutableArray array];
    NSSet *made;
    id object;

    CHECK(holds(set, objects, count));
    CHECK([set member:missing] == nil && ![set containsObject:missing]);
    CHECK([set member:(id _Nonnull)nil] == nil && ![set containsObject:(id _Nonnull)nil]);
    CHECK(count == 0 ? [set anyObject] == nil : [set containsObject:[set anyObject]]);
    CHECK(count == 0 || [set member:[[objects [0] copy] autorelease]] == objects[0]);
    for (id each in set) {
        visited++;
        wrong += ![set containsObject:each];
    }
    CHECK(visited == count && wrong == 0);
    while ((object = [enumerator nextObject]) != nil)
        visited--;
    CHECK(visited == 0 && [[set allObjects] count] == count);
    CHECK(holds([NSSet setWithArray:[set allObjects]], objects, count));
    [set enumerateObjectsUsingBlock:^(id each, BOOL *stop) {
      (void)each;
      *stop = ++visited == 2;
    }];
    CHECK(visited == (count < 2 ? count : 2));
    [set enumerateObjectsWithOptions:NSEnumerationConcurrent
                          usingBlock:^(id each, BOOL *stop) {
                            (void)stop;
                            atomic_fetch_add(&sum, ((Item *)each)->_value + 1);
                          }];
    for (NSUInteger i = 0; i < count; i++)
        sum -= ((Item *)objects[i])->_value + 1;
    CHECK(sum == 0);
    made = [set objectsPassingTest:^BOOL(id each, BOOL *stop) {
      (void)stop;
      return ((Item *)each)->_value % 2 == 0;
    }];
    for (NSUInteger i = 0; i < count; i++)
        wrong += [made containsObject:objects[i]] != (((Item *)objects[i])->_value % 2 == 0);
    CHECK(wrong == 0);
    CHECK([made isEqualToSet:[set objectsWithOptions:NSEnumerationConcurrent
                                         passingTest:^BOOL(id each, BOOL *stop) {
                                           (void)stop;
                                           return ((Item *)each)->_value % 2 == 0;
                                         }]]);
    CHECK([made isSubsetOfSet:set] && [set isSubsetOfSet:set]);
    CHECK([set isSubsetOfSet:made] == ([made count] == count));
    CHECK([set intersectsSet:made] == ([made count] > 0) && ![set intersectsSet:[NSSet set]]);

    made = [set setByAddingObject:more];
    CHECK([made count] == count + 1 && [made member:more] == more && [set count] == count);
    CHECK(count == 0 || [[set setByAddingObject:objects[0]] count] == count);
    CHECK([[set setByAddingObjectsFromSet:[NSSet setWithObjects:more, missing, nil]] count] ==
          count + 2);
    CHECK([[set setByAddingObjectsFromArray:@[ more, more ]] isEqual:made]);
    [set makeObjectsPerformSelector:@selector(addTo:) withObject:all];
    CHECK([all count] == count && [[NSSet setWithArray:all] isEqual:set]);
    [set makeObjectsPerformSelector:@selector(self)];
    /* Documented: a value that is nil is left out. */
    CHECK([[set valueForKey:@"value"] count] == count);
    CHECK([[set valueForKey:@"odd"] count] <= 1);

    NSSet *const copy = [[set copy] autorelease];
    NSMutableSet *const mutable = [[set mutableCopy] autorelease];
    NSSet *const deep = [[[NSSet alloc] initWithSet:set copyItems:YES] autorelease];
    CHECK(holds(copy, objects, count) && holds(mutable, objects, count));
    CHECK([mutable isKindOfClass:[NSMutableSet class]] && (id) mutable != (id)set);
    CHECK([set isEqual:copy] && [set isEqual:deep] && [set isEqual:mutable]);
    CHECK(count == 0 || [deep member:objects[0]] != objects[0]);
    /* Measured. */
    CHECK([set hash] == count && [copy hash] == count);
    [mutable addObject:more];
    CHECK(![set isEqual:mutable] && ![mutable isEqual:set] && [set count] == count);
}

static void reading(void)
{
    static const NSUInteger counts[] = {0, 1, 2, 3, 8, 9, 17, 65, 200};

    for (size_t c = 0; c < COUNT_OF(counts); c++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
        id objects[200];

        for (NSUInteger i = 0; i < counts[c]; i++)
            objects[i] = [Item item:(long)((i * 7919 + 3) % 1009)];
        for (size_t k = 0; k < COUNT_OF(kinds); k++) {
            int const before = failures;
            NSSet *const set = kinds[k].make(objects, counts[c]);

            reading_one(set, objects, counts[c]);
            for (size_t other = 0; other < COUNT_OF(kinds); other++)
                CHECK([set isEqual:kinds[other].make(objects, counts[c])]);
            if (failures != before)
                printf("sets: %s with %lu objects\n", kinds[k].name, (unsigned long)counts[c]);
        }
        [pool drain];
    }
}

enum { VALUES = 120 };

static int same_as(NSSet *set, uint8_t const *model)
{
    NSUInteger count = 0;

    for (long i = 0; i < VALUES; i++) {
        count += model[i];
        if ([set containsObject:[Item item:i]] != model[i])
            return 0;
    }
    return [set count] == count;
}

static void change(NSMutableSet *set, uint8_t *model, uint32_t *seed)
{
    long const value = (long)random_below(seed, VALUES);
    uint8_t others[VALUES] = {0};
    NSMutableSet *const other = [NSMutableSet set];
    uint32_t const what = random_below(seed, 40);

    for (int i = 0; what < 8 && i < 60; i++) {
        long const one = (long)random_below(seed, VALUES);

        others[one] = 1;
        [other addObject:[Item item:one]];
    }
    switch (what) {
    case 0:
        [set removeAllObjects];
        memset(model, 0, VALUES);
        break;
    case 1:
        [set intersectSet:other];
        for (int i = 0; i < VALUES; i++)
            model[i] &= others[i];
        break;
    case 2:
        [set minusSet:other];
        for (int i = 0; i < VALUES; i++)
            model[i] &= !others[i];
        break;
    case 3:
        [set unionSet:other];
        for (int i = 0; i < VALUES; i++)
            model[i] |= others[i];
        break;
    case 4:
        [set addObjectsFromArray:[other allObjects]];
        for (int i = 0; i < VALUES; i++)
            model[i] |= others[i];
        break;
    case 5:
        [set setSet:other];
        memcpy(model, others, VALUES);
        break;
    case 6:
        [set unionSet:set];
        [set intersectSet:set];
        [set setSet:set];
        break;
    case 7:
        [set minusSet:set];
        memset(model, 0, VALUES);
        break;
    default:
        if (what % 5 < 2)
            [set removeObject:[Item item:value]];
        else
            [set addObject:[Item item:value]];
        model[value] = what % 5 >= 2;
        break;
    }
}

static void changing(void)
{
    for (size_t k = 0; k < COUNT_OF(kinds); k++) {
        if (!kinds[k].changes)
            continue;

        NSAutoreleasePool *const outer = [[NSAutoreleasePool alloc] init];
        uint8_t model[VALUES] = {0};
        uint32_t seed = 5 + (uint32_t)k;
        NSMutableSet *set;
        int wrong = 0;

        set = (NSMutableSet *)kinds[k].make(NULL, 0);
        for (int i = 0; i < 5000 && wrong == 0; i++) {
            NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

            change(set, model, &seed);
            if (i % 8 == 0)
                wrong = !same_as(set, model);
            [pool drain];
        }
        CHECK(wrong == 0);
        if (wrong)
            printf("sets: %s after changes\n", kinds[k].name);
        [outer drain];
    }

    /* The object that is there stays. */
    Item *const first = [Item item:1];
    NSMutableSet *const set = [NSMutableSet setWithObject:first];
    [set addObject:[Item item:1]];
    CHECK([set count] == 1 && [set anyObject] == first);
    [set setValue:@7 forKey:@"value"];
    CHECK(first->_value == 7);
}

@interface ProbeBareSet : NSSet
@end
@implementation ProbeBareSet
@end

static void creating(void)
{
    id const objects[] = {@"a", @"b", @"c"};
    NSMutableSet *const mutable = [NSMutableSet setWithObjects:objects count:3];
    id const nothing = nil, hole[] = {@"a", nil};
    id const *const holes = hole;

    /* Measured: the empty one is not, and its class is assumed. */
    CHECK(strcmp(object_getClassName([NSSet setWithObject:@"a"]), "__NSSingleObjectSetI") == 0);
    CHECK(strcmp(object_getClassName(mutable), "__NSSetM") == 0);
    CHECK(strcmp(object_getClassName(of_cf(objects, 1)), "__NSCFSet") == 0);
    CHECK(strcmp(object_getClassName(with_objects(objects, 3)), "__NSSetI") == 0);
    CHECK([NSSet set] == [NSSet set] && [[NSSet alloc] init] == [NSSet set]);
    CHECK([[[NSMutableSet set] copy] autorelease] == [NSSet set]);
    CHECK([[NSSet setWithObjects:@"a", @"b", @"a", nil] count] == 2);
    CHECK([[[[NSSet alloc] initWithObjects:@"a", @"b", nil] autorelease] count] == 2);
    CHECK(holds([NSSet setWithSet:mutable], objects, 3));
    CHECK(holds([NSMutableSet setWithArray:@[ @"a", @"b", @"c" ]], objects, 3));
    CHECK([[NSMutableSet setWithCapacity:100] count] == 0);
    CHECK(object_getClass([ProbeSet setWithSet:mutable]) == [ProbeSet class]);
    CHECK(object_getClass([ProbeMutableSet setWithObject:@"a"]) == [ProbeMutableSet class]);
    CHECK(class_getSuperclass([NSMutableSet class]) == [NSSet class]);
    CHECK_RAISES("NSInvalidArgumentException: *** -[NSMutableSet unionSet:]: set argument is not "
                 "an NSSet",
                 [mutable unionSet:(NSSet *)@[]]);
    [mutable unionSet:(NSSet *)nothing];
    /* The names are documented and the texts assumed. */
    CHECK_RAISES("NSInvalidArgumentException: *** -[__NSSetM addObject:]: object cannot be nil",
                 [mutable addObject:nothing]);
    CHECK_RAISES("NSInvalidArgumentException: *** -[__NSSetM removeObject:]: object cannot be nil",
                 [mutable removeObject:nothing]);
    CHECK_RAISES(
        "NSInvalidArgumentException: *** -[__NSPlaceholderSet initWithObjects:count:]: attempt to "
        "insert nil object from objects[1]",
        (void)[NSSet setWithObjects:holes count:2]);
    CHECK_RAISES(
        "NSInternalInconsistencyException: -[__NSCFSet addObject:]: mutating method sent to "
        "immutable object",
        [(NSMutableSet *)of_cf((id const[]){@"a"}, 1) addObject:@"b"]);
    CHECK_RAISES(
        "NSInvalidArgumentException: *** -[NSSet member:]: method only defined for abstract "
        "class.  Define -[ProbeBareSet member:]!",
        (void)[[[[ProbeBareSet alloc] init] autorelease] member:@"a"]);
    CHECK_RAISES(
        "NSGenericException: *** Collection <__NSSetM: %p> was mutated while being enumerated.",
        for (id each in mutable)[mutable removeObject:each]);
    CHECK_RAISES(
        "NSGenericException: *** Collection <__NSSetM: %p> was mutated while being enumerated.",
        [mutable enumerateObjectsUsingBlock:^(id each, BOOL *stop) {
          (void)stop;
          [mutable addObject:[each stringByAppendingString:@"x"]];
        }]);
    /* Measured. */
    CHECK(same_text([[NSSet setWithObject:@"x"] description], @"{(\n    x\n)}"));
    CHECK(same_text([[NSSet set] descriptionWithLocale:nil], @"{(\n)}"));
    CHECK(![[NSSet set] isEqual:@[]] && ![[NSSet set] isEqual:nothing]);
}

static void releasing(void)
{
    NSMutableSet *const set = [NSMutableSet set];
    long const before = living;
    int __block wrong = 0;

    for (int i = 0; i < 30; i++) {
        Item *const item = [[Item alloc] init];

        item->_value = i;
        [set addObject:item];
        [item release];
    }
    on_dealloc = ^(Item *item) {
      [set enumerateObjectsUsingBlock:^(id object, BOOL *stop) {
        (void)stop;
        wrong += object == item;
      }];
    };
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
    [set removeObject:[Item item:3]];
    [set minusSet:[NSSet setWithObject:[Item item:4]]];
    [set intersectSet:[NSSet setWithObjects:[Item item:5], [Item item:6], nil]];
    [pool drain];
    CHECK(living == before + 2);
    [set removeAllObjects];
    CHECK(living == before && wrong == 0);
    on_dealloc = nil;
}

struct tally set_checks(void)
{
    creating();
    reading();
    changing();
    releasing();
    return (struct tally){checks, failures};
}
