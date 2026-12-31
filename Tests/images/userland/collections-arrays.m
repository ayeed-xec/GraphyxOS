/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* NSArray and NSMutableArray. */

#include "collections.h"

/* The ways to an array of the same objects. */

static NSArray *with_objects(id const *objects, NSUInteger count)
{
    return [NSArray arrayWithObjects:objects count:count];
}

static NSArray *mutable_array(id const *objects, NSUInteger count)
{
    return [NSMutableArray arrayWithObjects:objects count:count];
}

static NSArray *copied(id const *objects, NSUInteger count)
{
    return [[mutable_array(objects, count) copy] autorelease];
}

/* The deque of a mutable array wraps its free room around. */
static NSArray *from_both_ends(id const *objects, NSUInteger count)
{
    NSMutableArray *const array = [NSMutableArray array];

    for (NSUInteger i = count / 2; i < count; i++)
        [array addObject:objects[i]];
    for (NSUInteger i = count / 2; i > 0; i--)
        [array insertObject:objects[i - 1] atIndex:0];
    return array;
}

static NSArray *of_cf(id const *objects, NSUInteger count)
{
    return (NSArray *)CFAutorelease(CFArrayCreate(NULL, (const void **)(uintptr_t)objects,
                                                  (CFIndex)count, &kCFTypeArrayCallBacks));
}

static NSArray *of_cf_mutable(id const *objects, NSUInteger count)
{
    CFMutableArrayRef const array = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);

    for (NSUInteger i = 0; i < count; i++)
        CFArrayAppendValue(array, objects[i]);
    return (NSArray *)CFAutorelease(array);
}

static NSArray *of_subclass(id const *objects, NSUInteger count)
{
    return [ProbeArray arrayWithObjects:objects count:count];
}

static NSArray *of_mutable_subclass(id const *objects, NSUInteger count)
{
    return [ProbeMutableArray arrayWithObjects:objects count:count];
}

/* These two need objects that differ. */
static NSArray *of_ordered_set(id const *objects, NSUInteger count)
{
    return [[NSOrderedSet orderedSetWithObjects:objects count:count] array];
}

static NSArray *of_mutable_ordered_set(id const *objects, NSUInteger count)
{
    return [[NSMutableOrderedSet orderedSetWithObjects:objects count:count] array];
}

static const struct {
    const char *name;
    NSArray *(*make)(id const *objects, NSUInteger count);
    BOOL differ, changes;
} kinds[] = {
    {"immutable", with_objects, NO, NO},
    {"mutable", mutable_array, NO, YES},
    {"copy", copied, NO, NO},
    {"both ends", from_both_ends, NO, YES},
    {"CFArray", of_cf, NO, NO},
    {"mutable CFArray", of_cf_mutable, NO, YES},
    {"subclass", of_subclass, NO, NO},
    {"mutable subclass", of_mutable_subclass, NO, YES},
    {"ordered set", of_ordered_set, YES, NO},
    {"mutable ordered set", of_mutable_ordered_set, YES, NO},
};

static NSInteger descending(id one, id two, void *context)
{
    ++*(int *)context;
    return [(Item *)two compare:one];
}

static int holds(NSArray *array, id const *objects, NSUInteger count)
{
    if ([array count] != count)
        return 0;
    for (NSUInteger i = 0; i < count; i++)
        if ([array objectAtIndex:i] != objects[i])
            return 0;
    return 1;
}

/* The same with equal objects. */
static int equals(NSArray *array, id const *objects, NSUInteger count)
{
    if ([array count] != count)
        return 0;
    for (NSUInteger i = 0; i < count; i++)
        if (![[array objectAtIndex:i] isEqual:objects[i]])
            return 0;
    return 1;
}

static NSUInteger first_of(id const *objects, NSRange range, id object, BOOL identical)
{
    for (NSUInteger i = range.location; i < NSMaxRange(range); i++)
        if (objects[i] == object || (!identical && [objects[i] isEqual:object]))
            return i;
    return NSNotFound;
}

static void finding(NSArray *array, id const *objects, NSUInteger count)
{
    NSRange const part = NSMakeRange(count / 3, count / 2);
    Item *const missing = [Item item:-1];
    NSUInteger const step = count / 8 + 1;

    CHECK(![array containsObject:missing] && [array indexOfObject:missing] == NSNotFound);
    CHECK([array indexOfObject:(id _Nonnull)nil] == NSNotFound);
    CHECK(![array containsObject:(id _Nonnull)nil]);
    for (NSUInteger i = 0; i < count; i += step) {
        id const object = objects[i], equal = [[object copy] autorelease];

        CHECK([array containsObject:equal]);
        CHECK([array indexOfObject:equal] == first_of(objects, NSMakeRange(0, count), equal, NO));
        CHECK([array indexOfObject:equal inRange:part] == first_of(objects, part, equal, NO));
        CHECK([array indexOfObjectIdenticalTo:object] == i);
        CHECK([array indexOfObjectIdenticalTo:equal] == NSNotFound);
        CHECK([array indexOfObjectIdenticalTo:object
                                      inRange:part] == first_of(objects, part, object, YES));
        CHECK([array indexOfObjectPassingTest:^BOOL(id each, NSUInteger index, BOOL *stop) {
                (void)stop;
                return each == object && index == i;
              }] == i);
        CHECK([array indexOfObjectWithOptions:NSEnumerationReverse
                                  passingTest:^BOOL(id each, NSUInteger index, BOOL *stop) {
                                    (void)each;
                                    *stop = index == i;
                                    return index == i;
                                  }] == i);
        CHECK([array indexOfObjectWithOptions:NSEnumerationConcurrent
                                  passingTest:^BOOL(id each, NSUInteger index, BOOL *stop) {
                                    (void)stop;
                                    return each == object && index == i;
                                  }] == i);
    }
    CHECK([array indexOfObjectPassingTest:^BOOL(id each, NSUInteger index, BOOL *stop) {
            (void)each;
            (void)index;
            *stop = YES;
            return NO;
          }] == NSNotFound);
}

static void enumerating(NSArray *array, id const *objects, NSUInteger count)
{
    NSUInteger __block next = 0, wrong = 0;
    NSEnumerator *enumerator = [array objectEnumerator];
    _Atomic long __block sum = 0;
    long total = 0;
    id object;

    for (id each in array)
        wrong += next >= count || each != objects[next++];
    CHECK(next == count && wrong == 0);
    next = 0;
    while ((object = [enumerator nextObject]) != nil)
        wrong += next >= count || object != objects[next++];
    CHECK(next == count && wrong == 0 && [enumerator nextObject] == nil);
    enumerator = [array reverseObjectEnumerator];
    while ((object = [enumerator nextObject]) != nil)
        wrong += next == 0 || object != objects[--next];
    CHECK(next == 0 && wrong == 0 && [enumerator nextObject] == nil);
    next = count;
    for (id each in [array reverseObjectEnumerator])
        wrong += next == 0 || each != objects[--next];
    CHECK(next == 0 && wrong == 0);

    /* What is left of an enumerator. */
    enumerator = [array objectEnumerator];
    [enumerator nextObject];
    CHECK(holds([enumerator allObjects], count == 0 ? objects : objects + 1,
                count == 0 ? 0 : count - 1));
    CHECK([[enumerator allObjects] count] == 0);

    [array enumerateObjectsUsingBlock:^(id each, NSUInteger index, BOOL *stop) {
      (void)stop;
      wrong += index != next || each != objects[next];
      next++;
    }];
    CHECK(next == count && wrong == 0);
    [array enumerateObjectsWithOptions:NSEnumerationReverse
                            usingBlock:^(id each, NSUInteger index, BOOL *stop) {
                              next--;
                              wrong += index != next || each != objects[next];
                              *stop = next == count / 2;
                            }];
    CHECK(next == (count == 0 ? 0 : count / 2) && wrong == 0);
    for (NSUInteger i = 0; i < count; i++)
        total += ((Item *)objects[i])->_value;
    [array enumerateObjectsWithOptions:NSEnumerationConcurrent
                            usingBlock:^(id each, NSUInteger index, BOOL *stop) {
                              (void)stop;
                              if (each == objects[index])
                                  atomic_fetch_add(&sum, ((Item *)each)->_value);
                            }];
    CHECK(sum == total);
}

static void deriving(NSArray *array, id const *objects, NSUInteger count)
{
    NSRange const part = NSMakeRange(count / 3, count / 2);
    Item *const more = [Item item:5000];
    NSMutableString *const joined = [NSMutableString string];
    NSArray *made = [array arrayByAddingObject:more], *sorted;
    id *list = calloc(2 * count + 1, sizeof(id));
    int calls = 0;

    CHECK([made count] == count + 1 && [made lastObject] == more);
    CHECK(holds([made subarrayWithRange:NSMakeRange(0, count)], objects, count));
    CHECK(holds([array subarrayWithRange:part], objects + part.location, part.length));
    CHECK([[array subarrayWithRange:NSMakeRange(count, 0)] count] == 0);
    made = [array arrayByAddingObjectsFromArray:array];
    memcpy(list, objects, count * sizeof(id));
    memcpy(list + count, objects, count * sizeof(id));
    CHECK(holds(made, list, 2 * count));
    memset(list, 0, count * sizeof(id));
    [array getObjects:list range:part];
    CHECK(memcmp(list, objects + part.location, part.length * sizeof(id)) == 0);
    CHECK(count < 2 || list[part.length] == (part.length < count ? nil : objects[0]));
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [array getObjects:list];
#pragma clang diagnostic pop
    CHECK(memcmp(list, objects, count * sizeof(id)) == 0);

    CHECK([array firstObjectCommonWithArray:array] == (count == 0 ? nil : objects[0]));
    CHECK([array firstObjectCommonWithArray:@[ more ]] == nil);
    CHECK([array firstObjectCommonWithArray:(NSArray *_Nonnull)nil] == nil);
    for (NSUInteger i = 0; i < count; i++)
        [joined appendFormat:@"%@i%ld", i == 0 ? @"" : @", ", ((Item *)objects[i])->_value];
    CHECK(same_text([array componentsJoinedByString:@", "], joined));

    /* Each way to sort is stable: equal objects stay in their order. */
    for (NSUInteger i = 0; i < count; i++) {
        NSUInteger at = i;

        for (; at > 0 && [list[at - 1] compare:objects[i]] == NSOrderedDescending; at--)
            list[at] = list[at - 1];
        list[at] = objects[i];
    }
    CHECK(holds([array sortedArrayUsingSelector:@selector(compare:)], list, count));
    CHECK(holds([array sortedArrayUsingComparator:by_value()], list, count));
    CHECK(
        holds([array sortedArrayWithOptions:NSSortStable usingComparator:by_value()], list, count));
    CHECK(equals([array sortedArrayWithOptions:NSSortConcurrent usingComparator:by_value()], list,
                 count));
    for (NSUInteger i = 0; i < count; i++) {
        NSUInteger at = i;

        for (; at > 0 && [list[at - 1] compare:objects[i]] == NSOrderedAscending; at--)
            list[at] = list[at - 1];
        list[at] = objects[i];
    }
    sorted = [array sortedArrayUsingFunction:descending context:&calls];
    CHECK(holds(sorted, list, count) && (calls > 0) == (count > 1));
    CHECK(holds([array sortedArrayUsingFunction:descending
                                        context:&calls
                                           hint:[array sortedArrayHint]],
                list, count));
    free(list);

    CHECK([[array valueForKey:@"value"] count] == count);
    CHECK(count == 0 || [[[array valueForKey:@"value"] objectAtIndex:count - 1] longValue] ==
                            ((Item *)objects[count - 1])->_value);
    /* Documented: NSNull stands for nil. */
    for (NSUInteger i = 0; i < count; i += count / 8 + 1)
        CHECK([[array valueForKey:@"odd"] objectAtIndex:i] ==
              (((Item *)objects[i])->_value % 2 != 0 ? (id) @1 : [NSNull null]));
    NSMutableArray *const all = [NSMutableArray array];
    [array makeObjectsPerformSelector:@selector(addTo:) withObject:all];
    CHECK(holds(all, objects, count));
    [array makeObjectsPerformSelector:@selector(self)];
}

static void copying(NSArray *array, id const *objects, NSUInteger count, BOOL changes)
{
    NSArray *const copy = [array copy];
    NSMutableArray *const mutable = [array mutableCopy];
    NSArray *const deep = [[NSArray alloc] initWithArray:array copyItems:YES];

    CHECK(holds(copy, objects, count) && holds(mutable, objects, count));
    CHECK([copy isKindOfClass:[NSArray class]] && [mutable isKindOfClass:[NSMutableArray class]]);
    CHECK((id) mutable != (id)array);
    CHECK(!changes || copy != array || count == 0);
    [mutable addObject:@"more"];
    CHECK([array count] == count && [copy count] == count && [mutable count] == count + 1);
    CHECK(equals(deep, objects, count) && (count == 0 || [deep objectAtIndex:0] != objects[0]));
    CHECK([array isEqualToArray:copy] && [copy isEqual:array] && [array hash] == [copy hash]);
    CHECK([array isEqualToArray:deep] && ![array isEqual:mutable]);
    /* Measured. */
    CHECK([array hash] == count);
    [copy release];
    [mutable release];
    [deep release];
}

static void reading(void)
{
    static const NSUInteger counts[] = {0, 1, 2, 3, 7, 16, 17, 65, 300};

    for (size_t c = 0; c < COUNT_OF(counts); c++) {
        for (int twice = 0; twice < 2; twice++) {
            NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
            NSUInteger const count = counts[c];
            id objects[300];
            uint32_t seed = 7;

            /* With and without objects that are equal. */
            for (NSUInteger i = 0; i < count; i++)
                objects[i] = [Item
                    item:twice ? (long)random_below(&seed, 20) : (long)((i * 7919 + 3) % 1009)];
            for (size_t k = 0; k < COUNT_OF(kinds); k++) {
                int const before = failures;
                NSArray *const array =
                    twice && kinds[k].differ ? nil : kinds[k].make(objects, count);

                if (array == nil)
                    continue;
                CHECK(holds(array, objects, count));
                CHECK([array firstObject] == (count == 0 ? nil : objects[0]));
                CHECK([array lastObject] == (count == 0 ? nil : objects[count - 1]));
                CHECK(count == 0 || array[count / 2] == objects[count / 2]);
                finding(array, objects, count);
                enumerating(array, objects, count);
                deriving(array, objects, count);
                copying(array, objects, count, kinds[k].changes);
                for (size_t other = 0; other < COUNT_OF(kinds); other++)
                    if (!(twice && kinds[other].differ))
                        CHECK([array isEqual:kinds[other].make(objects, count)]);
                if (failures != before)
                    printf("arrays: %s with %lu objects\n", kinds[k].name, (unsigned long)count);
            }
            [pool drain];
        }
    }
}

/* What a mutable array is compared with. */
struct model {
    id objects[400];
    NSUInteger count;
};

static void model_replace(struct model *model, NSRange range, id const *with, NSUInteger count)
{
    id copy[400];

    memcpy(copy, with, count * sizeof(id));
    memmove(model->objects + range.location + count, model->objects + NSMaxRange(range),
            (model->count - NSMaxRange(range)) * sizeof(id));
    memcpy(model->objects + range.location, copy, count * sizeof(id));
    model->count = model->count - range.length + count;
}

static void model_remove(struct model *model, NSRange range, id object, BOOL identical)
{
    for (NSUInteger i = NSMaxRange(range); i > range.location; i--)
        if (model->objects[i - 1] == object ||
            (!identical && [model->objects[i - 1] isEqual:object]))
            model_replace(model, NSMakeRange(i - 1, 1), NULL, 0);
}

/* A change of the array and the same of the model. */
static void change(NSMutableArray *array, struct model *model, uint32_t *seed)
{
    NSUInteger const count = model->count;
    NSUInteger const at = random_below(seed, (uint32_t)count + 1);
    NSRange const range = NSMakeRange(at, random_below(seed, (uint32_t)(count - at) + 1));
    Item *const object = [Item item:(long)random_below(seed, 30)];
    id some[] = {object, [Item item:3], object, [Item item:random_below(seed, 90)]};
    NSUInteger const other = count == 0 ? 0 : random_below(seed, (uint32_t)count);
    NSArray *const list = [NSArray arrayWithObjects:some count:random_below(seed, 5)];
    id held;

    /* The model does not retain, and is changed after the array. */
    [NSArray arrayWithObjects:model->objects count:count];
    /* Not longer than the model has room for. */
    switch (count > 300 ? 1 : random_below(seed, 24)) {
    case 0:
        [array removeAllObjects];
        model->count = 0;
        break;
    case 1:
        [array removeObjectsInRange:range];
        model_replace(model, range, NULL, 0);
        break;
    case 2:
    case 3:
    case 4:
        [array insertObject:object atIndex:at];
        model_replace(model, NSMakeRange(at, 0), some, 1);
        break;
    case 5:
    case 6:
    case 7:
        [array addObject:object];
        model_replace(model, NSMakeRange(count, 0), some, 1);
        break;
    case 8:
        if (count == 0)
            break;
        [array removeObjectAtIndex:other];
        model_replace(model, NSMakeRange(other, 1), NULL, 0);
        break;
    case 9:
        if (count == 0)
            break;
        [array removeLastObject];
        model->count--;
        break;
    case 10:
        if (count == 0)
            break;
        array[other] = object;
        model->objects[other] = object;
        break;
    case 11:
        if (count == 0)
            break;
        [array exchangeObjectAtIndex:other withObjectAtIndex:at % count];
        held = model->objects[other];
        model->objects[other] = model->objects[at % count];
        model->objects[at % count] = held;
        break;
    case 12:
        [array removeObject:object];
        model_remove(model, NSMakeRange(0, count), object, NO);
        break;
    case 13:
        [array removeObject:object inRange:range];
        model_remove(model, range, object, NO);
        break;
    case 14:
        held = count == 0 ? object : model->objects[other];
        [array removeObjectIdenticalTo:held inRange:range];
        model_remove(model, range, held, YES);
        break;
    case 15:
        held = count == 0 ? object : model->objects[other];
        [array removeObjectIdenticalTo:held];
        model_remove(model, NSMakeRange(0, count), held, YES);
        break;
    case 16:
        [array removeObjectsInArray:list];
        for (id each in list)
            model_remove(model, NSMakeRange(0, model->count), each, NO);
        break;
    case 17:
        [array addObjectsFromArray:list];
        model_replace(model, NSMakeRange(count, 0), some, [list count]);
        break;
    case 18:
        [array replaceObjectsInRange:range withObjectsFromArray:list];
        model_replace(model, range, some, [list count]);
        break;
    case 19:
        [array replaceObjectsInRange:range
                withObjectsFromArray:list
                               range:NSMakeRange([list count] / 2, [list count] / 2)];
        model_replace(model, range, some + [list count] / 2, [list count] / 2);
        break;
    case 20:
        /* The array itself. */
        if (count > 60)
            break;
        [array replaceObjectsInRange:range withObjectsFromArray:array];
        model_replace(model, range, model->objects, count);
        break;
    case 21:
        if (count > 60)
            break;
        [array addObjectsFromArray:array];
        model_replace(model, NSMakeRange(count, 0), model->objects, count);
        break;
    case 22:
        [array setArray:random_below(seed, 2) == 0 ? array : list];
        if ([array count] != count || !holds(array, model->objects, count)) {
            model->count = 0;
            model_replace(model, NSMakeRange(0, 0), some, [list count]);
        }
        break;
    default:
        [array sortWithOptions:NSSortStable usingComparator:by_value()];
        for (NSUInteger i = 1; i < count; i++)
            for (NSUInteger j = i;
                 j > 0 && [model->objects[j - 1] compare:model->objects[j]] == NSOrderedDescending;
                 j--) {
                held = model->objects[j];
                model->objects[j] = model->objects[j - 1];
                model->objects[j - 1] = held;
            }
        break;
    }
}

static void changing(void)
{
    for (size_t k = 0; k < COUNT_OF(kinds); k++) {
        if (!kinds[k].changes)
            continue;

        struct model model = {.count = 0};
        uint32_t seed = 1234 + (uint32_t)k;
        NSAutoreleasePool *const outer = [[NSAutoreleasePool alloc] init];
        NSMutableArray *array;
        int wrong = 0;

        array = (NSMutableArray *)kinds[k].make(NULL, 0);
        for (int i = 0; i < 4000 && wrong == 0; i++) {
            NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

            change(array, &model, &seed);
            wrong = !holds(array, model.objects, model.count);
            [pool drain];
        }
        CHECK(wrong == 0);
        if (wrong)
            printf("arrays: %s after changes\n", kinds[k].name);
        [outer drain];
    }

    /* The rest of the ways to sort in place, and the old way to remove by index. */
    NSMutableArray *const array = [NSMutableArray array];
    NSUInteger indexes[] = {4, 0, 4, 2};
    int calls = 0;
    for (long i = 0; i < 5; i++)
        [array addObject:[Item item:i * 3 % 5]];
    [array sortUsingFunction:descending context:&calls];
    CHECK(same_text([array componentsJoinedByString:@" "], @"i4 i3 i2 i1 i0") && calls > 0);
    [array sortUsingSelector:@selector(compare:)];
    CHECK(same_text([array componentsJoinedByString:@" "], @"i0 i1 i2 i3 i4"));
    [array sortUsingFunction:descending context:&calls];
    [array sortUsingComparator:by_value()];
    CHECK(same_text([array componentsJoinedByString:@" "], @"i0 i1 i2 i3 i4"));
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [array removeObjectsFromIndices:indexes numIndices:4];
#pragma clang diagnostic pop
    CHECK(same_text([array componentsJoinedByString:@" "], @"i1 i3"));
    /* Documented: an index at the end adds. */
    array[2] = [Item item:9];
    CHECK([array count] == 3);
    [array setValue:@6 forKey:@"value"];
    CHECK(same_text([array componentsJoinedByString:@" "], @"i6 i6 i6"));
}

static void searching(void)
{
    NSMutableArray *const array = [NSMutableArray array];
    NSRange const all = NSMakeRange(0, 60);

    /* 0 0 0 2 2 2 4 4 4 ... */
    for (long i = 0; i < 60; i++)
        [array addObject:[Item item:i / 3 * 2]];
    for (size_t k = 0; k < COUNT_OF(kinds); k++) {
        id objects[60];
        NSArray *list;

        if (kinds[k].differ)
            continue;
        [array getObjects:objects range:all];
        list = kinds[k].make(objects, 60);
        for (long value = -1; value <= 40; value++) {
            Item *const wanted = [Item item:value];
            BOOL const there = value >= 0 && value < 40 && value % 2 == 0;
            NSUInteger const first = (NSUInteger)(value < 0 ? 0 : (value + 1) / 2 * 3);
            NSUInteger const last = there ? first + 2 : NSNotFound;
            NSUInteger found = [list indexOfObject:wanted
                                     inSortedRange:all
                                           options:0
                                   usingComparator:by_value()];

            CHECK(there ? found >= first && found <= last : found == NSNotFound);
            CHECK([list indexOfObject:wanted
                        inSortedRange:all
                              options:NSBinarySearchingFirstEqual
                      usingComparator:by_value()] == (there ? first : NSNotFound));
            CHECK([list indexOfObject:wanted
                        inSortedRange:all
                              options:NSBinarySearchingLastEqual
                      usingComparator:by_value()] == last);
            /* Documented: before the first with the one, after the last with the other. */
            CHECK([list indexOfObject:wanted
                        inSortedRange:all
                              options:NSBinarySearchingInsertionIndex | NSBinarySearchingFirstEqual
                      usingComparator:by_value()] == first);
            CHECK([list indexOfObject:wanted
                        inSortedRange:all
                              options:NSBinarySearchingInsertionIndex | NSBinarySearchingLastEqual
                      usingComparator:by_value()] == (there ? first + 3 : first));
            found = [list indexOfObject:wanted
                          inSortedRange:all
                                options:NSBinarySearchingInsertionIndex
                        usingComparator:by_value()];
            CHECK(found >= first && found <= (there ? first + 3 : first));
        }
        CHECK([list indexOfObject:[Item item:0]
                    inSortedRange:NSMakeRange(60, 0)
                          options:NSBinarySearchingInsertionIndex
                  usingComparator:by_value()] == 60);
    }
}

static void mistakes(void)
{
    NSArray *const none = @[], *const one = @[ @"a" ], *const two = @[ @"a", @"b" ];
    NSMutableArray *const mutable = [NSMutableArray arrayWithObjects:@"a", @"b", nil];
    id const hole[] = {@"a", nil};
    id const *const holes = hole;
    id const nothing = nil;
    /* Measured. */
    CHECK_RAISES("NSRangeException: *** -[__NSArray0 objectAtIndex:]: index 0 "
                 "beyond bounds for empty array",
                 (void)[none objectAtIndex:0]);
    CHECK_RAISES(
        "NSRangeException: *** -[__NSArrayM replaceObjectAtIndex:withObject:]: index 5 beyond "
        "bounds [0 .. 1]",
        [mutable replaceObjectAtIndex:5 withObject:@"x"]);
    CHECK_RAISES(
        "NSInvalidArgumentException: *** -[__NSArrayM insertObject:atIndex:]: object cannot be nil",
        [mutable addObject:nothing]);
    CHECK_RAISES("NSInvalidArgumentException: *** -[NSMutableArray addObjectsFromArray:]: array "
                 "argument is not an NSArray",
                 [mutable addObjectsFromArray:(NSArray *)[NSSet set]]);
    [mutable addObjectsFromArray:(NSArray *)nothing];
    /* The rest of the texts is assumed; the names of the exceptions are documented. */
    CHECK_RAISES(
        "NSRangeException: *** -[__NSSingleObjectArrayI objectAtIndex:]: index 1 beyond bounds "
        "[0 .. 0]",
        (void)[one objectAtIndex:1]);
    CHECK_RAISES(
        "NSRangeException: *** -[__NSArrayI objectAtIndexedSubscript:]: index 2 beyond bounds "
        "[0 .. 1]",
        (void)two[2]);
    CHECK_RAISES("NSRangeException: *** -[__NSArrayM objectAtIndexedSubscript:]: index "
                 "18446744073709551615 beyond bounds [0 .. 1]",
                 (void)mutable[NSUIntegerMax]);
    CHECK_RAISES("NSRangeException: *** -[__NSArrayM insertObject:atIndex:]: index 3 beyond bounds "
                 "[0 .. 1]",
                 [mutable insertObject:@"x" atIndex:3]);
    CHECK_RAISES(
        "NSRangeException: *** -[__NSArrayM setObject:atIndexedSubscript:]: index 3 beyond bounds "
        "[0 .. 1]",
        mutable[3] = @"x");
    CHECK_RAISES(
        "NSInvalidArgumentException: *** -[__NSArrayM replaceObjectAtIndex:withObject:]: object "
        "cannot be nil",
        [mutable replaceObjectAtIndex:0 withObject:nothing]);
    CHECK_RAISES(
        "NSRangeException: *** -[__NSArrayM removeObjectAtIndex:]: index 2 beyond bounds [0 .. 1]",
        [mutable removeObjectAtIndex:2]);
    CHECK_RAISES(
        "NSRangeException: *** -[__NSArrayM exchangeObjectAtIndex:withObjectAtIndex:]: index 2 "
        "beyond bounds [0 .. 1]",
        [mutable exchangeObjectAtIndex:0 withObjectAtIndex:2]);
    CHECK_RAISES(
        "NSRangeException: *** -[__NSArrayM removeObjectsInRange:]: range {1, 2} extends beyond "
        "bounds [0 .. 1]",
        [mutable removeObjectsInRange:NSMakeRange(1, 2)]);
    CHECK_RAISES(
        "NSRangeException: *** -[__NSArrayI subarrayWithRange:]: range {1, 18446744073709551615} "
        "extends beyond bounds [0 .. 1]",
        (void)[two subarrayWithRange:NSMakeRange(1, NSUIntegerMax)]);
    CHECK_RAISES(
        "NSRangeException: *** -[__NSArray0 indexOfObject:inRange:]: range {0, 1} extends beyond "
        "bounds for empty array",
        (void)[none indexOfObject:@"a" inRange:NSMakeRange(0, 1)]);
    CHECK_RAISES(
        "NSInvalidArgumentException: *** -[__NSPlaceholderArray initWithObjects:count:]: attempt "
        "to insert nil object from objects[1]",
        (void)[NSArray arrayWithObjects:holes count:2]);
    CHECK_RAISES("NSInvalidArgumentException: *** -[__NSArrayI "
                 "enumerateObjectsWithOptions:usingBlock:]: block "
                 "cannot "
                 "be nil",
                 [two enumerateObjectsUsingBlock:nothing]);
    CHECK_RAISES(
        "NSGenericException: *** Collection <__NSArrayM: %p> was mutated while being enumerated.",
        for (id each in [[mutable mutableCopy] autorelease])
            [NSException raise:NSGenericException
                        format:@"*** Collection <__NSArrayM: %p> was mutated while being "
                               @"enumerated.",
                               each]);
    CHECK_RAISES(
        "NSInternalInconsistencyException: -[__NSCFArray addObject:]: mutating method sent to "
        "immutable object",
        [(NSMutableArray *)of_cf((id const[]){@"a"}, 1) addObject:@"b"]);
    CHECK_RAISES(
        "NSInvalidArgumentException: *** -[NSArray objectAtIndex:]: method only defined for "
        "abstract class.  Define -[ProbeBareArray objectAtIndex:]!",
        (void)[[[[objc_getClass("ProbeBareArray") alloc] init] autorelease] objectAtIndex:0]);
    /* Nothing of that changed the array. Assumed: removing the last object of an empty one does
       nothing (R40 asks). */
    CHECK([mutable isEqual:two]);
    CHECK([[NSMutableArray array] count] == 0);
    [[NSMutableArray array] removeLastObject];
    CHECK([[one description] isEqualToString:@"(\n    a\n)"]);
    CHECK(![one isEqual:@"a"] && ![one isEqual:nothing] && ![one isEqualToArray:nothing]);
}

@interface ProbeBareArray : NSArray
@end
@implementation ProbeBareArray
@end

static void during_enumeration(void)
{
    void (^const changes[])(NSMutableArray *) = {^(NSMutableArray *array){
        [array addObject:@"x"];
}
,
    ^(NSMutableArray *array) {
      [array removeLastObject];
    },
    ^(NSMutableArray *array) {
      [array replaceObjectAtIndex:0 withObject:@"x"];
    },
    ^(NSMutableArray *array) {
      [array removeAllObjects];
    },
    ^(NSMutableArray *array) {
      [array exchangeObjectAtIndex:0 withObjectAtIndex:1];
    },
    ^(NSMutableArray *array) {
      CFArrayAppendValue((CFMutableArrayRef)array, @"x");
    },
}
;

for (size_t i = 0; i < COUNT_OF(changes); i++) {
    id const objects[] = {@"a", @"b", @"c"};
    NSArray *(*const makers[])(id const *, NSUInteger) = {mutable_array, of_cf_mutable};

    for (size_t k = 0; k < COUNT_OF(makers); k++) {
        NSMutableArray *const loop = (NSMutableArray *)makers[k](objects, 3);
        NSMutableArray *const block = (NSMutableArray *)makers[k](objects, 3);
        void (^const alter)(NSMutableArray *) = changes[i];

        CHECK([raised(^{
          for (id each in loop) {
              (void)each;
              alter(loop);
          }
        }) hasSuffix:@"> was mutated while being enumerated."]);
        /* Assumed: the block methods notice it too. */
        CHECK([raised(^{
          [block enumerateObjectsUsingBlock:^(id each, NSUInteger index, BOOL *stop) {
            (void)each;
            (void)index;
            (void)stop;
            alter(block);
          }];
        }) hasSuffix:@"> was mutated while being enumerated."]);
    }
}

/* A change after which the loop ends is allowed. */
NSMutableArray *const array = [NSMutableArray arrayWithObjects:@"a", @"b", nil];
CHECK(same_text(raised(^{
                  for (id each in array) {
                      [array removeObject:each];
                      break;
                  }
                  [array enumerateObjectsUsingBlock:^(id each, NSUInteger index, BOOL *stop) {
                    (void)index;
                    *stop = YES;
                    [array removeObject:each];
                  }];
                }),
                @"nothing"));
CHECK([array count] == 0);
/* Assumed: from the end an enumerator lets a program remove what it was given. */
[array addObjectsFromArray:@[ @"a", @"b", @"c" ]];
NSEnumerator *const reverse = [array reverseObjectEnumerator];
for (id each; (each = [reverse nextObject]) != nil;)
    [array removeObject:each];
CHECK([array count] == 0);
}

static void describing(void)
{
    /* Measured. */
    CHECK(same_text([(@[ @"a", @1 ]) description], @"(\n    a,\n    1\n)"));
    CHECK(same_text([(@{@"k" : @[ @1, @"b" ]}) description],
                    @"{\n    k =     (\n        1,\n        b\n    );\n}"));
    /* Documented for old property lists; which characters stay bare is assumed. */
    CHECK(same_text([(@[ @"a b", @"", @"q\"\\\n", @"\u00e9", @"a_1.2/-" ]) description],
                    @"(\n    \"a b\",\n    \"\",\n    \"q\\\"\\\\\\n\",\n    \"\\U00e9\",\n"
                    @"    \"a_1.2/-\"\n)"));
    CHECK(same_text([@[] description], @"(\n)"));
    CHECK(same_text([@[ @[] ] description], @"(\n        (\n    )\n)"));
    CHECK(same_text([@[ @"a" ] descriptionWithLocale:nil indent:1], @"    (\n        a\n    )"));
    CHECK(same_text([@[ [NSNull null] ] description], @"(\n    \"<null>\"\n)"));
}

static void creating(void)
{
    id const objects[] = {@"a", @"b", @"c"};
    static const struct {
        const char *name;
        NSUInteger count;
    } sizes[] = {{"__NSArray0", 0}, {"__NSSingleObjectArrayI", 1}, {"__NSArrayI", 2}};
    NSArray *const none = @[];
    NSArray *array;

    /* Measured: the class by the number of objects, also for a copy. */
    for (size_t i = 0; i < COUNT_OF(sizes); i++) {
        CHECK(strcmp(object_getClassName(with_objects(objects, sizes[i].count)), sizes[i].name) ==
              0);
        CHECK(strcmp(object_getClassName(copied(objects, sizes[i].count)), sizes[i].name) == 0);
    }
    CHECK(strcmp(object_getClassName([NSMutableArray array]), "__NSArrayM") == 0);
    CHECK(strcmp(object_getClassName(of_cf(objects, 2)), "__NSCFArray") == 0);
    CHECK([NSArray array] == none && [[NSArray new] autorelease] == none);
    CHECK([[NSArray alloc] initWithArray:@[]] == none);
    array = @[ @"a" ];
    CHECK([[array copy] autorelease] == array && [NSArray arrayWithArray:array] != nil);

    array = [NSArray arrayWithObjects:@"a", @"b", @"c", nil];
    CHECK(holds(array, objects, 3));
    CHECK(holds([[[NSArray alloc] initWithObjects:@"a", @"b", @"c", nil] autorelease], objects, 3));
    CHECK(holds([[[NSMutableArray alloc] initWithObjects:@"a", nil] autorelease], objects, 1));
    CHECK([[[[NSArray alloc] initWithObjects:nil] autorelease] count] == 0);
    CHECK(holds([NSArray arrayWithObject:@"a"], objects, 1));
    CHECK(holds([NSMutableArray arrayWithObject:@"a"], objects, 1));
    CHECK(holds([NSMutableArray arrayWithArray:array], objects, 3));
    CHECK([[NSMutableArray arrayWithCapacity:100] count] == 0);
    CHECK([NSArray arrayWithArray:(NSArray *_Nonnull)nil] == none);

    /* The methods of a class of a program's own give that class. */
    CHECK(object_getClass([ProbeArray array]) == [ProbeArray class]);
    CHECK(object_getClass([ProbeArray arrayWithArray:array]) == [ProbeArray class]);
    CHECK(object_getClass([ProbeMutableArray arrayWithObjects:@"a", @"b", nil]) ==
          [ProbeMutableArray class]);
    CHECK(holds([ProbeMutableArray arrayWithArray:array], objects, 3));

    CHECK([NSArray instancesRespondToSelector:@selector(countByEnumeratingWithState:
                                                                            objects:count:)]);
    CHECK([NSArray conformsToProtocol:@protocol(NSFastEnumeration)]);
    CHECK([NSArray conformsToProtocol:@protocol(NSCopying)]);
    CHECK([NSArray conformsToProtocol:@protocol(NSMutableCopying)]);
    CHECK(class_getSuperclass([NSMutableArray class]) == [NSArray class]);
    CHECK([NSStringFromRange(NSMakeRange(0, 0)) length] > 0);
}

/* An array lets go of its objects once, and is whole when they look at it. */
static void releasing(void)
{
    NSMutableArray *const array = [NSMutableArray array];
    long const before = living;
    int __block wrong = 0;

    for (long i = 0; i < 20; i++) {
        Item *const item = [[Item alloc] init];

        item->_value = i;
        [array addObject:item];
        [item release];
    }
    CHECK(living == before + 20);
    on_dealloc = ^(Item *item) {
      for (Item *each in array)
          wrong += each == item;
    };
    [array removeObjectAtIndex:3];
    [array removeLastObject];
    [array removeObjectsInRange:NSMakeRange(2, 5)];
    CHECK(living == before + 13);
    [array replaceObjectAtIndex:0 withObject:@"x"];
    [array replaceObjectsInRange:NSMakeRange(1, 2) withObjectsFromArray:@[ @"y" ]];
    CHECK(living == before + 10);
    [array setArray:@[ @"z" ]];
    CHECK(living == before && wrong == 0);
    on_dealloc = nil;
}

struct tally array_checks(void)
{
    creating();
    reading();
    changing();
    searching();
    during_enumeration();
    describing();
    mistakes();
    releasing();
    return (struct tally){checks, failures};
}
