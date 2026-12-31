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
    /* The sum of how far each object is from the index in the table, or more. */
    NSUInteger _moved;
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

/* How many steps a search may take on average before the indexes are written again. */
#define MOST_STRAYED 64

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
static NSUInteger find(id collection, id const *objects, NSUInteger count, CFBasicHashRef table,
                       long offset, id object, unsigned long const *mutations)
{
    CFBasicHashBucket bucket;
    NSUInteger start;

    if (table == NULL) {
        unsigned long const before = __CFMutationCount(mutations);

        for (NSUInteger i = 0; i < count; i++) {
            if (__CFObjectsEqual(objects[i], object))
                return i;
            if (__CFMutationCount(mutations) != before)
                __CFRaiseMutated(collection);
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
        if (start + distance < count && objects[start + distance] == (id)bucket.weak_key)
            return start + distance;
        if (distance <= start && objects[start - distance] == (id)bucket.weak_key)
            return start - distance;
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
                if (find(receiver, unique, found, NULL, 0, objects[i], NULL) != NSNotFound)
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
    __CFRaiseNotConcrete([self autorelease], _cmd);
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
    if ([self __mutations] == NULL)
        __CFKeepObjects(objects, count);
    __CFSortObjects(self, _cmd, objects, count, options, comparator, [self __mutations]);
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
    /* Not self: a subclass may have an -init that calls this. */
    return [super init];
}

- (id)initWithObjects:(id const *)objects count:(NSUInteger)count
{
    __CFCheckObjects(self, _cmd, objects, count);
    self = [self init];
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
    id const objects[] = {[self objectAtIndex:low], [self objectAtIndex:high]};

    __CFKeepObjects(objects, 2);
    /* An object can be in the set only once, so both go before one comes back. */
    if (low != high) {
        [self removeObjectAtIndex:high];
        [self removeObjectAtIndex:low];
        [self insertObject:objects[1] atIndex:low];
        [self insertObject:objects[0] atIndex:high];
    }
}

- (void)replaceObjectsInRange:(NSRange)range withObjects:(id const *)objects count:(NSUInteger)count
{
    NSUInteger next = range.location;

    __CFCheckRange(self, _cmd, range, [self count]);
    __CFCheckObjects(self, _cmd, objects, count);
    /* This set may have the only references. */
    __CFKeepObjects(objects, count);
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
    /* One pass; for a few objects it costs more than it saves. A copy, because `array` can be this
       set's own -array. */
    if ([array count] <= 8) {
        for (id object in [[array copy] autorelease])
            [self removeObject:object];
        return;
    }
    NSSet *const gone = [NSSet setWithArray:array];
    [self __keepObjects:^BOOL(id object) {
      return ![gone containsObject:object];
    }];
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
    __CFKeepObjects(objects, range.length);
    __CFSortObjects(self, _cmd, objects, range.length, options, comparator, NULL);
    [self replaceObjectsInRange:range withObjects:objects count:range.length];
}

@end

#pragma mark Storage that cannot change

@implementation __NSOrderedSetI

CF_ALLOC_GIVES(placeholder)

#define OBJECTS _objects
#define COUNT _count
#define FIND(object) find(self, _objects, _count, _table, 0, object, NULL)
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

CF_ALLOC_GIVES(mutablePlaceholder)

#define OBJECTS ((id const *)_CFArrayGetValuesPtr(_list))
#define COUNT ((NSUInteger)_CFNonObjCArrayGetCount(_list))
#define FIND(object)                                                                               \
    find(self, OBJECTS, COUNT, _table, _offset, object, _CFArrayGetMutationsPtr(_list))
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

/* The table with the right index of every object. It cannot fail: an object whose -hash raises, or
   gives another number than when it went in, is found from its old index. */
static void renumber(__NSOrderedSetM *self)
{
    id const *const objects = (id const *)_CFArrayGetValuesPtr(self->_list);
    NSUInteger const count = (NSUInteger)_CFNonObjCArrayGetCount(self->_list);

    self->_offset = 0;
    self->_moved = 0;
    if (self->_table == NULL)
        return;
    @try {
        for (NSUInteger i = 0; i < count; i++)
            CFBasicHashUpdateValue(self->_table, (uintptr_t)objects[i], i);
    }
    @catch (...) {
    }
}

/* `length` places came or went with `before` objects before them and `after` behind. The offset
   takes up the change for the longer part; the indexes of the shorter one are off by it. When a
   search costs MOST_STRAYED steps on average, all indexes are written again. */
static void noteMove(__NSOrderedSetM *self, NSUInteger before, NSUInteger after, long length)
{
    NSUInteger const shorter = before < after ? before : after;

    if (before < after)
        self->_offset -= length;
    self->_moved += shorter * (NSUInteger)labs(length);
    if (self->_moved > MOST_STRAYED * (before + after))
        renumber(self);
}

/* Takes an object, which is still alive, out of the table. The table has no reference to it, so it
   must go even if its -hash or -isEqual: gives something else than when it went in. */
static void forget(CFBasicHashRef table, id object)
{
    CFBasicHashBucket bucket = {0};
    CFIndex buckets;

    @try {
        bucket = CFBasicHashFindBucket(table, (uintptr_t)object);
    }
    @catch (...) {
        bucket.count = 0;
    }
    if (bucket.count == 0 || bucket.weak_key != (uintptr_t)object) {
        buckets = CFBasicHashGetNumBuckets(table);
        for (CFIndex i = 0; i < buckets; i++) {
            bucket = CFBasicHashGetBucket(table, i);
            if (bucket.count > 0 && bucket.weak_key == (uintptr_t)object)
                break;
            bucket.count = 0;
        }
    }
    if (bucket.count > 0)
        CFBasicHashRemoveValueAtIndex(table, bucket.idx);
}

/* A table for the objects of the set, or an exception. */
static CFBasicHashRef createOwnTable(__NSOrderedSetM *self, SEL selector)
{
    id const *const objects = (id const *)_CFArrayGetValuesPtr(self->_list);
    NSUInteger const count = (NSUInteger)_CFNonObjCArrayGetCount(self->_list);
    CFBasicHashRef const table = createTable(2 * SMALL_COUNT);

    if (table == NULL)
        __CFRaiseNoMemory(self, selector, count + 1);
    @try {
        for (NSUInteger i = 0; i < count; i++)
            CFBasicHashTrySetValue(table, (uintptr_t)objects[i], i, sameKey, false);
    }
    @catch (id exception) {
        CFRelease(table);
        @throw;
    }
    return table;
}

/* An object that is not in the set. It goes into the table first, because its -hash can raise, and
   to take it out again needs no memory. */
static void insert(__NSOrderedSetM *self, SEL selector, id object, NSUInteger index)
{
    NSUInteger const count = (NSUInteger)_CFNonObjCArrayGetCount(self->_list);
    long offset;

    __CFCheckCapacity(self, selector, count + 1);
    if (self->_table == NULL && count >= SMALL_COUNT) {
        self->_table = createOwnTable(self, selector);
        self->_offset = 0;
        self->_moved = 0;
    }
    if (self->_table != NULL) {
        /* What noteMove will make of it. */
        offset = self->_offset - (index < count - index ? 1 : 0);
        if (!CFBasicHashTrySetValue(self->_table, (uintptr_t)object,
                                    (uintptr_t)((long)index + offset), sameKey, false))
            __CFRaiseNoMemory(self, selector, count + 1);
    }
    if (!_CFArrayTryReplaceValues(self->_list, CFRangeMake((CFIndex)index, 0),
                                  (const void **)&object, 1)) {
        if (self->_table != NULL)
            forget(self->_table, object);
        __CFRaiseNoMemory(self, selector, count + 1);
    }
    if (self->_table != NULL)
        noteMove(self, index, count - index, 1);
}

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    NSUInteger const count = COUNT;

    if (object == nil)
        __CFRaiseNil(self, _cmd, "object");
    if (index > count)
        __CFRaiseIndex(self, _cmd, index, count);
    if (![self containsObject:object])
        insert(self, _cmd, object, index);
}

- (void)addObject:(id)object
{
    if (object == nil)
        __CFRaiseNil(self, _cmd, "object");
    if (![self containsObject:object])
        insert(self, _cmd, object, COUNT);
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    NSUInteger const count = COUNT;

    if (index >= count)
        __CFRaiseIndex(self, _cmd, index, count);
    if (_table != NULL)
        forget(_table, OBJECTS[index]);
    id const object = [OBJECTS[index] retain];
    /* To remove one needs no memory. */
    _CFArrayTryReplaceValues(_list, CFRangeMake((CFIndex)index, 1), NULL, 0);
    if (_table != NULL)
        noteMove(self, index, count - index - 1, -1);
    /* Its -dealloc finds the set as it is now. */
    [object release];
}

- (void)removeObject:(id)object
{
    NSUInteger const index = [self indexOfObject:object];

    if (index != NSNotFound)
        [self removeObjectAtIndex:index];
}

- (void)removeAllObjects
{
    if (_table != NULL)
        CFRelease(_table);
    _table = NULL;
    _offset = 0;
    _moved = 0;
    _CFArrayRemoveAllValues(_list);
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    NSUInteger const count = COUNT;
    uintptr_t const value = (uintptr_t)((long)index + _offset);
    NSUInteger present;

    if (object == nil)
        __CFRaiseNil(self, _cmd, "object");
    if (index >= count)
        __CFRaiseIndex(self, _cmd, index, count);
    present = FIND(object);
    /* An object that is at another index stays there. */
    if (present != NSNotFound && present != index)
        return;
    if (_table != NULL && present == index) {
        CFBasicHashReplaceValue(_table, (uintptr_t)object, value);
    }
    else if (_table != NULL) {
        if (!CFBasicHashTrySetValue(_table, (uintptr_t)object, value, sameKey, true))
            __CFRaiseNoMemory(self, _cmd, count + 1);
        forget(_table, OBJECTS[index]);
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
    if (_table != NULL) {
        CFBasicHashUpdateValue(_table, (uintptr_t)objects[first],
                               (uintptr_t)((long)second + _offset));
        CFBasicHashUpdateValue(_table, (uintptr_t)objects[second],
                               (uintptr_t)((long)first + _offset));
    }
    object = objects[first];
    objects[first] = objects[second];
    objects[second] = object;
    ++*_CFArrayGetMutationsPtr(_list);
}

/* The set with this order, without the objects of the list `gone`, in one pass. */
static void arrange(__NSOrderedSetM *self, id const *order, NSUInteger count, id const *gone,
                    NSUInteger goneCount)
{
    /* They are released when the set is whole, because a -dealloc can look at it. */
    for (NSUInteger i = 0; i < goneCount; i++) {
        if (self->_table != NULL)
            forget(self->_table, gone[i]);
        [gone[i] retain];
    }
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
        /* The test may have released the next one. */
        if (*[self __mutations] != mutations)
            __CFRaiseMutated(self);
    }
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
    CF_OBJECT_LIST(gone, range.length);
    [self getObjects:gone range:range];
    for (NSUInteger i = 0; i < range.length; i++)
        [gone[i] retain];
    BOOL const removed = _CFArrayTryReplaceValues(
        _list, CFRangeMake((CFIndex)range.location, (CFIndex)range.length), NULL, 0);
    if (removed && _table != NULL) {
        for (NSUInteger i = 0; i < range.length; i++)
            forget(_table, gone[i]);
        noteMove(self, range.location, count - NSMaxRange(range), -(long)range.length);
    }
    for (NSUInteger i = 0; i < range.length; i++)
        [gone[i] release];
    if (!removed)
        __CFRaiseNoMemory(self, _cmd, range.length);
}

static void reverse(id *objects, NSUInteger count)
{
    for (NSUInteger i = 0; i < count / 2; i++) {
        id const object = objects[i];

        objects[i] = objects[count - 1 - i];
        objects[count - 1 - i] = object;
    }
}

/* Puts the last `added` objects of the list before the first `tail` ones. */
static void rotate(id *objects, NSUInteger tail, NSUInteger added)
{
    if (tail == 0 || added == 0)
        return;
    reverse(objects, tail);
    reverse(objects + tail, added);
    reverse(objects, tail + added);
}

- (void)replaceObjectsInRange:(NSRange)range withObjects:(id const *)objects count:(NSUInteger)count
{
    NSUInteger const before = COUNT;
    unsigned long const mutations = *[self __mutations];

    __CFCheckRange(self, _cmd, range, before);
    __CFCheckObjects(self, _cmd, objects, count);
    __CFCheckCapacity(self, _cmd, before - range.length + count);
    if (range.length == 0 && count == 0)
        return;
    NSUInteger const kept = before - range.length;
    NSUInteger const tail = before - NSMaxRange(range);
    NSUInteger added = 0;
    CFBasicHashRef table = NULL;
    CF_OBJECT_LIST(gone, range.length);
    CF_OBJECT_LIST(order, kept + count);

    /* The new objects are at the end of the list until their number is known. */
    [self getObjects:gone range:range];
    [self getObjects:order range:NSMakeRange(0, range.location)];
    [self getObjects:order + range.location range:NSMakeRange(NSMaxRange(range), tail)];
    @try {
        if (kept + count > SMALL_COUNT) {
            table = createTable(kept + count);
            if (table == NULL)
                __CFRaiseNoMemory(self, _cmd, kept + count);
        }
        /* What stays goes into the table first, so that it wins over an equal new object. */
        for (NSUInteger i = 0; i < kept + count; i++) {
            BOOL const stays = i < kept;
            id const object = stays ? order[i] : objects[i - kept];
            BOOL isNew = YES;

            if (table != NULL) {
                CFIndex const entries = CFBasicHashGetCount(table);

                CFBasicHashTrySetValue(table, (uintptr_t)object, i, sameKey, false);
                isNew = CFBasicHashGetCount(table) != entries;
            }
            else if (!stays) {
                isNew = find(self, order, kept + added, NULL, 0, object,
                             _CFArrayGetMutationsPtr(_list)) == NSNotFound;
            }
            if (*[self __mutations] != mutations)
                __CFRaiseMutated(self);
            if (!stays && isNew)
                order[kept + added++] = object;
        }
        if (!_CFArrayTryReserve(_list, (CFIndex)(kept + added)))
            __CFRaiseNoMemory(self, _cmd, kept + added);
        rotate(order + range.location, tail, added);
    }
    @catch (id exception) {
        if (table != NULL)
            CFRelease(table);
        @throw;
    }
    /* From here on nothing can fail. An object can be in both lists. */
    for (NSUInteger i = 0; i < added; i++)
        [order[range.location + i] retain];
    if (_table != NULL)
        CFRelease(_table);
    _table = NULL;
    if (table != NULL && kept + added <= SMALL_COUNT)
        CFRelease(table);
    else
        _table = table;
    arrange(self, order, kept + added, NULL, 0);
    for (NSUInteger i = 0; i < range.length; i++)
        [gone[i] release];
}

- (void)sortRange:(NSRange)range
            options:(NSSortOptions)options
    usingComparator:(NSComparator)comparator
{
    NSUInteger const count = COUNT;

    __CFCheckRange(self, _cmd, range, count);
    CF_OBJECT_LIST(order, count);
    [self getObjects:order range:NSMakeRange(0, count)];
    __CFSortObjects(self, _cmd, order + range.location, range.length, options, comparator,
                    [self __mutations]);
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
