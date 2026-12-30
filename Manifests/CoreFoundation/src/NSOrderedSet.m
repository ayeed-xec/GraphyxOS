/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSOrderedSet and NSMutableOrderedSet: the objects in order and, above eight of them, a table
 * from each object to its index (ADR-492). CoreFoundation has no type for them.
 */

#include "CFCollections.h"

/* Up to this many objects a search compares them one by one. */
#define SMALL_COUNT 8

__attribute__((visibility("hidden")))
@interface __NSOrderedSetI : NSOrderedSet {
  @package
    NSUInteger _count;
    CFBasicHashRef _table;
    id _objects[];
}
@end

__attribute__((visibility("hidden")))
@interface __NSOrderedSetM : NSMutableOrderedSet {
  @package
    CFMutableArrayRef _list;
    CFBasicHashRef _table;
    /* The table has the index plus this, so that a change at the front moves no index. */
    long _offset;
    /* How far searches of changing methods went from where the table said. */
    NSUInteger _strayed;
}
@end

__attribute__((visibility("hidden"), objc_nonlazy_class))
@interface __NSPlaceholderOrderedSet : NSMutableOrderedSet
@end

/* What -array and -set give: the objects of the ordered set as they are at each message. */
__attribute__((visibility("hidden")))
@interface __NSOrderedSetArrayProxy : NSArray {
  @package
    NSOrderedSet *_orderedSet;
}
@end

__attribute__((visibility("hidden")))
@interface __NSOrderedSetSetProxy : NSSet {
  @package
    NSOrderedSet *_orderedSet;
}
@end

@interface NSOrderedSet (Storage)
- (id const *)__contiguousObjects;
- (unsigned long const *)__mutations;
@end

CF_STATIC_OBJECT(placeholder, "__NSPlaceholderOrderedSet");
CF_STATIC_OBJECT(mutablePlaceholder, "__NSPlaceholderOrderedSet");

#pragma mark The table

/* The array has the references. */
static CFDictionaryKeyCallBacks const objectCallBacks = {0, NULL, NULL, NULL, CFEqual, CFHash};

static CFBasicHashRef createTable(NSUInteger capacity)
{
    CFBasicHashRef const table = (CFBasicHashRef)CFDictionaryCreateMutable(
        kCFAllocatorSystemDefault, 0, &objectCallBacks, NULL);

    if (table != NULL && !CFBasicHashTryReserve(table, (CFIndex)capacity)) {
        CFRelease(table);
        return NULL;
    }
    return table;
}

static uintptr_t sameKey(uintptr_t key)
{
    return key;
}

/* The index of the object that is equal to this one. An index in the table is where the object was
   when it was written; the objects have moved at most as far as there were changes since. */
static NSUInteger find(id const *objects, NSUInteger count, CFBasicHashRef table, long offset,
                       id object, NSUInteger *strayed)
{
    CFBasicHashBucket bucket;
    NSUInteger start;

    if (table == NULL) {
        for (NSUInteger i = 0; i < count; i++) {
            if (__CFObjectsEqual(objects[i], object))
                return i;
        }
        return NSNotFound;
    }
    bucket = CFBasicHashFindBucket(table, (uintptr_t)object);
    if (bucket.count == 0 || count == 0)
        return NSNotFound;
    start = (NSUInteger)((long)bucket.weak_value - offset);
    if ((long)start < 0)
        start = 0;
    if (start >= count)
        start = count - 1;
    for (NSUInteger distance = 0; distance < count; distance++) {
        if (start + distance < count && objects[start + distance] == (id)bucket.weak_key) {
            if (strayed != NULL)
                *strayed += distance;
            return start + distance;
        }
        if (distance <= start && objects[start - distance] == (id)bucket.weak_key) {
            if (strayed != NULL)
                *strayed += distance;
            return start - distance;
        }
    }
    return NSNotFound;
}

#pragma mark Making ordered sets

/* The objects that are not equal to one before. The list keeps the caller's references to them:
   none. Gives the table, which is NULL for a few. */
static CFBasicHashRef createUnique(id receiver, SEL selector, id const *objects, NSUInteger count,
                                   id *unique, NSUInteger *uniqueCount)
{
    CFBasicHashRef table = NULL;
    __block NSUInteger found = 0;

    if (count > SMALL_COUNT) {
        table = createTable(count);
        if (table == NULL)
            __CFRaiseNoMemory(receiver, selector, count);
    }
    @try {
        for (NSUInteger i = 0; i < count; i++) {
            if (table == NULL) {
                if (find(unique, found, NULL, 0, objects[i], NULL) != NSNotFound)
                    continue;
            }
            else {
                NSUInteger const before = (NSUInteger)CFBasicHashGetCount(table);

                CFBasicHashTrySetValue(table, (uintptr_t)objects[i], found, sameKey, false);
                if ((NSUInteger)CFBasicHashGetCount(table) == before)
                    continue;
            }
            unique[found++] = objects[i];
        }
    }
    @catch (id exception) {
        if (table != NULL)
            CFRelease(table);
        @throw;
    }
    if (found <= SMALL_COUNT && table != NULL) {
        CFRelease(table);
        table = NULL;
    }
    *uniqueCount = found;
    return table;
}

static id createImmutable(id receiver, SEL selector, id const *objects, NSUInteger count)
{
    __NSOrderedSetI *set;

    __CFCheckCapacity(receiver, selector, count);
    set = class_createInstance([__NSOrderedSetI class], count * sizeof(id));
    if (set == nil)
        __CFRaiseNoMemory(receiver, selector, count);
    @try {
        set->_table = createUnique(receiver, selector, objects, count, set->_objects, &set->_count);
    }
    @catch (id exception) {
        [set release];
        @throw;
    }
    for (NSUInteger i = 0; i < set->_count; i++)
        [set->_objects[i] retain];
    return set;
}

/* One for the process, which keeps the reference that it is made with. */
static id createSet(id receiver, SEL selector, id const *objects, NSUInteger count)
{
    static dispatch_once_t once;
    static id empty;

    if (count > 0)
        return createImmutable(receiver, selector, objects, count);
    dispatch_once(&once, ^{
      empty = createImmutable(receiver, selector, NULL, 0);
    });
    return [empty retain];
}

static id createMutable(id receiver, SEL selector, NSUInteger capacity)
{
    __NSOrderedSetM *set;

    __CFCheckCapacity(receiver, selector, capacity);
    set = class_createInstance([__NSOrderedSetM class], 0);
    if (set != nil)
        set->_list = CFArrayCreateMutable(kCFAllocatorSystemDefault, 0, &kCFTypeArrayCallBacks);
    if (set == nil || set->_list == NULL ||
        (capacity > 0 && !_CFArrayTryReserve(set->_list, (CFIndex)capacity))) {
        [set release];
        __CFRaiseNoMemory(receiver, selector, capacity);
    }
    return set;
}

static id createMutableWith(id receiver, SEL selector, id const *objects, NSUInteger count)
{
    __NSOrderedSetM *const set = createMutable(receiver, selector, count);
    id self = receiver;
    SEL const _cmd = selector;
    CF_OBJECT_LIST(unique, count);
    NSUInteger found = 0;

    @try {
        set->_table = createUnique(receiver, selector, objects, count, unique, &found);
        if (found > 0 && !_CFArrayTryReplaceValues(set->_list, CFRangeMake(0, 0),
                                                   (const void **)unique, (CFIndex)found))
            __CFRaiseNoMemory(receiver, selector, count);
    }
    @catch (id exception) {
        [set release];
        @throw;
    }
    return set;
}

#pragma mark NSOrderedSet

@implementation NSOrderedSet

+ (id)allocWithZone:(struct _NSZone *)zone
{
    if (self == [NSOrderedSet class])
        return (id)&placeholder;
    if (self == [NSMutableOrderedSet class])
        return (id)&mutablePlaceholder;
    return [super allocWithZone:zone];
}

+ (id)orderedSet
{
    return [[[self alloc] init] autorelease];
}

+ (id)orderedSetWithObject:(id)object
{
    return [[[self alloc] initWithObjects:&object count:1] autorelease];
}

+ (id)orderedSetWithObjects:(id const *)objects count:(NSUInteger)count
{
    return [[[self alloc] initWithObjects:objects count:count] autorelease];
}

+ (id)orderedSetWithObjects:(id)first, ...
{
    __attribute__((cleanup(__CFFreeArguments))) __CFArgumentList list = {NULL, 0, 0};
    va_list arguments;

    va_start(arguments, first);
    __CFCollectArguments(&list, self, _cmd, first, arguments);
    va_end(arguments);
    return [[[self alloc] initWithObjects:list.objects count:list.count] autorelease];
}

+ (id)orderedSetWithOrderedSet:(NSOrderedSet *)other
{
    return [self orderedSetWithOrderedSet:other range:NSMakeRange(0, [other count]) copyItems:NO];
}

+ (id)orderedSetWithOrderedSet:(NSOrderedSet *)other range:(NSRange)range copyItems:(BOOL)copy
{
    return [[[self alloc] initWithOrderedSet:other range:range copyItems:copy] autorelease];
}

+ (id)orderedSetWithArray:(NSArray *)array
{
    return [self orderedSetWithArray:array range:NSMakeRange(0, [array count]) copyItems:NO];
}

+ (id)orderedSetWithArray:(NSArray *)array range:(NSRange)range copyItems:(BOOL)copy
{
    return [[[self alloc] initWithArray:array range:range copyItems:copy] autorelease];
}

+ (id)orderedSetWithSet:(NSSet *)set
{
    return [self orderedSetWithSet:set copyItems:NO];
}

+ (id)orderedSetWithSet:(NSSet *)set copyItems:(BOOL)copy
{
    return [[[self alloc] initWithSet:set copyItems:copy] autorelease];
}

- (id)init
{
    return self;
}

- (id)initWithObjects:(id const *)objects count:(NSUInteger)count
{
    (void)objects;
    (void)count;
    __CFRaiseNotConcrete(self, _cmd);
}

- (id)initWithObject:(id)object
{
    return [self initWithObjects:&object count:1];
}

- (id)initWithObjects:(id)first, ...
{
    __attribute__((cleanup(__CFFreeArguments))) __CFArgumentList list = {NULL, 0, 0};
    va_list arguments;

    va_start(arguments, first);
    __CFCollectArguments(&list, self, _cmd, first, arguments);
    va_end(arguments);
    return [self initWithObjects:list.objects count:list.count];
}

/* The objects, or copies of them that are released again. */
static id initWithList(id self, id *objects, NSUInteger count, BOOL copy)
{
    NSUInteger copied = 0;

    if (!copy)
        return [self initWithObjects:objects count:count];
    @try {
        for (; copied < count; copied++)
            objects[copied] = [objects[copied] copyWithZone:NULL];
        self = [self initWithObjects:objects count:count];
    }
    @finally {
        for (NSUInteger i = 0; i < copied; i++)
            [objects[i] release];
    }
    return self;
}

- (id)initWithOrderedSet:(NSOrderedSet *)other
{
    return [self initWithOrderedSet:other copyItems:NO];
}

- (id)initWithOrderedSet:(NSOrderedSet *)other copyItems:(BOOL)copy
{
    return [self initWithOrderedSet:other range:NSMakeRange(0, [other count]) copyItems:copy];
}

- (id)initWithOrderedSet:(NSOrderedSet *)other range:(NSRange)range copyItems:(BOOL)copy
{
    __CFCheckRange(self, _cmd, range, [other count]);
    CF_OBJECT_LIST(objects, range.length);
    [other getObjects:objects range:range];
    return initWithList(self, objects, range.length, copy);
}

- (id)initWithArray:(NSArray *)array
{
    return [self initWithArray:array copyItems:NO];
}

- (id)initWithArray:(NSArray *)array copyItems:(BOOL)copy
{
    return [self initWithArray:array range:NSMakeRange(0, [array count]) copyItems:copy];
}

- (id)initWithArray:(NSArray *)array range:(NSRange)range copyItems:(BOOL)copy
{
    __CFCheckRange(self, _cmd, range, [array count]);
    CF_OBJECT_LIST(objects, range.length);
    [array getObjects:objects range:range];
    return initWithList(self, objects, range.length, copy);
}

- (id)initWithSet:(NSSet *)set
{
    return [self initWithSet:set copyItems:NO];
}

- (id)initWithSet:(NSSet *)set copyItems:(BOOL)copy
{
    NSUInteger const count = [set count];
    CF_OBJECT_LIST(objects, count);

    [set getObjects:objects];
    return initWithList(self, objects, count, copy);
}

#pragma mark Primitives

- (NSUInteger)count
{
    __CFRaiseAbstract(self, _cmd, "NSOrderedSet");
}

- (id)objectAtIndex:(NSUInteger)index
{
    (void)index;
    __CFRaiseAbstract(self, _cmd, "NSOrderedSet");
}

- (NSUInteger)indexOfObject:(id)object
{
    (void)object;
    __CFRaiseAbstract(self, _cmd, "NSOrderedSet");
}

- (id const *)__contiguousObjects
{
    return NULL;
}

- (unsigned long const *)__mutations
{
    return NULL;
}

#pragma mark Objects

- (id)objectAtIndexedSubscript:(NSUInteger)index
{
    return [self objectAtIndex:index];
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    __CFCheckRange(self, _cmd, range, [self count]);
    for (NSUInteger i = 0; i < range.length; i++)
        objects[i] = [self objectAtIndex:range.location + i];
}

- (id)firstObject
{
    return [self count] == 0 ? nil : [self objectAtIndex:0];
}

- (id)lastObject
{
    NSUInteger const count = [self count];

    return count == 0 ? nil : [self objectAtIndex:count - 1];
}

- (BOOL)containsObject:(id)object
{
    return [self indexOfObject:object] != NSNotFound;
}

- (NSArray *)array
{
    __NSOrderedSetArrayProxy *const proxy =
        __CFAllocateObject([__NSOrderedSetArrayProxy class], self, _cmd);

    proxy->_orderedSet = [self retain];
    return [proxy autorelease];
}

- (NSSet *)set
{
    __NSOrderedSetSetProxy *const proxy =
        __CFAllocateObject([__NSOrderedSetSetProxy class], self, _cmd);

    proxy->_orderedSet = [self retain];
    return [proxy autorelease];
}

- (NSOrderedSet *)reversedOrderedSet
{
    NSUInteger const count = [self count];
    CF_OBJECT_LIST(objects, count);

    [self getObjects:objects range:NSMakeRange(0, count)];
    for (NSUInteger i = 0; i < count / 2; i++) {
        id const object = objects[i];
        objects[i] = objects[count - 1 - i];
        objects[count - 1 - i] = object;
    }
    return [createSet(self, _cmd, objects, count) autorelease];
}

- (NSUInteger)indexOfObjectPassingTest:(BOOL (^)(id, NSUInteger, BOOL *))predicate
{
    return [self indexOfObjectWithOptions:0 passingTest:predicate];
}

- (NSUInteger)indexOfObjectWithOptions:(NSEnumerationOptions)options
                           passingTest:(BOOL (^)(id, NSUInteger, BOOL *))predicate
{
    __block NSUInteger found = NSNotFound;

    if (predicate == NULL)
        __CFRaiseNil(self, _cmd, "predicate");
    [self enumerateObjectsWithOptions:options & ~(NSUInteger)NSEnumerationConcurrent
                           usingBlock:^(id object, NSUInteger index, BOOL *stop) {
                             if (predicate(object, index, stop)) {
                                 found = index;
                                 *stop = YES;
                             }
                           }];
    return found;
}

- (NSUInteger)indexOfObject:(id)object
              inSortedRange:(NSRange)range
                    options:(NSBinarySearchingOptions)options
            usingComparator:(NSComparator)comparator
{
    __CFCheckRange(self, _cmd, range, [self count]);
    return __CFSearchSorted(self, _cmd, object, range, options, comparator, ^id(NSUInteger index) {
      return [self objectAtIndex:index];
    });
}

#pragma mark Enumeration

- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)state
                                  objects:(id *)buffer
                                    count:(NSUInteger)length
{
    return __CFEnumerateByIndex(self, [self count], state, buffer, length);
}

- (NSEnumerator *)objectEnumerator
{
    return __CFEnumeratorOf(self);
}

- (NSEnumerator *)reverseObjectEnumerator
{
    return __CFReverseEnumeratorOf(self);
}

- (void)enumerateObjectsUsingBlock:(void (^)(id, NSUInteger, BOOL *))block
{
    [self enumerateObjectsWithOptions:0 usingBlock:block];
}

- (void)enumerateObjectsWithOptions:(NSEnumerationOptions)options
                         usingBlock:(void (^)(id, NSUInteger, BOOL *))block
{
    id const *const objects = [self __contiguousObjects];

    if (block == NULL)
        __CFRaiseNil(self, _cmd, "block");
    __CFEnumerateIndexes(
        self, [self count], options, [self __mutations], ^(NSUInteger index, BOOL *stop) {
          block(objects != NULL ? objects[index] : [self objectAtIndex:index], index, stop);
        });
}

#pragma mark Comparison

- (BOOL)isEqual:(id)other
{
    return other == self || ([other isKindOfClass:[NSOrderedSet class]] &&
                             [self isEqualToOrderedSet:(NSOrderedSet *)other]);
}

- (NSUInteger)hash
{
    return [self count];
}

- (BOOL)isEqualToOrderedSet:(NSOrderedSet *)other
{
    NSUInteger const count = [self count];

    if (other == self)
        return YES;
    if (other == nil || [other count] != count)
        return NO;
    for (NSUInteger i = 0; i < count; i++) {
        if (!__CFObjectsEqual([self objectAtIndex:i], [other objectAtIndex:i]))
            return NO;
    }
    return YES;
}

/* `other` is a set or an ordered set, which have these two methods in common. */
static BOOL isSubset(NSOrderedSet *self, id other)
{
    if ([self count] > [(NSSet *)other count])
        return NO;
    for (id object in self) {
        if (![(NSSet *)other containsObject:object])
            return NO;
    }
    return YES;
}

static BOOL intersects(NSOrderedSet *self, id other)
{
    BOOL const smaller = [self count] <= [(NSSet *)other count];
    id<NSFastEnumeration> const few = smaller ? self : other;
    NSSet *const many = smaller ? other : (id)self;

    for (id object in few) {
        if ([many containsObject:object])
            return YES;
    }
    return NO;
}

- (BOOL)isSubsetOfOrderedSet:(NSOrderedSet *)other
{
    return isSubset(self, other);
}

- (BOOL)isSubsetOfSet:(NSSet *)other
{
    return isSubset(self, other);
}

- (BOOL)intersectsOrderedSet:(NSOrderedSet *)other
{
    return intersects(self, other);
}

- (BOOL)intersectsSet:(NSSet *)other
{
    return intersects(self, other);
}

#pragma mark Other collections

- (id)copyWithZone:(struct _NSZone *)zone
{
    NSUInteger const count = [self count];
    CF_OBJECT_LIST(objects, count);

    (void)zone;
    [self getObjects:objects range:NSMakeRange(0, count)];
    return createSet(self, _cmd, objects, count);
}

- (id)mutableCopyWithZone:(struct _NSZone *)zone
{
    NSUInteger const count = [self count];
    CF_OBJECT_LIST(objects, count);

    (void)zone;
    [self getObjects:objects range:NSMakeRange(0, count)];
    return createMutableWith(self, _cmd, objects, count);
}

- (NSArray *)sortedArrayUsingComparator:(NSComparator)comparator
{
    return [self sortedArrayWithOptions:0 usingComparator:comparator];
}

- (NSArray *)sortedArrayWithOptions:(NSSortOptions)options usingComparator:(NSComparator)comparator
{
    NSUInteger const count = [self count];
    CF_OBJECT_LIST(objects, count);

    [self getObjects:objects range:NSMakeRange(0, count)];
    __CFSortObjects(self, _cmd, objects, count, options, comparator);
    return [NSArray arrayWithObjects:objects count:count];
}

#pragma mark Text

- (NSString *)description
{
    return [self descriptionWithLocale:nil indent:0];
}

- (NSString *)descriptionWithLocale:(id)locale
{
    return [self descriptionWithLocale:locale indent:0];
}

- (NSString *)descriptionWithLocale:(id)locale indent:(NSUInteger)level
{
    return __CFDescribeList(self, [self count], CFSTR("{("), CFSTR(")}"), locale, level);
}

#pragma mark Keys

- (id)valueForKey:(NSString *)key
{
    NSMutableOrderedSet *const values = [[[NSMutableOrderedSet alloc] init] autorelease];

    for (id object in self) {
        id const value = [object valueForKey:key];
        if (value != nil)
            [values addObject:value];
    }
    return [[values copy] autorelease];
}

- (void)setValue:(id)value forKey:(NSString *)key
{
    for (id object in self)
        [object setValue:value forKey:key];
}

@end

#pragma mark NSMutableOrderedSet

@implementation NSMutableOrderedSet

+ (id)orderedSetWithCapacity:(NSUInteger)capacity
{
    return [[[self alloc] initWithCapacity:capacity] autorelease];
}

- (id)initWithCapacity:(NSUInteger)capacity
{
    __CFCheckCapacity(self, _cmd, capacity);
    return [self init];
}

- (id)initWithObjects:(id const *)objects count:(NSUInteger)count
{
    __CFCheckObjects(self, _cmd, objects, count);
    self = [self initWithCapacity:count];
    for (NSUInteger i = 0; self != nil && i < count; i++)
        [self addObject:objects[i]];
    return self;
}

#pragma mark Primitives

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    (void)object;
    (void)index;
    __CFRaiseAbstract(self, _cmd, "NSMutableOrderedSet");
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    (void)index;
    __CFRaiseAbstract(self, _cmd, "NSMutableOrderedSet");
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    (void)index;
    (void)object;
    __CFRaiseAbstract(self, _cmd, "NSMutableOrderedSet");
}

#pragma mark Adding and replacing

- (void)addObject:(id)object
{
    if (object == nil)
        __CFRaiseNil(self, _cmd, "object");
    if (![self containsObject:object])
        [self insertObject:object atIndex:[self count]];
}

- (void)addObjects:(id const *)objects count:(NSUInteger)count
{
    __CFCheckObjects(self, _cmd, objects, count);
    for (NSUInteger i = 0; i < count; i++)
        [self addObject:objects[i]];
}

- (void)addObjectsFromArray:(NSArray *)array
{
    for (id object in array)
        [self addObject:object];
}

- (void)setObject:(id)object atIndex:(NSUInteger)index
{
    if (index == [self count])
        [self insertObject:object atIndex:index];
    else
        [self replaceObjectAtIndex:index withObject:object];
}

- (void)setObject:(id)object atIndexedSubscript:(NSUInteger)index
{
    [self setObject:object atIndex:index];
}

- (void)exchangeObjectAtIndex:(NSUInteger)first withObjectAtIndex:(NSUInteger)second
{
    NSUInteger const low = first < second ? first : second;
    NSUInteger const high = first < second ? second : first;
    id const lowObject = [[self objectAtIndex:low] retain];
    id const highObject = [[self objectAtIndex:high] retain];

    /* An object can be in the set only once, so both go before one comes back. */
    if (low != high) {
        [self removeObjectAtIndex:high];
        [self removeObjectAtIndex:low];
        [self insertObject:highObject atIndex:low];
        [self insertObject:lowObject atIndex:high];
    }
    [lowObject release];
    [highObject release];
}

- (void)replaceObjectsInRange:(NSRange)range withObjects:(id const *)objects count:(NSUInteger)count
{
    NSUInteger next = range.location;

    __CFCheckRange(self, _cmd, range, [self count]);
    __CFCheckObjects(self, _cmd, objects, count);
    [self removeObjectsInRange:range];
    for (NSUInteger i = 0; i < count; i++) {
        if (![self containsObject:objects[i]])
            [self insertObject:objects[i] atIndex:next++];
    }
}

#pragma mark Removing

- (void)removeObject:(id)object
{
    NSUInteger const index = [self indexOfObject:object];

    if (index != NSNotFound)
        [self removeObjectAtIndex:index];
}

- (void)removeAllObjects
{
    [self removeObjectsInRange:NSMakeRange(0, [self count])];
}

- (void)removeObjectsInRange:(NSRange)range
{
    __CFCheckRange(self, _cmd, range, [self count]);
    for (NSUInteger i = NSMaxRange(range); i > range.location; i--)
        [self removeObjectAtIndex:i - 1];
}

- (void)__keepObjects:(BOOL (^)(id object))test
{
    for (NSUInteger i = [self count]; i > 0; i--) {
        if (!test([self objectAtIndex:i - 1]))
            [self removeObjectAtIndex:i - 1];
    }
}

- (void)removeObjectsInArray:(NSArray *)array
{
    for (id object in array)
        [self removeObject:object];
}

/* `other` is a set or an ordered set, which both answer containsObject:. */
static void combine(NSMutableOrderedSet *self, id other, BOOL keepCommon)
{
    if (other == (id)self) {
        if (!keepCommon)
            [self removeAllObjects];
        return;
    }
    [self __keepObjects:^BOOL(id object) {
      return [(NSSet *)other containsObject:object] == keepCommon;
    }];
}

- (void)intersectOrderedSet:(NSOrderedSet *)other
{
    combine(self, other, YES);
}

- (void)intersectSet:(NSSet *)other
{
    combine(self, other, YES);
}

- (void)minusOrderedSet:(NSOrderedSet *)other
{
    combine(self, other, NO);
}

- (void)minusSet:(NSSet *)other
{
    combine(self, other, NO);
}

- (void)unionOrderedSet:(NSOrderedSet *)other
{
    if (other == self)
        return;
    for (id object in other)
        [self addObject:object];
}

- (void)unionSet:(NSSet *)other
{
    for (id object in other)
        [self addObject:object];
}

#pragma mark Sorting

- (void)sortUsingComparator:(NSComparator)comparator
{
    [self sortWithOptions:0 usingComparator:comparator];
}

- (void)sortWithOptions:(NSSortOptions)options usingComparator:(NSComparator)comparator
{
    [self sortRange:NSMakeRange(0, [self count]) options:options usingComparator:comparator];
}

- (void)sortRange:(NSRange)range
            options:(NSSortOptions)options
    usingComparator:(NSComparator)comparator
{
    __CFCheckRange(self, _cmd, range, [self count]);
    CF_OBJECT_LIST(objects, range.length);
    [self getObjects:objects range:range];
    __CFSortObjects(self, _cmd, objects, range.length, options, comparator);
    /* This set may have the only references. */
    for (NSUInteger i = 0; i < range.length; i++)
        [[objects[i] retain] autorelease];
    [self replaceObjectsInRange:range withObjects:objects count:range.length];
}

@end

#pragma mark Storage that cannot change

@implementation __NSOrderedSetI

#define OBJECTS _objects
#define COUNT _count
#define FIND(object) find(_objects, _count, _table, 0, object, NULL)
#include "NSOrderedSetStorage.inc"
#undef OBJECTS
#undef COUNT
#undef FIND

- (void)dealloc
{
    if (_table != NULL)
        CFRelease(_table);
    for (NSUInteger i = 0; i < _count; i++)
        [_objects[i] release];
    [super dealloc];
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end

#pragma mark Storage that can change

@implementation __NSOrderedSetM

#define OBJECTS ((id const *)_CFArrayGetValuesPtr(_list))
#define COUNT ((NSUInteger)_CFNonObjCArrayGetCount(_list))
#define FIND(object) find(OBJECTS, COUNT, _table, _offset, object, NULL)
#include "NSOrderedSetStorage.inc"

- (void)dealloc
{
    if (_table != NULL)
        CFRelease(_table);
    if (_list != NULL)
        CFRelease(_list);
    [super dealloc];
}

- (unsigned long const *)__mutations
{
    return _CFArrayGetMutationsPtr(_list);
}

/* Writes the index of an object that the table has, which needs no memory. */
static void setIndex(__NSOrderedSetM *self, id object, NSUInteger index)
{
    CFBasicHashTrySetValue(self->_table, (uintptr_t)object,
                           (uintptr_t)((long)index + self->_offset), sameKey, true);
}

/* The table with the right index of every object. */
static void renumber(__NSOrderedSetM *self)
{
    id const *const objects = (id const *)_CFArrayGetValuesPtr(self->_list);
    NSUInteger const count = (NSUInteger)_CFNonObjCArrayGetCount(self->_list);

    self->_offset = 0;
    self->_strayed = 0;
    if (self->_table == NULL)
        return;
    for (NSUInteger i = 0; i < count; i++)
        setIndex(self, objects[i], i);
}

/* FIND for a method that changes the set: it corrects the table when searching in it has cost as
   much as that. */
static NSUInteger findToChange(__NSOrderedSetM *self, id object)
{
    NSUInteger const count = (NSUInteger)_CFNonObjCArrayGetCount(self->_list);
    NSUInteger const index = find((id const *)_CFArrayGetValuesPtr(self->_list), count,
                                  self->_table, self->_offset, object, &self->_strayed);

    if (self->_strayed > count)
        renumber(self);
    return index;
}

/* An object that is not in the set. All memory is there before the first change. */
static void insert(__NSOrderedSetM *self, SEL selector, id object, NSUInteger index)
{
    NSUInteger const count = (NSUInteger)_CFNonObjCArrayGetCount(self->_list);

    __CFCheckCapacity(self, selector, count + 1);
    if (self->_table == NULL && count >= SMALL_COUNT) {
        self->_table = createTable(2 * SMALL_COUNT);
        if (self->_table == NULL)
            __CFRaiseNoMemory(self, selector, count + 1);
        renumber(self);
    }
    if (self->_table != NULL && !CFBasicHashTryReserve(self->_table, (CFIndex)count + 1))
        __CFRaiseNoMemory(self, selector, count + 1);
    if (!_CFArrayTryReplaceValues(self->_list, CFRangeMake((CFIndex)index, 0),
                                  (const void **)&object, 1))
        __CFRaiseNoMemory(self, selector, count + 1);
    if (self->_table == NULL)
        return;
    if (index == 0 && count > 0)
        self->_offset--;
    setIndex(self, object, index);
}

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    NSUInteger const count = COUNT;

    if (object == nil)
        __CFRaiseNil(self, _cmd, "object");
    if (index > count)
        __CFRaiseIndex(self, _cmd, index, count);
    if (FIND(object) == NSNotFound)
        insert(self, _cmd, object, index);
}

- (void)addObject:(id)object
{
    if (object == nil)
        __CFRaiseNil(self, _cmd, "object");
    if (_table != NULL ? CFBasicHashFindBucket(_table, (uintptr_t)object).count == 0
                       : FIND(object) == NSNotFound)
        insert(self, _cmd, object, COUNT);
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    NSUInteger const count = COUNT;

    if (index >= count)
        __CFRaiseIndex(self, _cmd, index, count);
    if (_table != NULL) {
        CFBasicHashRemoveValue(_table, (uintptr_t)OBJECTS[index]);
        if (index == 0)
            _offset++;
    }
    /* To remove needs no memory. */
    _CFArrayTryReplaceValues(_list, CFRangeMake((CFIndex)index, 1), NULL, 0);
}

- (void)removeObject:(id)object
{
    NSUInteger const index = object == nil ? NSNotFound : findToChange(self, object);

    if (index != NSNotFound)
        [self removeObjectAtIndex:index];
}

- (void)removeAllObjects
{
    if (_table != NULL)
        CFRelease(_table);
    _table = NULL;
    _offset = 0;
    _strayed = 0;
    _CFArrayRemoveAllValues(_list);
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    NSUInteger const count = COUNT;
    NSUInteger present;

    if (object == nil)
        __CFRaiseNil(self, _cmd, "object");
    if (index >= count)
        __CFRaiseIndex(self, _cmd, index, count);
    present = findToChange(self, object);
    /* An object that is at another index stays there. */
    if (present != NSNotFound && present != index)
        return;
    if (_table != NULL) {
        CFBasicHashRemoveValue(_table, (uintptr_t)OBJECTS[index]);
        if (!CFBasicHashTrySetValue(_table, (uintptr_t)object, (uintptr_t)((long)index + _offset),
                                    sameKey, true)) {
            /* The table was as large before, so its memory is there. */
            HALT;
        }
    }
    _CFArrayTryReplaceValues(_list, CFRangeMake((CFIndex)index, 1), (const void **)&object, 1);
}

- (void)exchangeObjectAtIndex:(NSUInteger)first withObjectAtIndex:(NSUInteger)second
{
    NSUInteger const count = COUNT;
    id *const objects = (id *)OBJECTS;
    id object;

    if (first >= count || second >= count)
        __CFRaiseIndex(self, _cmd, first >= count ? first : second, count);
    object = objects[first];
    objects[first] = objects[second];
    objects[second] = object;
    ++*_CFArrayGetMutationsPtr(_list);
    if (_table != NULL) {
        setIndex(self, objects[first], first);
        setIndex(self, objects[second], second);
    }
}

/* Leaves out the objects of the list `gone`, in one pass. */
static void arrange(__NSOrderedSetM *self, id const *order, NSUInteger count, id const *gone,
                    NSUInteger goneCount)
{
    if (self->_table != NULL) {
        for (NSUInteger i = 0; i < goneCount; i++)
            CFBasicHashRemoveValue(self->_table, (uintptr_t)gone[i]);
    }
    /* The objects are released by the array, and find the set whole if they look. */
    for (NSUInteger i = 0; i < goneCount; i++)
        [gone[i] retain];
    _CFArrayArrangeValues(self->_list, (const void **)order, (CFIndex)count, (const void **)gone,
                          (CFIndex)goneCount);
    renumber(self);
    for (NSUInteger i = 0; i < goneCount; i++)
        [gone[i] release];
}

- (void)__keepObjects:(BOOL (^)(id object))test
{
    NSUInteger const count = COUNT;
    unsigned long const mutations = *[self __mutations];
    NSUInteger kept = 0, removed = 0;

    if (count == 0)
        return;
    CF_OBJECT_LIST(order, count);
    CF_OBJECT_LIST(gone, count);
    [self getObjects:order range:NSMakeRange(0, count)];
    for (NSUInteger i = 0; i < count; i++) {
        id const object = order[i];

        if (test(object))
            order[kept++] = object;
        else
            gone[removed++] = object;
    }
    if (*[self __mutations] != mutations)
        __CFRaiseMutated(self);
    if (removed > 0)
        arrange(self, order, kept, gone, removed);
}

- (void)removeObjectsInRange:(NSRange)range
{
    NSUInteger const count = COUNT;

    __CFCheckRange(self, _cmd, range, count);
    if (range.length == 0)
        return;
    if (range.length == count) {
        [self removeAllObjects];
        return;
    }
    if (_table != NULL) {
        for (NSUInteger i = 0; i < range.length; i++)
            CFBasicHashRemoveValue(_table, (uintptr_t)OBJECTS[range.location + i]);
        if (range.location == 0)
            _offset += (long)range.length;
    }
    _CFArrayTryReplaceValues(_list, CFRangeMake((CFIndex)range.location, (CFIndex)range.length),
                             NULL, 0);
}

- (void)replaceObjectsInRange:(NSRange)range withObjects:(id const *)objects count:(NSUInteger)count
{
    NSUInteger const before = COUNT;
    __NSOrderedSetM *result;

    __CFCheckRange(self, _cmd, range, before);
    __CFCheckObjects(self, _cmd, objects, count);
    __CFCheckCapacity(self, _cmd, before - range.length + count);
    if (range.length == 0 && count == 0)
        return;
    /* What stays goes into the table first, so that it wins over an equal new object. */
    CF_OBJECT_LIST(all, before - range.length + count);
    CF_OBJECT_LIST(added, count);
    NSUInteger const tail = before - NSMaxRange(range);
    NSUInteger addedCount = 0;

    [self getObjects:all range:NSMakeRange(0, range.location)];
    [self getObjects:all + range.location range:NSMakeRange(NSMaxRange(range), tail)];
    memcpy(all + range.location + tail, objects, count * sizeof(id));
    result = [createMutableWith(self, _cmd, all, before - range.length + count) autorelease];
    /* Its order is the head, the tail, the new ones: the new ones go between the two. */
    addedCount = [result count] - range.location - tail;
    [result getObjects:added range:NSMakeRange(range.location + tail, addedCount)];
    memmove(all + range.location + addedCount, all + range.location, tail * sizeof(id));
    memcpy(all + range.location, added, addedCount * sizeof(id));
    _CFArrayArrangeValues(result->_list, (const void **)all,
                          (CFIndex)(range.location + addedCount + tail), NULL, 0);
    renumber(result);

    /* The old storage goes with `result`. The change is counted in the storage that stays. */
    unsigned long const mutations = *_CFArrayGetMutationsPtr(_list);
    CFMutableArrayRef const list = _list;
    CFBasicHashRef const table = _table;
    _list = result->_list;
    _table = result->_table;
    _offset = 0;
    _strayed = 0;
    *_CFArrayGetMutationsPtr(_list) = mutations + 1;
    ++*_CFArrayGetMutationsPtr(list);
    result->_list = list;
    result->_table = table;
}

- (void)sortRange:(NSRange)range
            options:(NSSortOptions)options
    usingComparator:(NSComparator)comparator
{
    NSUInteger const count = COUNT;
    unsigned long const mutations = *[self __mutations];

    __CFCheckRange(self, _cmd, range, count);
    CF_OBJECT_LIST(order, count);
    [self getObjects:order range:NSMakeRange(0, count)];
    __CFSortObjects(self, _cmd, order + range.location, range.length, options, comparator);
    if (*[self __mutations] != mutations)
        __CFRaiseMutated(self);
    arrange(self, order, count, NULL, 0);
}

@end

#pragma mark As an array and as a set

@implementation __NSOrderedSetArrayProxy

- (void)dealloc
{
    [_orderedSet release];
    [super dealloc];
}

- (NSUInteger)count
{
    return [_orderedSet count];
}

- (id)objectAtIndex:(NSUInteger)index
{
    return [_orderedSet objectAtIndex:index];
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    [_orderedSet getObjects:objects range:range];
}

- (NSUInteger)indexOfObject:(id)object
{
    return [_orderedSet indexOfObject:object];
}

- (id const *)__contiguousObjects
{
    return [_orderedSet __contiguousObjects];
}

- (unsigned long const *)__mutations
{
    return [_orderedSet __mutations];
}

- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)state
                                  objects:(id *)buffer
                                    count:(NSUInteger)length
{
    return [_orderedSet countByEnumeratingWithState:state objects:buffer count:length];
}

@end

@implementation __NSOrderedSetSetProxy

- (void)dealloc
{
    [_orderedSet release];
    [super dealloc];
}

- (NSUInteger)count
{
    return [_orderedSet count];
}

- (id)member:(id)object
{
    NSUInteger const index = [_orderedSet indexOfObject:object];

    return index == NSNotFound ? nil : [_orderedSet objectAtIndex:index];
}

- (NSEnumerator *)objectEnumerator
{
    return __CFEnumeratorOf(_orderedSet);
}

- (unsigned long const *)__mutations
{
    return [_orderedSet __mutations];
}

- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)state
                                  objects:(id *)buffer
                                    count:(NSUInteger)length
{
    return [_orderedSet countByEnumeratingWithState:state objects:buffer count:length];
}

@end

#pragma mark What +alloc gives

@implementation __NSPlaceholderOrderedSet

CF_STATIC_LIFECYCLE

- (id)init
{
    return self == (id)&placeholder ? createSet(self, _cmd, NULL, 0) : createMutable(self, _cmd, 0);
}

- (id)initWithCapacity:(NSUInteger)capacity
{
    NSUInteger const most = 1 << 16;

    /* A capacity is only a hint, so a large one is not taken at its word. */
    __CFCheckCapacity(self, _cmd, capacity);
    return self == (id)&placeholder ? createSet(self, _cmd, NULL, 0)
                                    : createMutable(self, _cmd, capacity < most ? capacity : most);
}

- (id)initWithObjects:(id const *)objects count:(NSUInteger)count
{
    __CFCheckObjects(self, _cmd, objects, count);
    return self == (id)&placeholder ? createSet(self, _cmd, objects, count)
                                    : createMutableWith(self, _cmd, objects, count);
}

@end
