/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The methods of arrays and ordered sets that take or give an index set. CoreFoundation has the
 * classes and cannot name NSIndexSet, so these are Foundation's (ADR-329). They use only the public
 * methods, so they work on every subclass.
 */

#include "FoundationPrivate.h"

#include <stdlib.h>

typedef void (^ObjectBlock)(id object, NSUInteger index, BOOL *stop);
typedef BOOL (^ObjectTest)(id object, NSUInteger index, BOOL *stop);

/* More changes than this are made in one pass over the whole collection. */
#define FEW 8

#pragma mark Checks

static void checkArgument(id self, SEL selector, const void *argument, const char *what)
{
    if (argument == NULL)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: %s cannot be nil",
                 object_getClassName(self), sel_getName(selector), what);
}

static void checkIndexes(id self, SEL selector, NSIndexSet *indexes, NSUInteger count)
{
    checkArgument(self, selector, indexes, "index set");
    if ([indexes count] == 0 || [indexes lastIndex] < count)
        return;
    if (count == 0)
        _NSRaise(
            NSRangeException, @"*** -[%s %s]: index %lu in index set beyond bounds for empty array",
            object_getClassName(self), sel_getName(selector), (unsigned long)[indexes lastIndex]);
    _NSRaise(NSRangeException, @"*** -[%s %s]: index %lu in index set beyond bounds [0 .. %lu]",
             object_getClassName(self), sel_getName(selector), (unsigned long)[indexes lastIndex],
             (unsigned long)count - 1);
}

static void checkCounts(id self, SEL selector, NSArray *objects, NSIndexSet *indexes)
{
    checkArgument(self, selector, indexes, "index set");
    if ([objects count] != [indexes count])
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[%s %s]: count of array (%lu) differs from count of index set (%lu)",
                 object_getClassName(self), sel_getName(selector), (unsigned long)[objects count],
                 (unsigned long)[indexes count]);
}

/* Each index has to be there when the objects before it are in. */
static void checkInsertions(id self, SEL selector, NSArray *objects, NSIndexSet *indexes,
                            NSUInteger count)
{
    checkCounts(self, selector, objects, indexes);
    if ([indexes count] > 0 && [indexes lastIndex] >= count + [indexes count])
        checkIndexes(self, selector, indexes, count + [indexes count]);
}

#pragma mark Lists

static void freeList(id **list)
{
    free(*list);
}

static id *createList(id self, SEL selector, NSUInteger count)
{
    id *const list =
        count > NSIntegerMax / sizeof(id) ? NULL : malloc((count == 0 ? 1 : count) * sizeof(id));

    if (list == NULL)
        _NSRaise(NSMallocException, @"*** -[%s %s]: no memory for %lu objects",
                 object_getClassName(self), sel_getName(selector), (unsigned long)count);
    return list;
}

#define OBJECT_LIST(name, count)                                                                   \
    __attribute__((cleanup(freeList))) id *const name = createList(self, _cmd, count)

/* `self` is an array or an ordered set, which have -getObjects:range: in common. */
static NSArray *objectsAt(NSArray *self, SEL _cmd, NSIndexSet *indexes)
{
    checkIndexes(self, _cmd, indexes, [self count]);
    OBJECT_LIST(objects, [indexes count]);
    id *const list = objects;
    __block NSUInteger filled = 0;

    [indexes enumerateRangesUsingBlock:^(NSRange range, BOOL *stop) {
      (void)stop;
      [self getObjects:list + filled range:range];
      filled += range.length;
    }];
    return [NSArray arrayWithObjects:list count:filled];
}

/* The objects of `self` with the others at the indexes, which are those of the result. */
static NSArray *withInserted(NSArray *self, SEL _cmd, NSArray *others, NSIndexSet *indexes)
{
    NSUInteger const count = [self count], all = count + [indexes count];
    OBJECT_LIST(objects, all);
    id *const list = objects;
    __block NSUInteger mine = 0, theirs = 0;

    [indexes enumerateRangesUsingBlock:^(NSRange range, BOOL *stop) {
      NSUInteger const before = range.location - theirs - mine;

      (void)stop;
      [self getObjects:list + mine + theirs range:NSMakeRange(mine, before)];
      mine += before;
      [others getObjects:list + mine + theirs range:NSMakeRange(theirs, range.length)];
      theirs += range.length;
    }];
    [self getObjects:list + mine + theirs range:NSMakeRange(mine, count - mine)];
    return [NSArray arrayWithObjects:list count:all];
}

#pragma mark Enumeration

static void eachAt(NSArray *self, NSIndexSet *indexes, NSEnumerationOptions options,
                   ObjectBlock block)
{
    [indexes enumerateIndexesWithOptions:options
                              usingBlock:^(NSUInteger index, BOOL *stop) {
                                block([self objectAtIndex:index], index, stop);
                              }];
}

static NSUInteger firstAt(NSArray *self, NSIndexSet *indexes, NSEnumerationOptions options,
                          ObjectTest test)
{
    return [indexes indexWithOptions:options
                         passingTest:^BOOL(NSUInteger index, BOOL *stop) {
                           return test([self objectAtIndex:index], index, stop);
                         }];
}

static NSIndexSet *allAt(NSArray *self, NSIndexSet *indexes, NSEnumerationOptions options,
                         ObjectTest test)
{
    return [indexes indexesWithOptions:options
                           passingTest:^BOOL(NSUInteger index, BOOL *stop) {
                             return test([self objectAtIndex:index], index, stop);
                           }];
}

/* Through the enumeration of the collection, which sees a change. */
static NSIndexSet *allPassing(NSArray *self, NSEnumerationOptions options, ObjectTest test)
{
    NSMutableIndexSet *const passed = [NSMutableIndexSet indexSet];
    BOOL const concurrent = (options & NSEnumerationConcurrent) != 0;

    [self enumerateObjectsWithOptions:options
                           usingBlock:^(id object, NSUInteger index, BOOL *stop) {
                             if (!test(object, index, stop))
                                 return;
                             if (concurrent) {
                                 @synchronized(passed) {
                                     [passed addIndex:index];
                                 }
                             }
                             else {
                                 [passed addIndex:index];
                             }
                           }];
    return [[passed copy] autorelease];
}

@implementation NSArray (NSIndexSets)

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    return objectsAt(self, _cmd, indexes);
}

- (void)enumerateObjectsAtIndexes:(NSIndexSet *)s
                          options:(NSEnumerationOptions)opts
                       usingBlock:(NS_NOESCAPE ObjectBlock)block
{
    checkArgument(self, _cmd, block, "block");
    checkIndexes(self, _cmd, s, [self count]);
    eachAt(self, s, opts, block);
}

- (NSUInteger)indexOfObjectAtIndexes:(NSIndexSet *)s
                             options:(NSEnumerationOptions)opts
                         passingTest:(NS_NOESCAPE ObjectTest)predicate
{
    checkArgument(self, _cmd, predicate, "predicate");
    checkIndexes(self, _cmd, s, [self count]);
    return firstAt(self, s, opts, predicate);
}

- (NSIndexSet *)indexesOfObjectsPassingTest:(NS_NOESCAPE ObjectTest)predicate
{
    checkArgument(self, _cmd, predicate, "predicate");
    return allPassing(self, 0, predicate);
}

- (NSIndexSet *)indexesOfObjectsWithOptions:(NSEnumerationOptions)opts
                                passingTest:(NS_NOESCAPE ObjectTest)predicate
{
    checkArgument(self, _cmd, predicate, "predicate");
    return allPassing(self, opts, predicate);
}

- (NSIndexSet *)indexesOfObjectsAtIndexes:(NSIndexSet *)s
                                  options:(NSEnumerationOptions)opts
                              passingTest:(NS_NOESCAPE ObjectTest)predicate
{
    checkArgument(self, _cmd, predicate, "predicate");
    checkIndexes(self, _cmd, s, [self count]);
    return allAt(self, s, opts, predicate);
}

@end

@implementation NSMutableArray (NSIndexSets)

- (void)insertObjects:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    NSUInteger const count = [self count];

    checkInsertions(self, _cmd, objects, indexes, count);
    if ([indexes count] <= FEW) {
        NSArray *const others = [[objects copy] autorelease];
        __block NSUInteger next = 0;

        [indexes enumerateIndexesUsingBlock:^(NSUInteger index, BOOL *stop) {
          (void)stop;
          [self insertObject:[others objectAtIndex:next++] atIndex:index];
        }];
        return;
    }
    [self setArray:withInserted(self, _cmd, objects, indexes)];
}

- (void)removeObjectsAtIndexes:(NSIndexSet *)indexes
{
    NSUInteger const count = [self count];
    __block NSUInteger ranges = 0;

    checkIndexes(self, _cmd, indexes, count);
    [indexes enumerateRangesUsingBlock:^(NSRange range, BOOL *stop) {
      (void)range;
      *stop = ++ranges > FEW;
    }];
    if (ranges <= FEW) {
        [indexes enumerateRangesWithOptions:NSEnumerationReverse
                                 usingBlock:^(NSRange range, BOOL *stop) {
                                   (void)stop;
                                   [self removeObjectsInRange:range];
                                 }];
        return;
    }
    NSMutableIndexSet *const others =
        [NSMutableIndexSet indexSetWithIndexesInRange:NSMakeRange(0, count)];
    [others removeIndexes:indexes];
    [self setArray:objectsAt(self, _cmd, others)];
}

- (void)replaceObjectsAtIndexes:(NSIndexSet *)indexes withObjects:(NSArray *)objects
{
    NSArray *const others = [[objects copy] autorelease];
    __block NSUInteger next = 0;

    checkCounts(self, _cmd, objects, indexes);
    checkIndexes(self, _cmd, indexes, [self count]);
    [indexes enumerateIndexesUsingBlock:^(NSUInteger index, BOOL *stop) {
      (void)stop;
      [self replaceObjectAtIndex:index withObject:[others objectAtIndex:next++]];
    }];
}

@end

/* The methods of an ordered set that the functions above use are the same as an array's. */
#define AS_ARRAY(set) ((NSArray *)(id)(set))

@implementation NSOrderedSet (NSIndexSets)

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    return objectsAt(AS_ARRAY(self), _cmd, indexes);
}

- (void)enumerateObjectsAtIndexes:(NSIndexSet *)s
                          options:(NSEnumerationOptions)opts
                       usingBlock:(NS_NOESCAPE ObjectBlock)block
{
    checkArgument(self, _cmd, block, "block");
    checkIndexes(self, _cmd, s, [self count]);
    eachAt(AS_ARRAY(self), s, opts, block);
}

- (NSUInteger)indexOfObjectAtIndexes:(NSIndexSet *)s
                             options:(NSEnumerationOptions)opts
                         passingTest:(NS_NOESCAPE ObjectTest)predicate
{
    checkArgument(self, _cmd, predicate, "predicate");
    checkIndexes(self, _cmd, s, [self count]);
    return firstAt(AS_ARRAY(self), s, opts, predicate);
}

- (NSIndexSet *)indexesOfObjectsPassingTest:(NS_NOESCAPE ObjectTest)predicate
{
    checkArgument(self, _cmd, predicate, "predicate");
    return allPassing(AS_ARRAY(self), 0, predicate);
}

- (NSIndexSet *)indexesOfObjectsWithOptions:(NSEnumerationOptions)opts
                                passingTest:(NS_NOESCAPE ObjectTest)predicate
{
    checkArgument(self, _cmd, predicate, "predicate");
    return allPassing(AS_ARRAY(self), opts, predicate);
}

- (NSIndexSet *)indexesOfObjectsAtIndexes:(NSIndexSet *)s
                                  options:(NSEnumerationOptions)opts
                              passingTest:(NS_NOESCAPE ObjectTest)predicate
{
    checkArgument(self, _cmd, predicate, "predicate");
    checkIndexes(self, _cmd, s, [self count]);
    return allAt(AS_ARRAY(self), s, opts, predicate);
}

@end

/* Everything in the set in this order. The objects are different. */
static void setOrder(NSMutableOrderedSet *self, SEL _cmd, NSArray *order)
{
    NSUInteger const count = [order count];
    OBJECT_LIST(objects, count);

    [order getObjects:objects range:NSMakeRange(0, count)];
    [self replaceObjectsInRange:NSMakeRange(0, [self count]) withObjects:objects count:count];
}

@implementation NSMutableOrderedSet (NSIndexSets)

/* An object that is in the set stays where it is, as with insertObject:atIndex:, and those after it
   come one place earlier. */
- (void)insertObjects:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    NSMutableOrderedSet *const others = [NSMutableOrderedSet orderedSet];
    NSMutableIndexSet *const places = [NSMutableIndexSet indexSet];
    __block NSUInteger next = 0;

    checkInsertions(self, _cmd, objects, indexes, [self count]);
    [indexes enumerateIndexesUsingBlock:^(NSUInteger index, BOOL *stop) {
      id const object = [objects objectAtIndex:next++];

      (void)stop;
      if ([self containsObject:object] || [others containsObject:object])
          return;
      [others addObject:object];
      [places addIndex:index - (next - [others count])];
    }];
    if ([places count] > FEW) {
        setOrder(self, _cmd, withInserted(AS_ARRAY(self), _cmd, AS_ARRAY(others), places));
        return;
    }
    next = 0;
    [places enumerateIndexesUsingBlock:^(NSUInteger index, BOOL *stop) {
      (void)stop;
      [self insertObject:[others objectAtIndex:next++] atIndex:index];
    }];
}

- (void)removeObjectsAtIndexes:(NSIndexSet *)indexes
{
    checkIndexes(self, _cmd, indexes, [self count]);
    [self removeObjectsInArray:[self objectsAtIndexes:indexes]];
}

- (void)replaceObjectsAtIndexes:(NSIndexSet *)indexes withObjects:(NSArray *)objects
{
    NSArray *const others = [[objects copy] autorelease];
    __block NSUInteger next = 0;

    checkCounts(self, _cmd, objects, indexes);
    checkIndexes(self, _cmd, indexes, [self count]);
    [indexes enumerateIndexesUsingBlock:^(NSUInteger index, BOOL *stop) {
      (void)stop;
      [self replaceObjectAtIndex:index withObject:[others objectAtIndex:next++]];
    }];
}

/* `idx` is an index of the set without the objects that move. */
- (void)moveObjectsAtIndexes:(NSIndexSet *)indexes toIndex:(NSUInteger)idx
{
    NSUInteger const count = [self count];
    NSArray *moved;

    checkIndexes(self, _cmd, indexes, count);
    if (idx > count - [indexes count])
        _NSRaise(NSRangeException, @"*** -[%s %s]: index %lu beyond bounds [0 .. %lu]",
                 object_getClassName(self), sel_getName(_cmd), (unsigned long)idx,
                 (unsigned long)(count - [indexes count]));
    moved = [self objectsAtIndexes:indexes];
    [self removeObjectsInArray:moved];
    [self insertObjects:moved
              atIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(idx, [moved count])]];
}

@end
