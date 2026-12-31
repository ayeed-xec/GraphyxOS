/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* NSOrderedSet and NSMutableOrderedSet. */

#include "collections.h"

static NSOrderedSet *with_objects(id const *objects, NSUInteger count)
{
    return [NSOrderedSet orderedSetWithObjects:objects count:count];
}

static NSOrderedSet *mutable_ordered(id const *objects, NSUInteger count)
{
    return [NSMutableOrderedSet orderedSetWithObjects:objects count:count];
}

static NSOrderedSet *copied(id const *objects, NSUInteger count)
{
    return [[mutable_ordered(objects, count) copy] autorelease];
}

/* Each object goes in at the start, so every index in the table has moved. */
static NSOrderedSet *from_the_end(id const *objects, NSUInteger count)
{
    NSMutableOrderedSet *const set = [NSMutableOrderedSet orderedSet];

    for (NSUInteger i = count; i > 0; i--)
        [set insertObject:objects[i - 1] atIndex:0];
    return set;
}

static NSOrderedSet *reversed(id const *objects, NSUInteger count)
{
    return [from_the_end(objects, count) reversedOrderedSet];
}

static NSOrderedSet *of_subclass(id const *objects, NSUInteger count)
{
    return [ProbeOrderedSet orderedSetWithObjects:objects count:count];
}

static NSOrderedSet *of_mutable_subclass(id const *objects, NSUInteger count)
{
    return [ProbeMutableOrderedSet orderedSetWithObjects:objects count:count];
}

static const struct {
    const char *name;
    NSOrderedSet *(*make)(id const *objects, NSUInteger count);
    BOOL changes, backwards;
} kinds[] = {
    {"immutable", with_objects, NO, NO},
    {"mutable", mutable_ordered, YES, NO},
    {"copy", copied, NO, NO},
    {"from the end", from_the_end, YES, NO},
    {"reversed", reversed, NO, YES},
    {"subclass", of_subclass, NO, NO},
    {"mutable subclass", of_mutable_subclass, YES, NO},
};

static int holds(NSOrderedSet *set, id const *objects, NSUInteger count)
{
    if ([set count] != count)
        return 0;
    for (NSUInteger i = 0; i < count; i++)
        if ([set objectAtIndex:i] != objects[i] || [set indexOfObject:objects[i]] != i)
            return 0;
    return 1;
}

static void reading_one(NSOrderedSet *set, id const *objects, NSUInteger count, BOOL changes)
{
    Item *const missing = [Item item:-1];
    NSRange const part = NSMakeRange(count / 3, count / 2);
    NSUInteger __block next = 0, wrong = 0;
    NSEnumerator *enumerator = [set objectEnumerator];
    NSArray *const array = [set array];
    NSSet *const plain = [set set];
    id list[200], object;

    CHECK(holds(set, objects, count));
    CHECK([set indexOfObject:missing] == NSNotFound && ![set containsObject:missing]);
    CHECK(![set containsObject:(id _Nonnull)nil]);
    CHECK([set firstObject] == (count == 0 ? nil : objects[0]));
    CHECK([set lastObject] == (count == 0 ? nil : objects[count - 1]));
    CHECK(count == 0 || set[count - 1] == objects[count - 1]);
    for (id each in set)
        wrong += next >= count || each != objects[next++];
    CHECK(next == count && wrong == 0);
    while ((object = [enumerator nextObject]) != nil)
        next--;
    CHECK(next == 0);
    next = count;
    for (id each in [set reverseObjectEnumerator])
        wrong += next == 0 || each != objects[--next];
    CHECK(next == 0 && wrong == 0);
    [set enumerateObjectsUsingBlock:^(id each, NSUInteger index, BOOL *stop) {
      wrong += index != next || each != objects[index];
      *stop = ++next == 5;
    }];
    CHECK(next == (count < 5 ? count : 5) && wrong == 0);
    next = count;
    [set enumerateObjectsWithOptions:NSEnumerationReverse
                          usingBlock:^(id each, NSUInteger index, BOOL *stop) {
                            (void)stop;
                            wrong += index != --next || each != objects[index];
                          }];
    CHECK(next == 0 && wrong == 0);
    CHECK([set indexOfObjectPassingTest:^BOOL(id each, NSUInteger index, BOOL *stop) {
            (void)index;
            (void)stop;
            return count > 0 && each == objects[count / 2];
          }] == (count == 0 ? NSNotFound : count / 2));
    CHECK([set indexOfObjectWithOptions:NSEnumerationReverse
                            passingTest:^BOOL(id each, NSUInteger index, BOOL *stop) {
                              (void)each;
                              (void)index;
                              (void)stop;
                              return YES;
                            }] == (count == 0 ? NSNotFound : count - 1));
    [set getObjects:list range:part];
    CHECK(memcmp(list, objects + part.location, part.length * sizeof(id)) == 0);

    /* The two views. */
    CHECK([array count] == count && [plain count] == count);
    CHECK([array isEqualToArray:[NSArray arrayWithObjects:objects count:count]]);
    CHECK([plain isEqualToSet:[NSSet setWithObjects:objects count:count]]);

    CHECK([set isEqualToOrderedSet:set] && [set intersectsOrderedSet:set] == (count > 0));
    CHECK([set intersectsSet:plain] == (count > 0) && [set isSubsetOfSet:plain]);
    CHECK([set isSubsetOfOrderedSet:set] && ![set intersectsSet:[NSSet setWithObject:missing]]);
    CHECK([set isSubsetOfSet:[NSSet set]] == (count == 0));
    CHECK(count < 2 || ![set isEqual:[set reversedOrderedSet]]);
    CHECK([[[set reversedOrderedSet] reversedOrderedSet] isEqual:set]);
    CHECK([[set sortedArrayUsingComparator:by_value()]
        isEqualToArray:[array sortedArrayUsingComparator:by_value()]]);
    CHECK([[set sortedArrayWithOptions:NSSortStable usingComparator:by_value()] count] == count);
    CHECK([[set valueForKey:@"value"] count] == count &&
          [[set valueForKey:@"value"] isKindOfClass:[NSOrderedSet class]]);

    NSOrderedSet *const copy = [[set copy] autorelease];
    NSMutableOrderedSet *const mutable = [[set mutableCopy] autorelease];
    CHECK(holds(copy, objects, count) && holds(mutable, objects, count));
    CHECK([copy isEqual:set] && [set isEqual:mutable] && [set hash] == [copy hash]);
    [mutable addObject:missing];
    CHECK([mutable count] == count + 1 && ![set isEqual:mutable] && [set count] == count);
    CHECK(!changes || (id)copy != (id)set || count == 0);
    NSOrderedSet *const deep = [[[NSOrderedSet alloc] initWithOrderedSet:set
                                                               copyItems:YES] autorelease];
    CHECK([deep isEqual:set] && (count == 0 || deep[0] != objects[0]));
}

static void reading(void)
{
    static const NSUInteger counts[] = {0, 1, 2, 8, 9, 10, 33, 200};

    for (size_t c = 0; c < COUNT_OF(counts); c++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
        NSUInteger const count = counts[c];
        id objects[200], backwards[200];

        for (NSUInteger i = 0; i < count; i++)
            objects[i] = backwards[count - 1 - i] = [Item item:(long)((i * 7919 + 3) % 1009)];
        for (size_t k = 0; k < COUNT_OF(kinds); k++) {
            int const before = failures;

            reading_one(kinds[k].make(objects, count), kinds[k].backwards ? backwards : objects,
                        count, kinds[k].changes);
            if (failures != before)
                printf("ordered sets: %s with %lu objects\n", kinds[k].name, (unsigned long)count);
        }
        [pool drain];
    }
}

struct model {
    id objects[300];
    NSUInteger count;
};

static NSUInteger model_find(struct model const *model, id object)
{
    for (NSUInteger i = 0; i < model->count; i++)
        if ([model->objects[i] isEqual:object])
            return i;
    return NSNotFound;
}

static void model_remove(struct model *model, NSUInteger index)
{
    model->count--;
    memmove(model->objects + index, model->objects + index + 1,
            (model->count - index) * sizeof(id));
}

/* As documented: an object that is there stays where it is. */
static void model_insert(struct model *model, id object, NSUInteger index)
{
    if (model_find(model, object) != NSNotFound)
        return;
    memmove(model->objects + index + 1, model->objects + index,
            (model->count - index) * sizeof(id));
    model->objects[index] = object;
    model->count++;
}

static void change(NSMutableOrderedSet *set, struct model *model, uint32_t *seed)
{
    NSUInteger const count = model->count;
    NSUInteger const at = random_below(seed, (uint32_t)count + 1);
    NSUInteger const length = random_below(seed, (uint32_t)(count - at) + 1);
    NSRange const range = NSMakeRange(at, length > 12 ? 12 : length);
    NSUInteger const other = count == 0 ? 0 : random_below(seed, (uint32_t)count);
    Item *const object = [Item item:(long)random_below(seed, 150)];
    id some[40], held;
    NSArray *list;
    uint32_t const what = random_below(seed, 60);

    for (size_t i = 0; i < COUNT_OF(some); i++)
        some[i] = [Item item:(long)random_below(seed, 150)];
    list = [NSArray arrayWithObjects:some count:COUNT_OF(some)];
    /* The model does not retain, and is changed after the set. */
    [NSArray arrayWithObjects:model->objects count:count];
    switch (what) {
    case 0:
        [set removeAllObjects];
        model->count = 0;
        break;
    case 1:
    case 2:
        [set removeObjectsInRange:range];
        for (NSUInteger i = 0; i < range.length; i++)
            model_remove(model, range.location);
        break;
    case 3:
    case 4:
        [set addObjectsFromArray:list];
        for (id each in list)
            model_insert(model, each, model->count);
        break;
    case 5:
        [set addObjects:some count:3];
        for (int i = 0; i < 3; i++)
            model_insert(model, some[i], model->count);
        break;
    case 6:
    case 7:
        if (what == 6)
            [set minusSet:[NSSet setWithArray:list]];
        else
            [set removeObjectsInArray:list];
        for (id each in list)
            if (model_find(model, each) != NSNotFound)
                model_remove(model, model_find(model, each));
        break;
    case 8:
    case 9:
        if (what == 8)
            [set intersectSet:[NSSet setWithArray:list]];
        else
            [set intersectOrderedSet:[NSOrderedSet orderedSetWithArray:list]];
        for (NSUInteger i = count; i > 0; i--)
            if (![list containsObject:model->objects[i - 1]])
                model_remove(model, i - 1);
        break;
    case 10:
        [set minusOrderedSet:[NSOrderedSet orderedSetWithArray:list]];
        for (id each in list)
            if (model_find(model, each) != NSNotFound)
                model_remove(model, model_find(model, each));
        break;
    case 11:
        [set unionOrderedSet:[NSOrderedSet orderedSetWithArray:list]];
        for (id each in list)
            model_insert(model, each, model->count);
        break;
    case 12:
    case 13:
    case 14:
        if (count == 0)
            break;
        [set exchangeObjectAtIndex:other withObjectAtIndex:at % count];
        held = model->objects[other];
        model->objects[other] = model->objects[at % count];
        model->objects[at % count] = held;
        break;
    case 15:
    case 16:
    case 17:
        /* Assumed: an object that is somewhere else stays there, and nothing is replaced. */
        if (count == 0)
            break;
        [set replaceObjectAtIndex:other withObject:object];
        if (model_find(model, object) == NSNotFound || model_find(model, object) == other)
            model->objects[other] = object;
        break;
    case 18: {
        BOOL const all = random_below(seed, 2) == 0;
        NSRange const sorted = all ? NSMakeRange(0, count) : range;

        if (all)
            [set sortUsingComparator:by_value()];
        else
            [set sortRange:sorted options:NSSortStable usingComparator:by_value()];
        for (NSUInteger i = sorted.location + 1; i < NSMaxRange(sorted); i++)
            for (NSUInteger j = i;
                 j > sorted.location &&
                 [model->objects[j - 1] compare:model->objects[j]] == NSOrderedDescending;
                 j--) {
                held = model->objects[j];
                model->objects[j] = model->objects[j - 1];
                model->objects[j - 1] = held;
            }
        break;
    }
    case 19:
        [set unionSet:[NSSet setWithObject:object]];
        model_insert(model, object, model->count);
        break;
    case 20:
        [set setObject:object atIndex:count];
        model_insert(model, object, count);
        break;
    default:
        if (what % 4 == 0 && count > 0) {
            [set removeObjectAtIndex:other];
            model_remove(model, other);
        }
        else if (what % 4 == 1) {
            [set removeObject:object];
            if (model_find(model, object) != NSNotFound)
                model_remove(model, model_find(model, object));
        }
        else if (what % 4 == 2) {
            [set insertObject:object atIndex:at];
            model_insert(model, object, at);
        }
        else {
            [set addObject:object];
            model_insert(model, object, count);
        }
        break;
    }
}

static void changing(void)
{
    for (size_t k = 0; k < COUNT_OF(kinds); k++) {
        if (!kinds[k].changes)
            continue;

        NSAutoreleasePool *const outer = [[NSAutoreleasePool alloc] init];
        struct model model = {.count = 0};
        uint32_t seed = 77 + (uint32_t)k;
        NSMutableOrderedSet *set;
        int wrong = 0;

        set = (NSMutableOrderedSet *)kinds[k].make(NULL, 0);
        for (int i = 0; i < 5000 && wrong == 0; i++) {
            NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

            change(set, &model, &seed);
            if (i % 4 == 0)
                wrong = !holds(set, model.objects, model.count);
            [pool drain];
        }
        CHECK(wrong == 0);
        if (wrong)
            printf("ordered sets: %s after changes\n", kinds[k].name);
        [outer drain];
    }

    /* The two views follow the ordered set. Documented for -array and -set. */
    NSMutableOrderedSet *const set = [NSMutableOrderedSet orderedSetWithObjects:@"a", @"b", nil];
    NSArray *const array = [set array];
    NSSet *const plain = [set set];
    NSOrderedSet *const backwards = [set reversedOrderedSet];
    [set addObject:@"c"];
    CHECK([array isEqual:(@[ @"a", @"b", @"c" ])] && [plain containsObject:@"c"]);
    /* Assumed. */
    CHECK([backwards count] == 2);
    [set replaceObjectsInRange:NSMakeRange(0, 2)
                   withObjects:(id const[]){@"x", @"c", @"y"}
                         count:3];
    CHECK([set containsObject:@"x"] && [set containsObject:@"c"] && [set containsObject:@"y"] &&
          ![set containsObject:@"a"]);
}

@interface ProbeBareOrderedSet : NSOrderedSet
@end
@implementation ProbeBareOrderedSet
@end

static void creating(void)
{
    id const objects[] = {@"a", @"b", @"c"};
    NSArray *const twice = @[ @"a", @"b", @"a", @"c", @"b" ];
    NSMutableOrderedSet *const mutable = [NSMutableOrderedSet orderedSetWithArray:twice];
    NSOrderedSet *const set = [NSOrderedSet orderedSetWithArray:twice];
    id const nothing = nil;

    CHECK(holds(set, objects, 3) && holds(mutable, objects, 3));
    /* The names are documented and the texts assumed. */
    CHECK_RAISES(
        "NSRangeException: *** -[__NSOrderedSetI objectAtIndex:]: index 3 beyond bounds [0 .. 2]",
        (void)[set objectAtIndex:3]);
    CHECK_RAISES(
        "NSRangeException: *** -[__NSOrderedSetM insertObject:atIndex:]: index 4 beyond bounds "
        "[0 .. 2]",
        [mutable insertObject:@"x" atIndex:4]);
    CHECK_RAISES(
        "NSInvalidArgumentException: *** -[__NSOrderedSetM insertObject:atIndex:]: object cannot "
        "be nil",
        [mutable insertObject:nothing atIndex:0]);
    CHECK_RAISES(
        "NSRangeException: *** -[__NSOrderedSetM removeObjectAtIndex:]: index 3 beyond bounds "
        "[0 .. 2]",
        [mutable removeObjectAtIndex:3]);
    CHECK_RAISES(
        "NSInvalidArgumentException: *** -[NSOrderedSet count]: method only defined for abstract "
        "class.  Define -[ProbeBareOrderedSet count]!",
        (void)[[[[ProbeBareOrderedSet alloc] init] autorelease] count]);
    CHECK_RAISES("NSGenericException: *** Collection <__NSOrderedSetM: %p> was mutated while being "
                 "enumerated.",
                 for (id each in mutable)[mutable removeObject:each]);
    CHECK(strcmp(object_getClassName(set), "__NSOrderedSetI") == 0);
    CHECK(strcmp(object_getClassName(mutable), "__NSOrderedSetM") == 0);
    CHECK(holds([NSOrderedSet orderedSetWithObjects:@"a", @"b", @"c", nil], objects, 3));
    CHECK(holds([[[NSOrderedSet alloc] initWithObjects:@"a", nil] autorelease], objects, 1));
    CHECK(holds([NSOrderedSet orderedSetWithObject:@"a"], objects, 1));
    CHECK(holds([[[NSMutableOrderedSet alloc] initWithObject:@"a"] autorelease], objects, 1));
    CHECK(holds([NSOrderedSet orderedSetWithOrderedSet:set], objects, 3));
    CHECK(holds([NSOrderedSet orderedSetWithOrderedSet:set range:NSMakeRange(1, 2) copyItems:NO],
                objects + 1, 2));
    CHECK(holds([NSOrderedSet orderedSetWithArray:twice range:NSMakeRange(0, 3) copyItems:NO],
                objects, 2));
    CHECK(holds([[[NSOrderedSet alloc] initWithArray:twice range:NSMakeRange(1, 1)
                                           copyItems:YES] autorelease],
                objects + 1, 1));
    CHECK([[NSOrderedSet orderedSetWithSet:[NSSet setWithArray:twice]] count] == 3);
    CHECK([[NSOrderedSet orderedSetWithSet:[NSSet setWithArray:twice] copyItems:YES] count] == 3);
    CHECK([[[[NSOrderedSet alloc] initWithSet:[NSSet set]] autorelease] count] == 0);
    CHECK([[NSMutableOrderedSet orderedSetWithCapacity:9] count] == 0);
    CHECK([[NSOrderedSet orderedSet] count] == 0);
    CHECK([[[set copy] autorelease] isEqual:set] && ![set isEqual:@[]] && ![set isEqual:nothing]);
    CHECK(object_getClass([ProbeOrderedSet orderedSetWithArray:twice]) == [ProbeOrderedSet class]);
    CHECK(object_getClass([ProbeMutableOrderedSet orderedSetWithArray:twice]) ==
          [ProbeMutableOrderedSet class]);
    CHECK([set indexOfObject:@"b"
                inSortedRange:NSMakeRange(0, 3)
                      options:NSBinarySearchingFirstEqual
              usingComparator:^NSComparisonResult(id one, id two) {
                return [(NSString *)one compare:two];
              }] == 1);
    /* Assumed. */
    CHECK(same_text([set description], @"{(\n    a,\n    b,\n    c\n)}"));
}

static void releasing(void)
{
    NSMutableOrderedSet *const set = [NSMutableOrderedSet orderedSet];
    long const before = living;
    int __block wrong = 0;

    for (int i = 0; i < 30; i++) {
        Item *const item = [[Item alloc] init];

        item->_value = i;
        [set addObject:item];
        [item release];
    }
    on_dealloc = ^(Item *item) {
      for (id each in set)
          wrong += each == item;
    };
    [set removeObjectAtIndex:3];
    [set removeObjectsInRange:NSMakeRange(3, 4)];
    [set replaceObjectAtIndex:0 withObject:@"x"];
    CHECK(living == before + 24);
    [set removeAllObjects];
    CHECK(living == before && wrong == 0);
    on_dealloc = nil;
}

struct tally ordered_checks(void)
{
    creating();
    reading();
    changing();
    releasing();
    return (struct tally){checks, failures};
}
