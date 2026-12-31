/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Ordered collection changes and differences, with the difference methods of arrays and ordered
 * sets (ADR-494, ADR-495). The Myers search is in NSCollectionDifferenceCore.c; the difference
 * turns the other collection into the receiver, like Apple's.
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
    if (type != NSCollectionChangeInsert && type != NSCollectionChangeRemove)
        _NSRaise(NSInvalidArgumentException, @"Invalid type for change");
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

static NSMutableArray *sortedChanges(NSArray *changes)
{
    NSUInteger const count = [changes count];
    NSMutableArray *const result = [[NSMutableArray alloc] initWithCapacity:count];
    if (count == 0)
        return result;
    id *buffer = malloc(count * sizeof(id));
    id *scratch = malloc(count * sizeof(id));
    if (buffer == NULL || scratch == NULL) {
        free(buffer);
        free(scratch);
        [result release];
        _NSRaise(NSMallocException,
                 @"*** -[NSOrderedCollectionDifference initWithChanges:]: "
                 @"no memory for %lu changes",
                 (unsigned long)count);
    }
    for (NSUInteger i = 0; i < count; i++)
        buffer[i] = [changes objectAtIndex:i];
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
    for (NSUInteger i = 0; i < count; i++)
        [result addObject:buffer[i]];
    free(buffer);
    free(scratch);
    return result;
}

@implementation NSOrderedCollectionDifference {
    NSArray *_insertions;
    NSArray *_removals;
    id *_enumeration;
    NSUInteger _enumerationCount;
}

- (void)loadWithChanges:(NSArray *)changes
{
    NSArray *const sorted = sortedChanges(changes != nil ? changes : [NSArray array]);
    NSMutableArray *const insertions = [[NSMutableArray alloc] init];
    NSMutableArray *const removals = [[NSMutableArray alloc] init];
    for (NSOrderedCollectionChange *change in sorted) {
        if ([change changeType] == NSCollectionChangeInsert)
            [insertions addObject:change];
        else
            [removals addObject:change];
    }
    [sorted release];
    _insertions = [insertions copy];
    _removals = [removals copy];
    [insertions release];
    [removals release];
    _enumerationCount = [_insertions count] + [_removals count];
    if (_enumerationCount > 0) {
        _enumeration = malloc(_enumerationCount * sizeof(id));
        if (_enumeration == NULL) {
            [_insertions release];
            [_removals release];
            [self release];
            _NSRaise(NSMallocException, @"*** -[NSOrderedCollectionDifference init]: no memory");
        }
        NSUInteger position = 0;
        for (NSUInteger i = [_removals count]; i > 0; i--)
            _enumeration[position++] = [_removals objectAtIndex:i - 1];
        for (NSUInteger i = 0; i < [_insertions count]; i++)
            _enumeration[position++] = [_insertions objectAtIndex:i];
    }
}

- (void)dealloc
{
    free(_enumeration);
    [_insertions release];
    [_removals release];
    [super dealloc];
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
    NSMutableArray *const changes = [[NSMutableArray alloc] initWithCapacity:[indexes count]];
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
    if (inserts == nil || removes == nil)
        _NSRaise(NSInvalidArgumentException,
                 @"*** -[NSOrderedCollectionDifference initWithInsertIndexes:...]: "
                 @"index sets cannot be nil");
    if (insertedObjects != nil && [insertedObjects count] != [inserts count])
        _NSRaise(NSInvalidArgumentException,
                 @"Count of inserted objects does not match count of inserted indexes");
    if (removedObjects != nil && [removedObjects count] != [removes count])
        _NSRaise(NSInvalidArgumentException,
                 @"Count of removed objects does not match count of removed indexes");
    NSMutableArray *const all =
        changesForIndexes(inserts, insertedObjects, NSCollectionChangeInsert);
    [all addObjectsFromArray:changesForIndexes(removes, removedObjects, NSCollectionChangeRemove)];
    if (changes != nil)
        [all addObjectsFromArray:changes];
    self = [super init];
    if (self != nil)
        [self loadWithChanges:all];
    [all release];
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
    (NSOrderedCollectionChange<id> *(NS_NOESCAPE ^)(NSOrderedCollectionChange *))block
{
    if (block == nil)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: block cannot be nil",
                 object_getClassName(self), sel_getName(_cmd));
    NSMutableArray *const transformed = [[NSMutableArray alloc] initWithCapacity:_enumerationCount];
    for (NSOrderedCollectionChange *change in _insertions)
        [transformed addObject:block(change)];
    for (NSOrderedCollectionChange *change in _removals)
        [transformed addObject:block(change)];
    NSOrderedCollectionDifference *const result =
        [[[self class] alloc] initWithChanges:transformed];
    [transformed release];
    return [result autorelease];
}

- (instancetype)inverseDifference
{
    NSMutableArray *const changes = [[NSMutableArray alloc] initWithCapacity:_enumerationCount];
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
    NSOrderedCollectionDifference *const result = [[[self class] alloc] initWithChanges:changes];
    [changes release];
    return [result autorelease];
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

static bool blockEqual(const void *context, const void *left, const void *right)
{
    BOOL (^block)(id, id) = (BOOL(^)(id, id))context;
    return block((id)left, (id)right) ? true : false;
}

static bool objectEqual(const void *context, const void *left, const void *right)
{
    (void)context;
    id first = (id)left;
    id second = (id)right;
    return first == second || (first != nil && [first isEqual:second]) ? true : false;
}

static unsigned long objectHash(const void *object)
{
    return (unsigned long)[(id)object hash];
}

/* Copies the element pointers of an array into a malloc'd buffer. */
static void copyPointers(NSArray *array, id **storage)
{
    NSUInteger const count = [array count];
    *storage = NULL;
    if (count == 0)
        return;
    if (count > SIZE_MAX / sizeof(id))
        _NSRaise(NSMallocException, @"*** -[%s %s]: array is too large", object_getClassName(array),
                 "differenceFromArray");
    id *const buffer = malloc(count * sizeof(id));
    if (buffer == NULL)
        _NSRaise(NSMallocException, @"*** -[%s %s]: no memory for %lu objects",
                 object_getClassName(array), "differenceFromArray", (unsigned long)count);
    [array getObjects:buffer range:NSMakeRange(0, count)];
    *storage = buffer;
}

static NSMutableArray *changesFromRecords(const GXCollectionChangeRecord *records, NSUInteger count,
                                          NSCollectionChangeType type)
{
    NSMutableArray *const changes = [[NSMutableArray alloc] initWithCapacity:count];
    for (NSUInteger i = 0; i < count; i++) {
        id const object = (id)records[i].object;
        NSUInteger const associated = records[i].associatedIndex == (unsigned long)-1
                                          ? NSNotFound
                                          : (NSUInteger)records[i].associatedIndex;
        [changes
            addObject:[[[NSOrderedCollectionChange alloc] initWithObject:object
                                                                    type:type
                                                                   index:records[i].index
                                                         associatedIndex:associated] autorelease]];
    }
    return changes;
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
    id *otherBuffer = NULL, *receiverBuffer = NULL;
    copyPointers(other, &otherBuffer);
    copyPointers(receiver, &receiverBuffer);
    GXCollectionDifferenceResult result;
    bool ok = false;
    @try {
        ok = GXCollectionDifferenceCompute(
            (const void *const *)otherBuffer, (unsigned long)[other count],
            (const void *const *)receiverBuffer, (unsigned long)[receiver count],
            (unsigned long)options, block != nil ? blockEqual : objectEqual, (const void *)block,
            block != nil ? NULL : objectHash, &result);
    }
    @finally {
        free(otherBuffer);
        free(receiverBuffer);
    }
    if (!ok)
        _NSRaise(NSMallocException, @"*** -[%s %s]: no memory for the difference",
                 object_getClassName(receiver), "differenceFromArray");
    NSMutableArray *const removals =
        changesFromRecords(result.removals, result.removalCount, NSCollectionChangeRemove);
    NSMutableArray *const insertions =
        changesFromRecords(result.insertions, result.insertionCount, NSCollectionChangeInsert);
    GXCollectionDifferenceFree(&result);
    NSMutableArray *const all =
        [NSMutableArray arrayWithCapacity:[insertions count] + [removals count]];
    [all addObjectsFromArray:insertions];
    [all addObjectsFromArray:removals];
    NSOrderedCollectionDifference *const difference =
        [[[NSOrderedCollectionDifference alloc] initWithChanges:all] autorelease];
    [insertions release];
    [removals release];
    return difference;
}

/* Whether a difference can be applied to an array of the given length: every index must be in
   bounds and every inserted object present. */
static BOOL canApplyToArray(NSUInteger length, NSOrderedCollectionDifference *difference)
{
    NSArray *const removals = [difference removals];
    NSArray *const insertions = [difference insertions];
    NSUInteger count = length;
    for (NSUInteger i = 0; i < [removals count]; i++) {
        if ([[removals objectAtIndex:i] index] >= count)
            return NO;
        count--;
    }
    for (NSUInteger i = 0; i < [insertions count]; i++) {
        NSOrderedCollectionChange *const change = [insertions objectAtIndex:i];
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

static BOOL canApplyToOrderedSet(NSUInteger length, NSOrderedSet *set,
                                 NSOrderedCollectionDifference *difference)
{
    NSArray *const removals = [difference removals];
    NSArray *const insertions = [difference insertions];
    NSUInteger count = length;
    for (NSUInteger i = 0; i < [removals count]; i++) {
        if ([[removals objectAtIndex:i] index] >= count)
            return NO;
        count--;
    }
    for (NSUInteger i = 0; i < [insertions count]; i++) {
        NSOrderedCollectionChange *const change = [insertions objectAtIndex:i];
        if ([change object] == nil)
            return NO;
        if ([set containsObject:[change object]])
            continue;
        if ([change index] > count)
            return NO;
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
        if ([set containsObject:[change object]])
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
    return differenceOfArrays([self array], [other array], options, block);
}

- (NSOrderedCollectionDifference *)
    differenceFromOrderedSet:(NSOrderedSet *)other
                 withOptions:(NSOrderedCollectionDifferenceCalculationOptions)options
{
    return differenceOfArrays([self array], [other array], options, nil);
}

- (NSOrderedCollectionDifference *)differenceFromOrderedSet:(NSOrderedSet *)other
{
    return [self differenceFromOrderedSet:other
                              withOptions:0
                     usingEquivalenceTest:(BOOL(NS_NOESCAPE ^)(id, id)) nil];
}

- (NSOrderedSet *)orderedSetByApplyingDifference:(NSOrderedCollectionDifference *)difference
{
    if (difference == nil)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: difference cannot be nil",
                 object_getClassName(self), sel_getName(_cmd));
    if (!canApplyToOrderedSet([self count], self, difference))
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
