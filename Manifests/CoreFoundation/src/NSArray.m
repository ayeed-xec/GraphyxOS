/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSArray and NSMutableArray. The public classes implement everything on the primitives, so that
 * a program's subclass works with every method and every CF function; the hidden classes below
 * them have the storage and override what it makes faster (ADR-490, ADR-491, ADR-496).
 */

#include "CFCollections.h"

/* The object at an index of an array, whose objects may be in one block of memory. */
#define OBJECT_AT(self, objects, index)                                                            \
    ((objects) != NULL ? (objects)[index] : [(self) objectAtIndex:(index)])

__attribute__((visibility("hidden"), objc_nonlazy_class))
@interface __NSArray0 : NSArray
@end

__attribute__((visibility("hidden")))
@interface __NSSingleObjectArrayI : NSArray {
  @package
    id _object;
}
@end

__attribute__((visibility("hidden")))
@interface __NSArrayI : NSArray {
  @package
    NSUInteger _count;
    id _objects[];
}
@end

__attribute__((visibility("hidden")))
@interface __NSArrayM : NSMutableArray
@end

__attribute__((visibility("hidden"), objc_nonlazy_class))
@interface __NSPlaceholderArray : NSMutableArray
@end

CF_STATIC_OBJECT(emptyArray, "__NSArray0");
CF_STATIC_OBJECT(placeholder, "__NSPlaceholderArray");
CF_STATIC_OBJECT(mutablePlaceholder, "__NSPlaceholderArray");

/* CFInternal.h has this name for CoreFoundation's own functions. */
id const __NSArray0__ = (id)&emptyArray;

#pragma mark Making arrays

/* An array for `count` objects whose places are to be filled; it has none until then. */
static __NSArrayI *allocateArray(id receiver, SEL selector, NSUInteger count)
{
    __NSArrayI *array = nil;

    __CFCheckCapacity(receiver, selector, count);
    array = class_createInstance([__NSArrayI class], count * sizeof(id));
    if (array == nil)
        __CFRaiseNoMemory(receiver, selector, count);
    return array;
}

static NSArray *singleObjectArray(id receiver, SEL selector, id object)
{
    __NSSingleObjectArrayI *const array = class_createInstance([__NSSingleObjectArrayI class], 0);

    if (array == nil)
        __CFRaiseNoMemory(receiver, selector, 1);
    array->_object = [object retain];
    return array;
}

/* Of the class that the count asks for. The objects are not nil. */
static id createArray(id receiver, SEL selector, id const *objects, NSUInteger count)
{
    __NSArrayI *array;

    if (count == 0)
        return __NSArray0__;
    if (count == 1)
        return singleObjectArray(receiver, selector, objects[0]);
    array = allocateArray(receiver, selector, count);
    for (NSUInteger i = 0; i < count; i++)
        array->_objects[i] = [objects[i] retain];
    array->_count = count;
    return array;
}

/* Copies objects of any array to their places in a new one, and gives the new one up if the class
   of `other` raises. They are retained when all are there. */
static void fillPlaces(__NSArrayI *array, NSUInteger place, NSArray *other, NSRange range)
{
    id const *const objects = [other __contiguousObjects];

    if (objects != NULL && NSMaxRange(range) <= [other count]) {
        memcpy(array->_objects + place, objects + range.location, range.length * sizeof(id));
        return;
    }
    @try {
        [other getObjects:array->_objects + place range:range];
    }
    @catch (...) {
        [array release];
        @throw;
    }
}

/* Retains all the objects, which are an array's own from then on. */
static id fillEnd(__NSArrayI *array, NSUInteger count)
{
    for (NSUInteger i = 0; i < count; i++)
        [array->_objects[i] retain];
    array->_count = count;
    return array;
}

/* The objects of another array, which may be of any class. */
static id createArrayFrom(id receiver, SEL selector, NSArray *other)
{
    NSUInteger const count = [other count];
    __NSArrayI *array;

    if (count < 2) {
        id object = count == 0 ? nil : [other objectAtIndex:0];
        return createArray(receiver, selector, &object, count);
    }
    array = allocateArray(receiver, selector, count);
    fillPlaces(array, 0, other, NSMakeRange(0, count));
    return fillEnd(array, count);
}

static BOOL cannotChange(NSArray *array)
{
    Class const class = object_getClass(array);

    return class == [__NSArrayI class] || class == [__NSSingleObjectArrayI class] ||
           class == [__NSArray0 class];
}

static id createMutable(id receiver, SEL selector, NSUInteger capacity)
{
    CFMutableArrayRef array;

    __CFCheckCapacity(receiver, selector, capacity);
    array = CFArrayCreateMutable(kCFAllocatorSystemDefault, 0, &kCFTypeArrayCallBacks);
    if (array != NULL && capacity > 0 && !_CFArrayTryReserve(array, (CFIndex)capacity)) {
        CFRelease(array);
        array = NULL;
    }
    if (array == NULL)
        __CFRaiseNoMemory(receiver, selector, capacity);
    return __CFAsObjectOf(array, [__NSArrayM class]);
}

/* A capacity is only a hint, so a large one is not taken at its word. */
static NSUInteger likelyCapacity(NSUInteger capacity)
{
    NSUInteger const most = 1 << 16;

    return capacity < most ? capacity : most;
}

#pragma mark NSArray

@implementation NSArray

+ (id)allocWithZone:(struct _NSZone *)zone
{
    if (self == [NSArray class])
        return (id)&placeholder;
    if (self == [NSMutableArray class])
        return (id)&mutablePlaceholder;
    return [super allocWithZone:zone];
}

+ (id)array
{
    return [[[self alloc] init] autorelease];
}

+ (id)arrayWithObject:(id)object
{
    return [[[self alloc] initWithObjects:&object count:1] autorelease];
}

+ (id)arrayWithObjects:(id const *)objects count:(NSUInteger)count
{
    return [[[self alloc] initWithObjects:objects count:count] autorelease];
}

+ (id)arrayWithObjects:(id)first, ...
{
    __attribute__((cleanup(__CFFreeArguments))) __CFArgumentList list = {NULL, 0, 0};
    va_list arguments;

    va_start(arguments, first);
    __CFCollectArguments(&list, self, _cmd, first, arguments);
    va_end(arguments);
    return [[[self alloc] initWithObjects:list.objects count:list.count] autorelease];
}

+ (id)arrayWithArray:(NSArray *)other
{
    return [[[self alloc] initWithArray:other copyItems:NO] autorelease];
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

- (id)initWithObjects:(id)first, ...
{
    __attribute__((cleanup(__CFFreeArguments))) __CFArgumentList list = {NULL, 0, 0};
    va_list arguments;

    va_start(arguments, first);
    __CFCollectArguments(&list, self, _cmd, first, arguments);
    va_end(arguments);
    return [self initWithObjects:list.objects count:list.count];
}

- (id)initWithArray:(NSArray *)other
{
    return [self initWithArray:other copyItems:NO];
}

- (id)initWithArray:(NSArray *)other copyItems:(BOOL)copy
{
    NSUInteger const count = [other count];
    CF_OBJECT_LIST(objects, count);
    NSUInteger copied = 0;

    [other getObjects:objects range:NSMakeRange(0, count)];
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

#pragma mark Primitives

- (NSUInteger)count
{
    __CFRaiseAbstract(self, _cmd, "NSArray");
}

- (id)objectAtIndex:(NSUInteger)index
{
    (void)index;
    __CFRaiseAbstract(self, _cmd, "NSArray");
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

- (void)getObjects:(id *)objects
{
    [self getObjects:objects range:NSMakeRange(0, [self count])];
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

static NSUInteger search(NSArray *self, SEL selector, id object, NSRange range, BOOL identical)
{
    id const *const objects = [self __contiguousObjects];
    unsigned long const *const mutations = [self __mutations];
    unsigned long const start = __CFMutationCount(mutations);
    NSUInteger const end = NSMaxRange(range);

    __CFCheckRange(self, selector, range, [self count]);
    if (object == nil)
        return NSNotFound;
    for (NSUInteger i = range.location; i < end; i++) {
        id const candidate = OBJECT_AT(self, objects, i);
        if (candidate == object || (!identical && [object isEqual:candidate]))
            return i;
        if (__CFMutationCount(mutations) != start)
            __CFRaiseMutated(self);
    }
    return NSNotFound;
}

- (NSUInteger)indexOfObject:(id)object
{
    return search(self, _cmd, object, NSMakeRange(0, [self count]), NO);
}

- (NSUInteger)indexOfObject:(id)object inRange:(NSRange)range
{
    return search(self, _cmd, object, range, NO);
}

- (NSUInteger)indexOfObjectIdenticalTo:(id)object
{
    return search(self, _cmd, object, NSMakeRange(0, [self count]), YES);
}

- (NSUInteger)indexOfObjectIdenticalTo:(id)object inRange:(NSRange)range
{
    return search(self, _cmd, object, range, YES);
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
    /* One at a time: the first that passes is the answer. */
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

- (id)firstObjectCommonWithArray:(NSArray *)other
{
    NSSet *const others = [other count] > 8 ? [NSSet setWithArray:other] : nil;

    for (id object in self) {
        if (others != nil ? [others containsObject:object] : [other containsObject:object])
            return object;
    }
    return nil;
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
    __CFEnumerateIndexes(self, [self count], options, [self __mutations],
                         ^(NSUInteger index, BOOL *stop) {
                           block(OBJECT_AT(self, objects, index), index, stop);
                         });
}

- (void)makeObjectsPerformSelector:(SEL)selector
{
    if (selector == NULL)
        __CFRaiseNil(self, _cmd, "selector");
    for (id object in self)
        ((void (*)(id, SEL))objc_msgSend)(object, selector);
}

- (void)makeObjectsPerformSelector:(SEL)selector withObject:(id)argument
{
    if (selector == NULL)
        __CFRaiseNil(self, _cmd, "selector");
    for (id object in self)
        ((void (*)(id, SEL, id))objc_msgSend)(object, selector, argument);
}

#pragma mark Comparison

/* Whether the array is a CFArray. */
static BOOL isStorage(NSArray *array)
{
    Class const class = object_getClass(array);

    return class == [__NSCFArray class] || class == [__NSArrayM class];
}

/* Whether it holds values that need not be objects: only its callbacks know what they are. */
static BOOL holdsOther(NSArray *array)
{
    return object_getClass(array) == [__NSCFArray class] &&
           !_CFArrayHoldsObjects((CFArrayRef)array);
}

- (BOOL)isEqual:(id)other
{
    return other == self ||
           ([other isKindOfClass:[NSArray class]] && [self isEqualToArray:(NSArray *)other]);
}

- (NSUInteger)hash
{
    return [self count];
}

- (BOOL)isEqualToArray:(NSArray *)other
{
    NSUInteger const count = [self count];
    id const *const mine = [self __contiguousObjects];
    id const *const theirs = [other __contiguousObjects];
    unsigned long const *const myMutations = [self __mutations];
    unsigned long const *const theirMutations = [other __mutations];
    unsigned long const myStart = __CFMutationCount(myMutations);
    unsigned long const theirStart = __CFMutationCount(theirMutations);

    if (other == self)
        return YES;
    if (other == nil || [other count] != count)
        return NO;
    if (holdsOther(self) || holdsOther(other))
        return isStorage(self) && isStorage(other) &&
               (holdsOther(other) ? _CFNonObjCEqual(self, other) : _CFNonObjCEqual(other, self));
    for (NSUInteger i = 0; i < count; i++) {
        if (!__CFObjectsEqual(OBJECT_AT(self, mine, i), OBJECT_AT(other, theirs, i)))
            return NO;
        if (__CFMutationCount(myMutations) != myStart)
            __CFRaiseMutated(self);
        if (__CFMutationCount(theirMutations) != theirStart)
            __CFRaiseMutated(other);
    }
    return YES;
}

- (CFTypeID)_cfTypeID
{
    return _kCFRuntimeIDCFArray;
}

#pragma mark Other arrays

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return createArrayFrom(self, _cmd, self);
}

- (id)mutableCopyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return [[NSMutableArray alloc] initWithArray:self copyItems:NO];
}

- (NSArray *)arrayByAddingObject:(id)object
{
    NSUInteger const count = [self count];
    __NSArrayI *array;

    if (object == nil)
        __CFRaiseNil(self, _cmd, "object");
    if (count == 0)
        return [createArray(self, _cmd, &object, 1) autorelease];
    array = allocateArray(self, _cmd, count + 1);
    fillPlaces(array, 0, self, NSMakeRange(0, count));
    array->_objects[count] = object;
    return [fillEnd(array, count + 1) autorelease];
}

- (NSArray *)arrayByAddingObjectsFromArray:(NSArray *)other
{
    NSUInteger const count = [self count], more = [other count];
    __NSArrayI *array;

    if (more == 0)
        return [[self copy] autorelease];
    if (count + more == 1)
        return [createArrayFrom(self, _cmd, other) autorelease];
    array = allocateArray(self, _cmd, count + more);
    fillPlaces(array, 0, self, NSMakeRange(0, count));
    fillPlaces(array, count, other, NSMakeRange(0, more));
    return [fillEnd(array, count + more) autorelease];
}

- (NSArray *)subarrayWithRange:(NSRange)range
{
    __NSArrayI *array;

    __CFCheckRange(self, _cmd, range, [self count]);
    if (range.length < 2) {
        id object = range.length == 0 ? nil : [self objectAtIndex:range.location];
        return [createArray(self, _cmd, &object, range.length) autorelease];
    }
    array = allocateArray(self, _cmd, range.length);
    fillPlaces(array, 0, self, range);
    return [fillEnd(array, range.length) autorelease];
}

- (NSArray *)sortedArrayWithOptions:(NSSortOptions)options usingComparator:(NSComparator)comparator
{
    NSUInteger const count = [self count];
    CF_OBJECT_LIST(objects, count);

    [self getObjects:objects range:NSMakeRange(0, count)];
    if ([self __mutations] == NULL)
        __CFKeepObjects(objects, count);
    __CFSortObjects(self, _cmd, objects, count, options, comparator, [self __mutations]);
    return [createArray(self, _cmd, objects, count) autorelease];
}

- (NSArray *)sortedArrayUsingComparator:(NSComparator)comparator
{
    return [self sortedArrayWithOptions:0 usingComparator:comparator];
}

- (NSArray *)sortedArrayUsingFunction:(NSComparisonFunction)function context:(void *)context
{
    if (function == NULL)
        __CFRaiseNil(self, _cmd, "function");
    return [self sortedArrayWithOptions:0
                        usingComparator:^NSComparisonResult(id first, id second) {
                          return function(first, second, context);
                        }];
}

/* The merge sort asks only one question for each two runs that are in order, so a sorted array
   needs no hint and the one it gives is empty. */
- (NSData *)sortedArrayHint
{
    return __CFAutoreleaseNew(CFDataCreate(kCFAllocatorSystemDefault, NULL, 0), self, _cmd);
}

- (NSArray *)sortedArrayUsingFunction:(NSComparisonFunction)function
                              context:(void *)context
                                 hint:(NSData *)hint
{
    (void)hint;
    return [self sortedArrayUsingFunction:function context:context];
}

/* `- (NSComparisonResult)compare:(id)other`, or one with another name. */
static NSComparator comparatorOf(id receiver, SEL selector, SEL comparison)
{
    NSComparator comparator;

    if (comparison == NULL)
        __CFRaiseNil(receiver, selector, "selector");
    comparator = [^NSComparisonResult(id first, id second) {
      return ((NSComparisonResult(*)(id, SEL, id))objc_msgSend)(first, comparison, second);
    } copy];
    if (comparator == NULL)
        __CFRaiseNoMemory(receiver, selector, 1);
    return [comparator autorelease];
}

- (NSArray *)sortedArrayUsingSelector:(SEL)comparison
{
    return [self sortedArrayWithOptions:0 usingComparator:comparatorOf(self, _cmd, comparison)];
}

#pragma mark Text

- (NSString *)componentsJoinedByString:(NSString *)separator
{
    CFMutableStringRef const text = (CFMutableStringRef)__CFAutoreleaseNew(
        CFStringCreateMutable(kCFAllocatorSystemDefault, 0), self, _cmd);
    BOOL first = YES;

    for (id object in self) {
        CFStringRef const part = (CFStringRef)[object description];

        if (!first && separator != nil)
            CFStringAppend(text, (CFStringRef)separator);
        if (part != NULL)
            CFStringAppend(text, part);
        first = NO;
    }
    return __CFAutoreleaseNew(CFStringCreateCopy(kCFAllocatorSystemDefault, text), self, _cmd);
}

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
    return __CFDescribeList(self, [self count], CFSTR("("), CFSTR(")"), locale, level);
}

#pragma mark Keys

- (id)valueForKey:(NSString *)key
{
    NSMutableArray *const values =
        [[[NSMutableArray alloc] initWithCapacity:[self count]] autorelease];

    for (id object in self) {
        id const value = [object valueForKey:key];
        [values addObject:value == nil ? (id)kCFNull : value];
    }
    return [[values copy] autorelease];
}

- (void)setValue:(id)value forKey:(NSString *)key
{
    for (id object in self)
        [object setValue:value forKey:key];
}

@end

#pragma mark NSMutableArray

@implementation NSMutableArray

+ (id)arrayWithCapacity:(NSUInteger)capacity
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
    __CFRaiseAbstract(self, _cmd, "NSMutableArray");
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    (void)index;
    __CFRaiseAbstract(self, _cmd, "NSMutableArray");
}

- (void)addObject:(id)object
{
    [self insertObject:object atIndex:[self count]];
}

- (void)removeLastObject
{
    NSUInteger const count = [self count];

    if (count > 0)
        [self removeObjectAtIndex:count - 1];
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    (void)index;
    (void)object;
    __CFRaiseAbstract(self, _cmd, "NSMutableArray");
}

#pragma mark Adding and replacing

- (void)addObjectsFromArray:(NSArray *)other
{
    /* The text names this class for a hidden one too (measured). */
    if (other != nil && ![other isKindOfClass:[NSArray class]])
        __CFRaise(
            CFSTR("NSInvalidArgumentException"),
            CFSTR("*** -[NSMutableArray addObjectsFromArray:]: array argument is not an NSArray"));

    NSUInteger const count = [other count];
    CF_OBJECT_LIST(objects, count);

    [other getObjects:objects range:NSMakeRange(0, count)];
    if (count > 0)
        [self replaceObjectsInRange:NSMakeRange([self count], 0) withObjects:objects count:count];
}

- (void)setObject:(id)object atIndexedSubscript:(NSUInteger)index
{
    [self setObject:object atIndex:index];
}

- (void)setObject:(id)object atIndex:(NSUInteger)index
{
    if (object == nil)
        __CFRaiseNil(self, _cmd, "object");
    if (index == [self count])
        [self addObject:object];
    else
        [self replaceObjectAtIndex:index withObject:object];
}

- (void)exchangeObjectAtIndex:(NSUInteger)first withObjectAtIndex:(NSUInteger)second
{
    id const objects[] = {[self objectAtIndex:first], [self objectAtIndex:second]};

    __CFKeepObjects(objects, 2);
    [self replaceObjectAtIndex:first withObject:objects[1]];
    [self replaceObjectAtIndex:second withObject:objects[0]];
}

- (void)replaceObjectsInRange:(NSRange)range withObjects:(id *)objects count:(NSUInteger)count
{
    NSUInteger const common = range.length < count ? range.length : count;

    __CFCheckRange(self, _cmd, range, [self count]);
    __CFCheckObjects(self, _cmd, objects, count);
    /* An object that goes may be further on in the list. */
    __CFKeepObjects(objects, count);
    for (NSUInteger i = 0; i < common; i++)
        [self replaceObjectAtIndex:range.location + i withObject:objects[i]];
    for (NSUInteger i = range.length; i > common; i--)
        [self removeObjectAtIndex:range.location + i - 1];
    for (NSUInteger i = common; i < count; i++)
        [self insertObject:objects[i] atIndex:range.location + i];
}

- (void)replaceObjectsInRange:(NSRange)range
         withObjectsFromArray:(NSArray *)other
                        range:(NSRange)otherRange
{
    __CFCheckRange(self, _cmd, otherRange, [other count]);
    CF_OBJECT_LIST(objects, otherRange.length);

    [other getObjects:objects range:otherRange];
    [self replaceObjectsInRange:range withObjects:objects count:otherRange.length];
}

- (void)replaceObjectsInRange:(NSRange)range withObjectsFromArray:(NSArray *)other
{
    [self replaceObjectsInRange:range
           withObjectsFromArray:other
                          range:NSMakeRange(0, [other count])];
}

- (void)setArray:(NSArray *)other
{
    if (other != self)
        [self replaceObjectsInRange:NSMakeRange(0, [self count]) withObjectsFromArray:other];
}

#pragma mark Removing

- (void)removeAllObjects
{
    for (NSUInteger count = [self count]; count > 0; count--)
        [self removeLastObject];
}

- (void)removeObjectsInRange:(NSRange)range
{
    __CFCheckRange(self, _cmd, range, [self count]);
    for (NSUInteger i = range.length; i > 0; i--)
        [self removeObjectAtIndex:range.location + i - 1];
}

/* Removes the objects of the range that fail the test, which is asked about each once, from the
   last to the first. Where the storage allows it is one pass. */
- (void)__keepObjects:(BOOL (^)(id object))test inRange:(NSRange)range
{
    __CFCheckRange(self, @selector(removeObjectsInRange:), range, [self count]);
    for (NSUInteger i = NSMaxRange(range); i > range.location; i--) {
        if (!test([self objectAtIndex:i - 1]))
            [self removeObjectAtIndex:i - 1];
    }
}

- (void)removeObject:(id)object
{
    [self removeObject:object inRange:NSMakeRange(0, [self count])];
}

- (void)removeObject:(id)object inRange:(NSRange)range
{
    if (object == nil)
        return;
    /* The array may hold the last reference to the object that it is asked to remove. */
    [[object retain] autorelease];
    [self
        __keepObjects:^BOOL(id candidate) {
          return !__CFObjectsEqual(object, candidate);
        }
              inRange:range];
}

- (void)removeObjectIdenticalTo:(id)object
{
    [self removeObjectIdenticalTo:object inRange:NSMakeRange(0, [self count])];
}

- (void)removeObjectIdenticalTo:(id)object inRange:(NSRange)range
{
    [self
        __keepObjects:^BOOL(id candidate) {
          return object != candidate;
        }
              inRange:range];
}

- (void)removeObjectsInArray:(NSArray *)other
{
    /* The set makes it one pass; for a few objects it costs more than it saves. */
    NSArray *const few = [other count] > 8 ? nil : [[other copy] autorelease];
    NSSet *const many = few == nil ? [NSSet setWithArray:other] : nil;

    if ([other count] > 0)
        [self
            __keepObjects:^BOOL(id candidate) {
              return !(few != nil ? [few containsObject:candidate]
                                  : [many containsObject:candidate]);
            }
                  inRange:NSMakeRange(0, [self count])];
}

- (void)removeObjectsFromIndices:(NSUInteger *)indices numIndices:(NSUInteger)count
{
    NSUInteger const objects = [self count];
    __attribute__((cleanup(__CFFreeObjectList))) id *const gone =
        __CFAllocateObjectList(self, _cmd, objects == 0 ? 1 : objects);
    __block NSUInteger next = objects;

    memset(gone, 0, objects * sizeof(id));
    for (NSUInteger i = 0; i < count; i++) {
        if (indices[i] >= objects)
            __CFRaiseIndex(self, _cmd, indices[i], objects);
        gone[indices[i]] = self;
    }
    /* It asks for each object once, from the last to the first. */
    if (count > 0)
        [self
            __keepObjects:^BOOL(id candidate) {
              (void)candidate;
              return gone[--next] == nil;
            }
                  inRange:NSMakeRange(0, objects)];
}

#pragma mark Sorting

- (void)sortWithOptions:(NSSortOptions)options usingComparator:(NSComparator)comparator
{
    NSUInteger const count = [self count];
    CF_OBJECT_LIST(objects, count);

    [self getObjects:objects range:NSMakeRange(0, count)];
    __CFKeepObjects(objects, count);
    __CFSortObjects(self, _cmd, objects, count, options, comparator, NULL);
    [self replaceObjectsInRange:NSMakeRange(0, count) withObjects:objects count:count];
}

- (void)sortUsingComparator:(NSComparator)comparator
{
    [self sortWithOptions:0 usingComparator:comparator];
}

- (void)sortUsingFunction:(NSComparisonFunction)function context:(void *)context
{
    if (function == NULL)
        __CFRaiseNil(self, _cmd, "function");
    [self sortWithOptions:0
          usingComparator:^NSComparisonResult(id first, id second) {
            return function(first, second, context);
          }];
}

- (void)sortUsingSelector:(SEL)comparison
{
    [self sortWithOptions:0 usingComparator:comparatorOf(self, _cmd, comparison)];
}

@end

#pragma mark None

@implementation __NSArray0

CF_ALLOC_GIVES(placeholder)

CF_STATIC_LIFECYCLE

- (NSUInteger)count
{
    return 0;
}

- (id)objectAtIndex:(NSUInteger)index
{
    __CFRaiseIndex(self, _cmd, index, 0);
}

- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)state
                                  objects:(id *)buffer
                                    count:(NSUInteger)length
{
    (void)state;
    (void)buffer;
    (void)length;
    return 0;
}

- (NSEnumerator *)objectEnumerator
{
    return __CFEmptyEnumerator();
}

- (NSEnumerator *)reverseObjectEnumerator
{
    return __CFEmptyEnumerator();
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return self;
}

@end

#pragma mark One

@implementation __NSSingleObjectArrayI

CF_ALLOC_GIVES(placeholder)

- (void)dealloc
{
    [_object release];
    [super dealloc];
}

- (NSUInteger)count
{
    return 1;
}

- (id)objectAtIndex:(NSUInteger)index
{
    if (index != 0)
        __CFRaiseIndex(self, _cmd, index, 1);
    return _object;
}

- (id const *)__contiguousObjects
{
    return &_object;
}

- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)state
                                  objects:(id *)buffer
                                    count:(NSUInteger)length
{
    (void)buffer;
    (void)length;
    return __CFEnumerateList(&_object, 1, NULL, state);
}

- (NSEnumerator *)objectEnumerator
{
    return __CFSingleObjectEnumerator(_object);
}

- (NSEnumerator *)reverseObjectEnumerator
{
    return __CFSingleObjectEnumerator(_object);
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end

#pragma mark Several

@implementation __NSArrayI

CF_ALLOC_GIVES(placeholder)

- (void)dealloc
{
    for (NSUInteger i = 0; i < _count; i++)
        [_objects[i] release];
    [super dealloc];
}

- (NSUInteger)count
{
    return _count;
}

- (id)objectAtIndex:(NSUInteger)index
{
    if (index >= _count)
        __CFRaiseIndex(self, _cmd, index, _count);
    return _objects[index];
}

- (id)objectAtIndexedSubscript:(NSUInteger)index
{
    if (index >= _count)
        __CFRaiseIndex(self, _cmd, index, _count);
    return _objects[index];
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    __CFCheckRange(self, _cmd, range, _count);
    if (range.length > 0)
        memcpy(objects, _objects + range.location, range.length * sizeof(id));
}

- (id const *)__contiguousObjects
{
    return _objects;
}

- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)state
                                  objects:(id *)buffer
                                    count:(NSUInteger)length
{
    (void)buffer;
    (void)length;
    return __CFEnumerateList(_objects, _count, NULL, state);
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end

#pragma mark CoreFoundation's storage

/* Every change of the storage, which raises and changes nothing if there is no memory. */
static void replace(id self, SEL selector, NSRange range, id const *objects, NSUInteger count)
{
    __CFCheckCapacity(self, selector, [self count] - range.length + count);
    if (!_CFArrayTryReplaceValues((CFMutableArrayRef)self,
                                  CFRangeMake((CFIndex)range.location, (CFIndex)range.length),
                                  (const void **)objects, (CFIndex)count))
        __CFRaiseNoMemory(self, selector, [self count] - range.length + count);
}

/* Puts the objects into a new array, or gives it up. */
static id addAll(id array, SEL selector, id const *objects, NSUInteger count)
{
    if (count > 0 && !_CFArrayTryReplaceValues((CFMutableArrayRef)array, CFRangeMake(0, 0),
                                               (const void **)objects, (CFIndex)count)) {
        [array autorelease];
        __CFRaiseNoMemory(array, selector, count);
    }
    return array;
}

@implementation __NSArrayM

CF_ALLOC_GIVES(mutablePlaceholder)

#define CHECK_MUTABLE
#include "NSArrayStorage.inc"
#undef CHECK_MUTABLE

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return createArray(self, _cmd, [self __contiguousObjects], [self count]);
}

@end

/* An array that a CF function made. */
@implementation __NSCFArray

CF_ALLOC_GIVES(mutablePlaceholder)

#define CHECK_MUTABLE                                                                              \
    do {                                                                                           \
        if (!_CFArrayIsMutable((CFArrayRef)self))                                                  \
            __CFRaiseImmutable(self, _cmd);                                                        \
    } while (0)
#include "NSArrayStorage.inc"
#undef CHECK_MUTABLE

/* The values need not be objects: then only the callbacks of the array know what they are. */

- (NSUInteger)indexOfObject:(id)object
{
    CFIndex index;

    if (_CFArrayHoldsObjects((CFArrayRef)self))
        return [super indexOfObject:object];
    index = CFArrayGetFirstIndexOfValue((CFArrayRef)self, CFRangeMake(0, (CFIndex)[self count]),
                                        object);
    return index == kCFNotFound ? NSNotFound : (NSUInteger)index;
}

- (NSUInteger)indexOfObject:(id)object inRange:(NSRange)range
{
    CFIndex index;

    if (_CFArrayHoldsObjects((CFArrayRef)self))
        return [super indexOfObject:object inRange:range];
    __CFCheckRange(self, _cmd, range, [self count]);
    index = CFArrayGetFirstIndexOfValue(
        (CFArrayRef)self, CFRangeMake((CFIndex)range.location, (CFIndex)range.length), object);
    return index == kCFNotFound ? NSNotFound : (NSUInteger)index;
}

- (void)removeObject:(id)object inRange:(NSRange)range
{
    if (_CFArrayHoldsObjects((CFArrayRef)self))
        [super removeObject:object inRange:range];
    else
        [self
            __keepObjects:^BOOL(id candidate) {
              return !_CFArrayValuesAreEqual((CFArrayRef)self, object, candidate);
            }
                  inRange:range];
}

- (NSString *)descriptionWithLocale:(id)locale indent:(NSUInteger)level
{
    if (_CFArrayHoldsObjects((CFArrayRef)self))
        return [super descriptionWithLocale:locale indent:level];
    return __CFAutoreleaseNew(CFCopyDescription(self), self, _cmd);
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    /* The callbacks of the array go with it, and nothing in an immutable one can change. */
    if (!_CFArrayIsMutable((CFArrayRef)self))
        return [self retain];
    if (!_CFArrayHoldsObjects((CFArrayRef)self)) {
        id const copy = (id)CFArrayCreateCopy(kCFAllocatorSystemDefault, (CFArrayRef)self);

        if (copy == nil)
            __CFRaiseNoMemory(self, _cmd, [self count]);
        return copy;
    }
    return createArray(self, _cmd, [self __contiguousObjects], [self count]);
}

@end

#pragma mark What +alloc gives

@implementation __NSPlaceholderArray

CF_STATIC_LIFECYCLE

- (id)init
{
    return self == (id)&placeholder ? __NSArray0__ : createMutable(self, _cmd, 0);
}

- (id)initWithCapacity:(NSUInteger)capacity
{
    __CFCheckCapacity(self, _cmd, capacity);
    return self == (id)&placeholder ? __NSArray0__
                                    : createMutable(self, _cmd, likelyCapacity(capacity));
}

- (id)initWithObjects:(id const *)objects count:(NSUInteger)count
{
    id array;

    __CFCheckObjects(self, _cmd, objects, count);
    if (self == (id)&placeholder)
        return createArray(self, _cmd, objects, count);
    array = createMutable(self, _cmd, count);
    return addAll(array, _cmd, objects, count);
}

- (id)initWithArray:(NSArray *)other copyItems:(BOOL)copy
{
    if (copy || self != (id)&placeholder)
        return [super initWithArray:other copyItems:copy];
    return cannotChange(other) ? [other retain] : createArrayFrom(self, _cmd, other);
}

@end
