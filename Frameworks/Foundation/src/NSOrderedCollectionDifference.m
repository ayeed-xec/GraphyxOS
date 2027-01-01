/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Ordered collection changes and differences, with the difference methods of arrays and ordered
 * sets. The search is in NSCollectionDifferenceCore.c; the difference turns the other collection
 * into the receiver, like Apple's.
 */

#include "FoundationPrivate.h"
#include "NSCollectionDifferenceCore.h"

#include <objc/runtime.h>
#include <stdlib.h>
#include <string.h>

@class NSOrderedCollectionDifference;

#pragma mark Change

@implementation NSOrderedCollectionChange {
    id _object;
    NSCollectionChangeType _changeType;
    NSUInteger _index;
    NSUInteger _associatedIndex;
}

+ (NSOrderedCollectionChange *)changeWithObject:(id)anObject
                                           type:(NSCollectionChangeType)type
                                          index:(NSUInteger)index
{
    return [[[self alloc] initWithObject:anObject type:type index:index] autorelease];
}

+ (NSOrderedCollectionChange *)changeWithObject:(id)anObject
                                           type:(NSCollectionChangeType)type
                                          index:(NSUInteger)index
                                associatedIndex:(NSUInteger)associatedIndex
{
    return [[[self alloc] initWithObject:anObject
                                    type:type
                                   index:index
                         associatedIndex:associatedIndex] autorelease];
}

- (instancetype)initWithObject:(id)anObject
                          type:(NSCollectionChangeType)type
                         index:(NSUInteger)index
{
    return [self initWithObject:anObject type:type index:index associatedIndex:NSNotFound];
}

- (instancetype)initWithObject:(id)anObject
                          type:(NSCollectionChangeType)type
                         index:(NSUInteger)index
               associatedIndex:(NSUInteger)associatedIndex
{
    if (type != NSCollectionChangeInsert && type != NSCollectionChangeRemove) {
        [self release];
        _NSRaise(NSInvalidArgumentException, @"Invalid type for change");
    }
    self = [super init];
    if (self != nil) {
        _object = [anObject retain];
        _changeType = type;
        _index = index;
        _associatedIndex = associatedIndex;
    }
    return self;
}

- (void)dealloc
{
    [_object release];
    [super dealloc];
}

- (id)object
{
    return _object;
}

- (NSCollectionChangeType)changeType
{
    return _changeType;
}

- (NSUInteger)index
{
    return _index;
}

- (NSUInteger)associatedIndex
{
    return _associatedIndex;
}

- (BOOL)isEqual:(id)other
{
    if (other == self)
        return YES;
    if (![other isKindOfClass:[NSOrderedCollectionChange class]])
        return NO;
    NSOrderedCollectionChange *const change = other;
    if (_changeType != [change changeType] || _index != [change index] ||
        _associatedIndex != [change associatedIndex])
        return NO;
    id const object = [change object];
    if (_object == object)
        return YES;
    return _object != nil && [object isEqual:_object];
}

- (NSUInteger)hash
{
    NSUInteger hash = _index;
    hash = hash * 31u + _associatedIndex;
    hash = hash * 31u + (NSUInteger)_changeType;
    return hash ^ ([_object hash] * (NSUInteger)0x9e3779b9u);
}

- (NSString *)debugDescription
{
    NSString *const kind = _changeType == NSCollectionChangeInsert ? @"insertion" : @"removal";
    NSMutableString *const text = [NSMutableString string];
    [text appendFormat:@"<%@: %p>(%@", NSStringFromClass(object_getClass(self)), self, kind];
    if (_object != nil)
        [text appendFormat:@" of object <%s: %p>", object_getClassName(_object), _object];
    [text appendFormat:@" at index %lu", (unsigned long)_index];
    if (_associatedIndex != NSNotFound)
        [text appendFormat:@" associated with index %lu", (unsigned long)_associatedIndex];
    [text appendString:@")"];
    return text;
}

@end

#pragma mark Difference

/* Orders changes by index; changes with the same index keep the order of the input. */
static NSInteger compareChangeIndex(id first, id second, void *context)
{
    NSUInteger const left = [(NSOrderedCollectionChange *)first index];
    NSUInteger const right = [(NSOrderedCollectionChange *)second index];
    return left < right ? NSOrderedAscending : (left > right ? NSOrderedDescending : NSOrderedSame);
}

/* A new array, owned by the caller. */
static NSMutableArray *sortedChanges(NSArray *changes)
{
    NSUInteger const count = [changes count];
    NSMutableArray *result = nil;
    if (count == 0)
        return [[NSMutableArray alloc] init];
    id *buffer = malloc(count * sizeof(id));
    id *scratch = malloc(count * sizeof(id));
    if (buffer == NULL || scratch == NULL) {
        free(buffer);
        free(scratch);
        _NSRaise(NSMallocException,
                 @"*** -[NSOrderedCollectionDifference initWithChanges:]: "
                 @"no memory for %lu changes",
                 (unsigned long)count);
    }
    [changes getObjects:buffer range:NSMakeRange(0, count)];
    for (NSUInteger width = 1; width < count; width *= 2) {
        for (NSUInteger low = 0; low < count; low += 2 * width) {
            NSUInteger const middle = low + width < count ? low + width : count;
            NSUInteger const high = low + 2 * width < count ? low + 2 * width : count;
            NSUInteger left = low, right = middle, out = low;
            while (left < middle && right < high) {
                if (compareChangeIndex(buffer[left], buffer[right], NULL) != NSOrderedDescending)
                    scratch[out++] = buffer[left++];
                else
                    scratch[out++] = buffer[right++];
            }
            while (left < middle)
                scratch[out++] = buffer[left++];
            while (right < high)
                scratch[out++] = buffer[right++];
        }
        id *const swap = buffer;
        buffer = scratch;
        scratch = swap;
    }
    @try {
        result = [[NSMutableArray alloc] initWithObjects:buffer count:count];
    }
    @finally {
        free(buffer);
        free(scratch);
    }
    return result;
}

@implementation NSOrderedCollectionDifference {
    NSArray *_insertions;
    NSArray *_removals;
    id *_enumeration;
    NSUInteger _enumerationCount;
}

/* Fills a new difference. When it raises, the ivars set so far are released by -dealloc. */
static void loadChanges(NSOrderedCollectionDifference *self, NSArray *changes)
{
    NSArray *const sorted = sortedChanges(changes);
    NSMutableArray *const insertions = [NSMutableArray array];
    NSMutableArray *const removals = [NSMutableArray array];
    @try {
        for (NSOrderedCollectionChange *change in sorted) {
            if ([change changeType] == NSCollectionChangeInsert)
                [insertions addObject:change];
            else
                [removals addObject:change];
        }
    }
    @finally {
        [sorted release];
    }
    self->_insertions = [insertions copy];
    self->_removals = [removals copy];
    NSUInteger const insertionCount = [self->_insertions count];
    NSUInteger const removalCount = [self->_removals count];
    if (insertionCount + removalCount == 0)
        return;
    self->_enumeration = malloc((insertionCount + removalCount) * sizeof(id));
    if (self->_enumeration == NULL)
        _NSRaise(NSMallocException, @"*** -[NSOrderedCollectionDifference init]: no memory");
    /* Removals from the highest index down, then insertions from the lowest up. */
    NSUInteger position = 0;
    for (NSUInteger i = removalCount; i > 0; i--)
        self->_enumeration[position++] = [self->_removals objectAtIndex:i - 1];
    for (NSUInteger i = 0; i < insertionCount; i++)
        self->_enumeration[position++] = [self->_insertions objectAtIndex:i];
    self->_enumerationCount = position;
}

- (void)dealloc
{
    free(_enumeration);
    [_insertions release];
    [_removals release];
    [super dealloc];
}

/* Open question (f1d-probes.md, "difference init"): what -init gives on macOS. The designated
   initializer with nothing in it is the empty difference. */
- (instancetype)init
{
    return [self initWithInsertIndexes:[NSIndexSet indexSet]
                       insertedObjects:nil
                         removeIndexes:[NSIndexSet indexSet]
                        removedObjects:nil
                     additionalChanges:[NSArray array]];
}

- (instancetype)initWithChanges:(NSArray *)changes
{
    return [self initWithInsertIndexes:[NSIndexSet indexSet]
                       insertedObjects:nil
                         removeIndexes:[NSIndexSet indexSet]
                        removedObjects:nil
                     additionalChanges:changes != nil ? changes : [NSArray array]];
}

static NSMutableArray *changesForIndexes(NSIndexSet *indexes, NSArray *objects,
                                         NSCollectionChangeType type)
{
    NSMutableArray *const changes = [NSMutableArray arrayWithCapacity:[indexes count]];
    NSUInteger position = 0;
    for (NSUInteger index = [indexes firstIndex]; index != NSNotFound;
         index = [indexes indexGreaterThanIndex:index]) {
        id object = objects != nil ? [objects objectAtIndex:position] : nil;
        [changes addObject:[NSOrderedCollectionChange changeWithObject:object
                                                                  type:type
                                                                 index:index]];
        position++;
    }
    return changes;
}

- (instancetype)initWithInsertIndexes:(NSIndexSet *)inserts
                      insertedObjects:(NSArray *)insertedObjects
                        removeIndexes:(NSIndexSet *)removes
                       removedObjects:(NSArray *)removedObjects
                    additionalChanges:(NSArray *)changes
{
    NSString *problem = nil;
    if (inserts == nil || removes == nil)
        problem = @"*** -[NSOrderedCollectionDifference initWithInsertIndexes:...]: "
                  @"index sets cannot be nil";
    else if (insertedObjects != nil && [insertedObjects count] != [inserts count])
        problem = @"Count of inserted objects does not match count of inserted indexes";
    else if (removedObjects != nil && [removedObjects count] != [removes count])
        problem = @"Count of removed objects does not match count of removed indexes";
    else {
        /* Open question (f1d-probes.md, "difference init"): the exception of macOS for an
           element that is not a change, for two changes of one kind at one index, and for a
           move without its partner. Only the first is refused here. */
        for (id change in changes) {
            if (![change isKindOfClass:[NSOrderedCollectionChange class]]) {
                problem = @"*** -[NSOrderedCollectionDifference initWithInsertIndexes:...]: "
                          @"additional changes must be NSOrderedCollectionChange objects";
                break;
            }
        }
    }
    if (problem != nil) {
        [self release];
        _NSRaise(NSInvalidArgumentException, @"%@", problem);
    }
    self = [super init];
    if (self == nil)
        return nil;
    @try {
        NSMutableArray *const all =
            changesForIndexes(inserts, insertedObjects, NSCollectionChangeInsert);
        [all addObjectsFromArray:changesForIndexes(removes, removedObjects,
                                                   NSCollectionChangeRemove)];
        if (changes != nil)
            [all addObjectsFromArray:changes];
        loadChanges(self, all);
    }
    @catch (id exception) {
        [self release];
        @throw;
    }
    return self;
}

- (instancetype)initWithInsertIndexes:(NSIndexSet *)inserts
                      insertedObjects:(NSArray *)insertedObjects
                        removeIndexes:(NSIndexSet *)removes
                       removedObjects:(NSArray *)removedObjects
{
    return [self initWithInsertIndexes:inserts
                       insertedObjects:insertedObjects
                         removeIndexes:removes
                        removedObjects:removedObjects
                     additionalChanges:[NSArray array]];
}

- (NSArray *)insertions
{
    return _insertions;
}

- (NSArray *)removals
{
    return _removals;
}

- (BOOL)hasChanges
{
    return _enumerationCount > 0;
}

- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)state
                                  objects:(id *)buffer
                                    count:(NSUInteger)length
{
    (void)buffer;
    (void)length;
    if (state->state != 0)
        return 0;
    state->state = 1;
    state->mutationsPtr = &state->extra[0];
    state->extra[0] = 0;
    state->itemsPtr = _enumeration;
    return _enumerationCount;
}

- (NSOrderedCollectionDifference *)differenceByTransformingChangesWithBlock:
    (NSOrderedCollectionChange<id> *_Nonnull(NS_NOESCAPE ^)(
        NSOrderedCollectionChange<id> *_Nonnull))block
{
    if (block == nil)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: block cannot be nil",
                 object_getClassName(self), sel_getName(_cmd));
    /* Autoreleased: the block, or a nil from it, can raise. */
    NSMutableArray *const transformed = [NSMutableArray arrayWithCapacity:_enumerationCount];
    for (NSOrderedCollectionChange *change in _insertions)
        [transformed addObject:block(change)];
    for (NSOrderedCollectionChange *change in _removals)
        [transformed addObject:block(change)];
    return [[[[self class] alloc] initWithChanges:transformed] autorelease];
}

- (instancetype)inverseDifference
{
    NSMutableArray *const changes = [NSMutableArray arrayWithCapacity:_enumerationCount];
    for (NSOrderedCollectionChange *change in _insertions)
        [changes addObject:[NSOrderedCollectionChange changeWithObject:[change object]
                                                                  type:NSCollectionChangeRemove
                                                                 index:[change index]
                                                       associatedIndex:[change associatedIndex]]];
    for (NSOrderedCollectionChange *change in _removals)
        [changes addObject:[NSOrderedCollectionChange changeWithObject:[change object]
                                                                  type:NSCollectionChangeInsert
                                                                 index:[change index]
                                                       associatedIndex:[change associatedIndex]]];
    return [[[[self class] alloc] initWithChanges:changes] autorelease];
}

- (BOOL)isEqual:(id)other
{
    if (other == self)
        return YES;
    if (![other isKindOfClass:[NSOrderedCollectionDifference class]])
        return NO;
    NSOrderedCollectionDifference *const difference = other;
    return
        [_insertions isEqual:[difference insertions]] && [_removals isEqual:[difference removals]];
}

- (NSUInteger)hash
{
    return [_insertions hash] ^ ([_removals hash] * (NSUInteger)0x9e3779b9u);
}

static NSString *countText(NSUInteger count, NSString *noun)
{
    return [NSString
        stringWithFormat:@"%lu %@%@", (unsigned long)count, noun, count == 1 ? @"" : @"s"];
}

- (NSString *)description
{
    return [NSString stringWithFormat:@"<%@: %p>(%@, %@)", NSStringFromClass(object_getClass(self)),
                                      self, countText([_insertions count], @"insertion"),
                                      countText([_removals count], @"removal")];
}

- (NSString *)debugDescription
{
    return [NSString stringWithFormat:@"%@ ()", [self description]];
}

@end

#pragma mark Compute

/*
 * What the callbacks of the search share. An exception of -isEqual:, -hash or the block must
 * not unwind through the C search, which would lose its memory: it is kept here, the search is
 * told to stop, and the exception is thrown again when the search has returned.
 */
typedef struct {
    BOOL (^block)(id, id);
    id exception;
    bool stop;
} Comparison;

static bool compareObjects(const void *context, const void *left, const void *right)
{
    Comparison *const comparison = (Comparison *)context;
    id const first = (id)left;
    id const second = (id)right;

    if (comparison->stop)
        return false;
    @try {
        if (comparison->block != nil)
            return comparison->block(first, second) ? true : false;
        return first == second || [first isEqual:second];
    }
    @catch (id exception) {
        comparison->exception = [exception retain];
        comparison->stop = true;
    }
    return false;
}

static unsigned long hashObject(const void *context, const void *object)
{
    Comparison *const comparison = (Comparison *)context;

    if (comparison->stop)
        return 0;
    @try {
        return (unsigned long)[(id)object hash];
    }
    @catch (id exception) {
        comparison->exception = [exception retain];
        comparison->stop = true;
    }
    return 0;
}

static void addChanges(NSMutableArray *changes, const CollectionChangeRecord *records,
                       NSUInteger count, NSCollectionChangeType type)
{
    for (NSUInteger i = 0; i < count; i++) {
        NSUInteger const associated = records[i].associatedIndex == (unsigned long)-1
                                          ? NSNotFound
                                          : (NSUInteger)records[i].associatedIndex;
        NSOrderedCollectionChange *const change =
            [[NSOrderedCollectionChange alloc] initWithObject:(id)records[i].object
                                                         type:type
                                                        index:records[i].index
                                              associatedIndex:associated];
        @try {
            [changes addObject:change];
        }
        @finally {
            [change release];
        }
    }
}

static NSOrderedCollectionDifference *
differenceOfArrays(NSArray *receiver, NSArray *other,
                   NSOrderedCollectionDifferenceCalculationOptions options, BOOL (^block)(id, id))
{
    if (other == nil)
        _NSRaise(NSInvalidArgumentException, @"Cannot diff nil parameter");
    if (block != nil && (options & NSOrderedCollectionDifferenceCalculationInferMoves))
        _NSRaise(NSInvalidArgumentException,
                 @"Inferring moves is not supported when using a custom equivalence test");
    /* A callback can change either array. The copies keep every element alive and the counts
       as they were for the whole search; for an immutable array a copy is a retain. */
    NSArray *const from = [other copy];
    NSArray *const to = [receiver copy];
    Comparison comparison = {block, nil, false};
    CollectionDifferenceResult result = {NULL, 0, NULL, 0};
    CollectionDifferenceStatus status = CollectionDifferenceNoMemory;
    NSOrderedCollectionDifference *difference = nil;
    id *buffer = NULL;
    @try {
        NSUInteger const fromCount = [from count];
        NSUInteger const toCount = [to count];
        NSUInteger const count = fromCount + toCount;

        if (count >= fromCount && count <= SIZE_MAX / sizeof(id))
            buffer = malloc((count > 0 ? count : 1) * sizeof(id));
        if (buffer != NULL) {
            if (fromCount > 0)
                [from getObjects:buffer range:NSMakeRange(0, fromCount)];
            if (toCount > 0)
                [to getObjects:buffer + fromCount range:NSMakeRange(0, toCount)];
            status = CollectionDifferenceCompute(
                (const void *const *)buffer, (unsigned long)fromCount,
                (const void *const *)(buffer + fromCount), (unsigned long)toCount,
                (unsigned long)options, compareObjects, block != nil ? NULL : hashObject,
                &comparison, &comparison.stop, &result);
        }
        if (status == CollectionDifferenceDone) {
            /* The records point into the copies, which the changes then retain from. */
            NSMutableArray *const all =
                [NSMutableArray arrayWithCapacity:result.insertionCount + result.removalCount];
            addChanges(all, result.insertions, result.insertionCount, NSCollectionChangeInsert);
            addChanges(all, result.removals, result.removalCount, NSCollectionChangeRemove);
            difference = [[NSOrderedCollectionDifference alloc] initWithChanges:all];
        }
    }
    @finally {
        CollectionDifferenceFree(&result);
        free(buffer);
        [from release];
        [to release];
    }
    if (comparison.exception != nil) {
        [difference release];
        @throw [comparison.exception autorelease];
    }
    if (status != CollectionDifferenceDone)
        _NSRaise(NSMallocException, @"*** -[%s %s]: no memory for the difference",
                 object_getClassName(receiver), "differenceFromArray");
    return [difference autorelease];
}

/* A nil test has no answer for any pair. macOS crashes on it. */
static void checkEquivalenceTest(id self, SEL selector, id block)
{
    if (block == nil)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: equivalence test cannot be nil",
                 object_getClassName(self), sel_getName(selector));
}

#pragma mark Apply

/*
 * Measured (R200 `diff ... direct=`, `apply`, `manual`, `omit-apply`): the changes are applied
 * one after the other, removals from the highest index down and then insertions from the lowest
 * up. -arrayByApplyingDifference: gives nil when one of these steps cannot be done: a removal
 * at or past the end (`empty-to-one`, `numbers`), an insertion past the end (`insert-past-end`)
 * or without an object (`insert-nil`). The object of a removal is not compared with what is
 * removed (`remove-wrong-object`). -applyDifference: does the steps with no check before them,
 * so it raises what the collection raises (`reverse-omit`: "object cannot be nil").
 * Open question (f1d-probes.md, "apply"): two changes of one kind at one index, and what
 * -applyDifference: does for an index that is out of range.
 */
static BOOL removalsFit(NSArray *removals, NSUInteger length)
{
    NSUInteger count = length;

    for (NSUInteger i = [removals count]; i > 0; i--) {
        if ([[removals objectAtIndex:i - 1] index] >= count)
            return NO;
        count--;
    }
    return YES;
}

static BOOL canApplyToArray(NSUInteger length, NSOrderedCollectionDifference *difference)
{
    NSArray *const removals = [difference removals];
    NSUInteger count;

    if (!removalsFit(removals, length))
        return NO;
    count = length - [removals count];
    for (NSOrderedCollectionChange *change in [difference insertions]) {
        if ([change object] == nil || [change index] > count)
            return NO;
        count++;
    }
    return YES;
}

/* Removals from the highest index down, then insertions from the lowest index up. */
static void applyToArray(NSMutableArray *array, NSOrderedCollectionDifference *difference)
{
    NSArray *const removals = [difference removals];
    for (NSUInteger i = [removals count]; i > 0; i--)
        [array removeObjectAtIndex:[[removals objectAtIndex:i - 1] index]];
    for (NSOrderedCollectionChange *change in [difference insertions])
        [array insertObject:[change object] atIndex:[change index]];
}

/* Whether one of the removals, which are in ascending order, is at this index. */
static BOOL removesIndex(NSArray *removals, NSUInteger index)
{
    NSUInteger low = 0, high = [removals count];

    while (low < high) {
        NSUInteger const middle = low + (high - low) / 2;
        NSUInteger const found = [[removals objectAtIndex:middle] index];

        if (found == index)
            return YES;
        if (found < index)
            low = middle + 1;
        else
            high = middle;
    }
    return NO;
}

/* Measured (R200 `set case=apply-invalid`): an insertion of an object that is a member at that
   moment is skipped. A member is an object of the set that no removal takes out, or one
   inserted before. */
static BOOL canApplyToOrderedSet(NSOrderedSet *set, NSOrderedCollectionDifference *difference)
{
    NSArray *const removals = [difference removals];
    NSMutableSet *const added = [NSMutableSet set];
    NSUInteger count;

    if (!removalsFit(removals, [set count]))
        return NO;
    count = [set count] - [removals count];
    for (NSOrderedCollectionChange *change in [difference insertions]) {
        id const object = [change object];
        NSUInteger at;

        if (object == nil)
            return NO;
        at = [set indexOfObject:object];
        if ((at != NSNotFound && !removesIndex(removals, at)) || [added containsObject:object])
            continue;
        if ([change index] > count)
            return NO;
        [added addObject:object];
        count++;
    }
    return YES;
}

static void applyToOrderedSet(NSMutableOrderedSet *set, NSOrderedCollectionDifference *difference)
{
    NSArray *const removals = [difference removals];
    for (NSUInteger i = [removals count]; i > 0; i--)
        [set removeObjectAtIndex:[[removals objectAtIndex:i - 1] index]];
    for (NSOrderedCollectionChange *change in [difference insertions]) {
        if ([change object] != nil && [set containsObject:[change object]])
            continue;
        [set insertObject:[change object] atIndex:[change index]];
    }
}

#pragma mark Array methods

@implementation NSArray (NSArrayDiffing)

- (NSOrderedCollectionDifference *)
     differenceFromArray:(NSArray *)other
             withOptions:(NSOrderedCollectionDifferenceCalculationOptions)options
    usingEquivalenceTest:(BOOL(NS_NOESCAPE ^)(id, id))block
{
    checkEquivalenceTest(self, _cmd, block);
    return differenceOfArrays(self, other, options, block);
}

- (NSOrderedCollectionDifference *)
    differenceFromArray:(NSArray *)other
            withOptions:(NSOrderedCollectionDifferenceCalculationOptions)options
{
    return differenceOfArrays(self, other, options, nil);
}

- (NSOrderedCollectionDifference *)differenceFromArray:(NSArray *)other
{
    return differenceOfArrays(self, other, 0, nil);
}

- (NSArray *)arrayByApplyingDifference:(NSOrderedCollectionDifference *)difference
{
    if (difference == nil)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: difference cannot be nil",
                 object_getClassName(self), sel_getName(_cmd));
    if (!canApplyToArray([self count], difference))
        return nil;
    NSMutableArray *const result = [[NSMutableArray alloc] initWithArray:self];
    applyToArray(result, difference);
    NSArray *const answer = [result copy];
    [result release];
    return [answer autorelease];
}

@end

@implementation NSMutableArray (NSMutableArrayDiffing)

- (void)applyDifference:(NSOrderedCollectionDifference *)difference
{
    if (difference == nil)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: difference cannot be nil",
                 object_getClassName(self), sel_getName(_cmd));
    applyToArray(self, difference);
}

@end

#pragma mark Ordered set methods

@implementation NSOrderedSet (NSOrderedSetDiffing)

- (NSOrderedCollectionDifference *)
    differenceFromOrderedSet:(NSOrderedSet *)other
                 withOptions:(NSOrderedCollectionDifferenceCalculationOptions)options
        usingEquivalenceTest:(BOOL(NS_NOESCAPE ^)(id, id))block
{
    checkEquivalenceTest(self, _cmd, block);
    if (other == nil)
        _NSRaise(NSInvalidArgumentException, @"Cannot diff nil parameter");
    return differenceOfArrays([self array], [other array], options, block);
}

- (NSOrderedCollectionDifference *)
    differenceFromOrderedSet:(NSOrderedSet *)other
                 withOptions:(NSOrderedCollectionDifferenceCalculationOptions)options
{
    if (other == nil)
        _NSRaise(NSInvalidArgumentException, @"Cannot diff nil parameter");
    return differenceOfArrays([self array], [other array], options, nil);
}

- (NSOrderedCollectionDifference *)differenceFromOrderedSet:(NSOrderedSet *)other
{
    return [self differenceFromOrderedSet:other withOptions:0];
}

- (NSOrderedSet *)orderedSetByApplyingDifference:(NSOrderedCollectionDifference *)difference
{
    if (difference == nil)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: difference cannot be nil",
                 object_getClassName(self), sel_getName(_cmd));
    if (!canApplyToOrderedSet(self, difference))
        return nil;
    NSMutableOrderedSet *const result = [[NSMutableOrderedSet alloc] initWithOrderedSet:self];
    applyToOrderedSet(result, difference);
    NSOrderedSet *const answer = [result copy];
    [result release];
    return [answer autorelease];
}

@end

@implementation NSMutableOrderedSet (NSMutableOrderedSetDiffing)

- (void)applyDifference:(NSOrderedCollectionDifference *)difference
{
    if (difference == nil)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: difference cannot be nil",
                 object_getClassName(self), sel_getName(_cmd));
    applyToOrderedSet(self, difference);
}

@end
