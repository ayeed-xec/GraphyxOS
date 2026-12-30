/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSSet and NSMutableSet. The public classes implement everything on the primitives; the hidden
 * ones have the storage (ADR-490, ADR-491, ADR-496).
 */

#include "CFCollections.h"

#define TABLE(set) ((CFBasicHashRef)(set))

__attribute__((visibility("hidden")))
@interface __NSSingleObjectSetI : NSSet {
  @package
    id _object;
}
@end

__attribute__((visibility("hidden")))
@interface __NSSetI : NSSet
@end

__attribute__((visibility("hidden")))
@interface __NSSetM : NSMutableSet
@end

__attribute__((visibility("hidden"), objc_nonlazy_class))
@interface __NSPlaceholderSet : NSMutableSet
@end

CF_STATIC_OBJECT(placeholder, "__NSPlaceholderSet");
CF_STATIC_OBJECT(mutablePlaceholder, "__NSPlaceholderSet");

#pragma mark Making sets

/* A set that can change, with room for `capacity` objects. */
static id createMutable(id receiver, SEL selector, NSUInteger capacity)
{
    CFMutableSetRef set;

    __CFCheckCapacity(receiver, selector, capacity);
    set = CFSetCreateMutable(kCFAllocatorSystemDefault, 0, &kCFTypeSetCallBacks);
    if (set != NULL && capacity > 0 && !CFBasicHashTryReserve(TABLE(set), (CFIndex)capacity)) {
        CFRelease(set);
        set = NULL;
    }
    if (set == NULL)
        __CFRaiseNoMemory(receiver, selector, capacity);
    return __CFAsObjectOf(set, [__NSSetM class]);
}

static id freeze(id set)
{
    CFBasicHashMakeImmutable(TABLE(set));
    return __CFAsObjectOf(set, [__NSSetI class]);
}

/* One for the process, which keeps the reference that it is made with. */
static id emptySet(void)
{
    static dispatch_once_t once;
    static id empty;

    dispatch_once(&once, ^{
      empty = freeze(createMutable([NSSet class], @selector(set), 0));
    });
    return [empty retain];
}

static id createSingle(id receiver, SEL selector, id object)
{
    __NSSingleObjectSetI *const set = class_createInstance([__NSSingleObjectSetI class], 0);

    if (set == nil)
        __CFRaiseNoMemory(receiver, selector, 1);
    set->_object = [object retain];
    return set;
}

static void fill(id set, SEL selector, id const *objects, NSUInteger count)
{
    @try {
        for (NSUInteger i = 0; i < count; i++) {
            if (!CFBasicHashTryAddValue(TABLE(set), (uintptr_t)objects[i], (uintptr_t)objects[i]))
                __CFRaiseNoMemory(set, selector, count);
        }
    }
    @catch (id exception) {
        [set release];
        @throw;
    }
}

/* Of the class that the count of different objects asks for. */
static id createSet(id receiver, SEL selector, id const *objects, NSUInteger count)
{
    id set;

    if (count == 0)
        return emptySet();
    if (count == 1)
        return createSingle(receiver, selector, objects[0]);
    set = createMutable(receiver, selector, count);
    fill(set, selector, objects, count);
    if ([set count] == 1) {
        [set release];
        return createSingle(receiver, selector, objects[0]);
    }
    return freeze(set);
}

static id createSetFrom(id self, SEL _cmd, NSSet *other)
{
    NSUInteger const count = [other count];
    CF_OBJECT_LIST(objects, count);

    [other getObjects:objects];
    return createSet(self, _cmd, objects, count);
}

/* The same table in one step, if it is not much larger than its objects. */
static CFBasicHashRef copyTable(id self, SEL _cmd)
{
    CFBasicHashRef const table = TABLE(self);
    CFBasicHashRef copy;

    if (CFBasicHashGetNumBuckets(table) > 4 * CFBasicHashGetCount(table) + 16)
        return NULL;
    copy = CFBasicHashCreateCopy(kCFAllocatorSystemDefault, table);
    if (copy == NULL)
        __CFRaiseNoMemory(self, _cmd, [self count]);
    _CFRuntimeSetInstanceTypeIDAndIsa(copy, _kCFRuntimeIDCFSet);
    return copy;
}

static BOOL cannotChange(NSSet *set)
{
    Class const class = object_getClass(set);

    return class == [__NSSetI class] || class == [__NSSingleObjectSetI class];
}

#pragma mark NSSet

@implementation NSSet

+ (id)allocWithZone:(struct _NSZone *)zone
{
    if (self == [NSSet class])
        return (id)&placeholder;
    if (self == [NSMutableSet class])
        return (id)&mutablePlaceholder;
    return [super allocWithZone:zone];
}

+ (id)set
{
    return [[[self alloc] init] autorelease];
}

+ (id)setWithObject:(id)object
{
    return [[[self alloc] initWithObjects:&object count:1] autorelease];
}

+ (id)setWithObjects:(id const *)objects count:(NSUInteger)count
{
    return [[[self alloc] initWithObjects:objects count:count] autorelease];
}

+ (id)setWithObjects:(id)first, ...
{
    __attribute__((cleanup(__CFFreeArguments))) __CFArgumentList list = {NULL, 0, 0};
    va_list arguments;

    va_start(arguments, first);
    __CFCollectArguments(&list, self, _cmd, first, arguments);
    va_end(arguments);
    return [[[self alloc] initWithObjects:list.objects count:list.count] autorelease];
}

+ (id)setWithSet:(NSSet *)other
{
    return [[[self alloc] initWithSet:other copyItems:NO] autorelease];
}

+ (id)setWithArray:(NSArray *)array
{
    return [[[self alloc] initWithArray:array] autorelease];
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

- (id)initWithObjects:(id)first, ...
{
    __attribute__((cleanup(__CFFreeArguments))) __CFArgumentList list = {NULL, 0, 0};
    va_list arguments;

    va_start(arguments, first);
    __CFCollectArguments(&list, self, _cmd, first, arguments);
    va_end(arguments);
    return [self initWithObjects:list.objects count:list.count];
}

- (id)initWithArray:(NSArray *)array
{
    NSUInteger const count = [array count];
    CF_OBJECT_LIST(objects, count);

    [array getObjects:objects range:NSMakeRange(0, count)];
    return [self initWithObjects:objects count:count];
}

- (id)initWithSet:(NSSet *)other
{
    return [self initWithSet:other copyItems:NO];
}

- (id)initWithSet:(NSSet *)other copyItems:(BOOL)copy
{
    NSUInteger const count = [other count];
    CF_OBJECT_LIST(objects, count);
    NSUInteger copied = 0;

    [other getObjects:objects];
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
    __CFRaiseAbstract(self, _cmd, "NSSet");
}

- (id)member:(id)object
{
    (void)object;
    __CFRaiseAbstract(self, _cmd, "NSSet");
}

- (NSEnumerator *)objectEnumerator
{
    __CFRaiseAbstract(self, _cmd, "NSSet");
}

#pragma mark Objects

- (BOOL)containsObject:(id)object
{
    return [self member:object] != nil;
}

- (NSUInteger)countForObject:(id)object
{
    return [self containsObject:object] ? 1 : 0;
}

- (BOOL)__getValue:(id *)value forObj:(id)object
{
    id const member = [self member:object];

    if (member != nil && value != NULL)
        *value = member;
    return member != nil;
}

- (id)anyObject
{
    for (id object in self)
        return object;
    return nil;
}

- (void)getObjects:(id *)objects
{
    __CFCopyOut(self, objects, [self count]);
}

- (NSArray *)allObjects
{
    NSUInteger const count = [self count];
    CF_OBJECT_LIST(objects, count);

    [self getObjects:objects];
    return [NSArray arrayWithObjects:objects count:count];
}

#pragma mark Enumeration

- (unsigned long const *)__mutations
{
    return NULL;
}

- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)state
                                  objects:(id *)buffer
                                    count:(NSUInteger)length
{
    NSUInteger filled = 0;
    NSEnumerator *objects;
    id object;

    /* The pool of the loop's caller has the enumerator, extra[1] only its address. */
    if (state->state == 0) {
        state->extra[1] = (unsigned long)[self objectEnumerator];
        state->mutationsPtr = &state->extra[0];
        state->state = 1;
    }
    state->extra[0] = [self count];
    state->itemsPtr = buffer;
    objects = (NSEnumerator *)state->extra[1];
    while (filled < length && (object = [objects nextObject]) != nil)
        buffer[filled++] = object;
    return filled;
}

- (void)__applyValues:(void (*)(const void *, void *))applier context:(void *)context
{
    [self enumerateObjectsUsingBlock:^(id object, BOOL *stop) {
      (void)stop;
      applier(object, context);
    }];
}

- (void)enumerateObjectsUsingBlock:(void (^)(id, BOOL *))block
{
    [self enumerateObjectsWithOptions:0 usingBlock:block];
}

- (void)enumerateObjectsWithOptions:(NSEnumerationOptions)options
                         usingBlock:(void (^)(id, BOOL *))block
{
    BOOL stop = NO;

    /* Whether a program's subclass can answer several threads is not known. */
    (void)options;
    if (block == NULL)
        __CFRaiseNil(self, _cmd, "block");
    for (id object in self) {
        block(object, &stop);
        if (stop)
            return;
    }
}

- (NSSet *)objectsPassingTest:(BOOL (^)(id, BOOL *))predicate
{
    return [self objectsWithOptions:0 passingTest:predicate];
}

- (NSSet *)objectsWithOptions:(NSEnumerationOptions)options
                  passingTest:(BOOL (^)(id, BOOL *))predicate
{
    NSMutableSet *const passed = [[[NSMutableSet alloc] init] autorelease];

    if (predicate == NULL)
        __CFRaiseNil(self, _cmd, "predicate");
    [self enumerateObjectsWithOptions:options
                           usingBlock:^(id object, BOOL *stop) {
                             if (predicate(object, stop)) {
                                 @synchronized(passed) {
                                     [passed addObject:object];
                                 }
                             }
                           }];
    return [[passed copy] autorelease];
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

- (BOOL)isEqual:(id)other
{
    return other == self ||
           ([other isKindOfClass:[NSSet class]] && [self isEqualToSet:(NSSet *)other]);
}

- (NSUInteger)hash
{
    return [self count];
}

- (BOOL)isEqualToSet:(NSSet *)other
{
    return other == self ||
           (other != nil && [other count] == [self count] && [self isSubsetOfSet:other]);
}

- (BOOL)isSubsetOfSet:(NSSet *)other
{
    if ([self count] > [other count])
        return NO;
    for (id object in self) {
        if (![other containsObject:object])
            return NO;
    }
    return YES;
}

- (BOOL)intersectsSet:(NSSet *)other
{
    BOOL const smaller = [self count] <= [other count];
    NSSet *const few = smaller ? self : other;
    NSSet *const many = smaller ? other : self;

    for (id object in few) {
        if ([many containsObject:object])
            return YES;
    }
    return NO;
}

- (CFTypeID)_cfTypeID
{
    return _kCFRuntimeIDCFSet;
}

#pragma mark Other sets

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return createSetFrom(self, _cmd, self);
}

- (id)mutableCopyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return [[NSMutableSet alloc] initWithSet:self copyItems:NO];
}

static NSSet *setByAdding(NSSet *self, SEL _cmd, id<NSFastEnumeration> others, NSUInteger more)
{
    NSUInteger const count = [self count];

    __CFCheckCapacity(self, _cmd, more);
    CF_OBJECT_LIST(objects, count + more);
    [self getObjects:objects];
    __CFCopyOut(others, objects + count, more);
    return [createSet(self, _cmd, objects, count + more) autorelease];
}

- (NSSet *)setByAddingObject:(id)object
{
    NSUInteger const count = [self count];

    if (object == nil)
        __CFRaiseNil(self, _cmd, "object");
    CF_OBJECT_LIST(objects, count + 1);
    [self getObjects:objects];
    objects[count] = object;
    return [createSet(self, _cmd, objects, count + 1) autorelease];
}

- (NSSet *)setByAddingObjectsFromSet:(NSSet *)other
{
    return setByAdding(self, _cmd, other, [other count]);
}

- (NSSet *)setByAddingObjectsFromArray:(NSArray *)other
{
    return setByAdding(self, _cmd, other, [other count]);
}

#pragma mark Text

- (NSString *)description
{
    return [self descriptionWithLocale:nil];
}

- (NSString *)descriptionWithLocale:(id)locale
{
    return __CFDescribeList(self, [self count], CFSTR("{("), CFSTR(")}"), locale, 0);
}

#pragma mark Keys

- (id)valueForKey:(NSString *)key
{
    NSMutableSet *const values = [[[NSMutableSet alloc] init] autorelease];

    /* An object without a value is left out, which is documented; an array has NSNull there. */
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

#pragma mark NSMutableSet

@implementation NSMutableSet

+ (id)setWithCapacity:(NSUInteger)capacity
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

- (void)addObject:(id)object
{
    (void)object;
    __CFRaiseAbstract(self, _cmd, "NSMutableSet");
}

- (void)removeObject:(id)object
{
    (void)object;
    __CFRaiseAbstract(self, _cmd, "NSMutableSet");
}

#pragma mark Changes

/* What the CF functions do: Replace makes no member, Set exchanges an equal one. */

- (void)replaceObject:(id)object
{
    if ([self containsObject:object])
        [self setObject:object];
}

- (void)setObject:(id)object
{
    id const member = [self member:object];

    if (member != nil && member != object)
        [self removeObject:member];
    if (member != object)
        [self addObject:object];
}

- (void)addObjectsFromArray:(NSArray *)array
{
    for (id object in array)
        [self addObject:object];
}

- (void)unionSet:(NSSet *)other
{
    if (other == self)
        return;
    for (id object in other)
        [self addObject:object];
}

- (void)minusSet:(NSSet *)other
{
    if (other == self) {
        [self removeAllObjects];
        return;
    }
    for (id object in other)
        [self removeObject:object];
}

- (void)intersectSet:(NSSet *)other
{
    NSUInteger const count = [self count];
    CF_OBJECT_LIST(objects, count);

    if (other == self)
        return;
    [self getObjects:objects];
    for (NSUInteger i = 0; i < count; i++) {
        if (![other containsObject:objects[i]])
            [self removeObject:objects[i]];
    }
}

- (void)setSet:(NSSet *)other
{
    if (other == self)
        return;
    /* `other` may have its last reference in this set. */
    [[other retain] autorelease];
    [self removeAllObjects];
    [self unionSet:other];
}

- (void)removeAllObjects
{
    NSUInteger const count = [self count];
    CF_OBJECT_LIST(objects, count);

    [self getObjects:objects];
    for (NSUInteger i = 0; i < count; i++)
        [self removeObject:objects[i]];
}

@end

#pragma mark One

@implementation __NSSingleObjectSetI

- (void)dealloc
{
    [_object release];
    [super dealloc];
}

- (NSUInteger)count
{
    return 1;
}

- (id)member:(id)object
{
    return object != nil && __CFObjectsEqual(_object, object) ? _object : nil;
}

- (NSEnumerator *)objectEnumerator
{
    return __CFSingleObjectEnumerator(_object);
}

- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)state
                                  objects:(id *)buffer
                                    count:(NSUInteger)length
{
    (void)buffer;
    (void)length;
    return __CFEnumerateList(&_object, 1, NULL, state);
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end

#pragma mark None and several

@implementation __NSSetI

#include "NSSetStorage.inc"

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return [self retain];
}

- (id)mutableCopyWithZone:(struct _NSZone *)zone
{
    CFBasicHashRef const table = copyTable(self, _cmd);

    if (table == NULL)
        return [super mutableCopyWithZone:zone];
    return __CFAsObjectOf(table, [__NSSetM class]);
}

@end

#pragma mark Several that can change

@implementation __NSSetM

#include "NSSetStorage.inc"

- (void)addObject:(id)object
{
    if (object == nil)
        __CFRaiseNil(self, _cmd, "object");
    if (!CFBasicHashTryAddValue(TABLE(self), (uintptr_t)object, (uintptr_t)object))
        __CFRaiseNoMemory(self, _cmd, [self count] + 1);
}

- (void)removeObject:(id)object
{
    if (object == nil)
        __CFRaiseNil(self, _cmd, "object");
    CFBasicHashRemoveValue(TABLE(self), (uintptr_t)object);
}

- (void)removeAllObjects
{
    CFBasicHashRemoveAllValues(TABLE(self));
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    CFBasicHashRef const table = [self count] < 2 ? NULL : copyTable(self, _cmd);

    (void)zone;
    return table == NULL ? createSetFrom(self, _cmd, self) : freeze((id)table);
}

- (id)mutableCopyWithZone:(struct _NSZone *)zone
{
    CFBasicHashRef const table = copyTable(self, _cmd);

    if (table == NULL)
        return [super mutableCopyWithZone:zone];
    return __CFAsObjectOf(table, [__NSSetM class]);
}

@end

#pragma mark A set that a CF function made

static BOOL holdsObjects(id self)
{
    return __CFBasicHashGetCallbacks(self).equateKeys ==
           (Boolean(*)(uintptr_t, uintptr_t))kCFTypeSetCallBacks.equal;
}

@implementation __NSCFSet

#include "NSSetStorage.inc"

static void checkMutable(id self, SEL selector)
{
    if (!CFBasicHashIsMutable(TABLE(self)))
        __CFRaiseImmutable(self, selector);
}

- (void)addObject:(id)object
{
    checkMutable(self, _cmd);
    if (object == nil)
        __CFRaiseNil(self, _cmd, "object");
    if (!CFBasicHashTryAddValue(TABLE(self), (uintptr_t)object, (uintptr_t)object))
        __CFRaiseNoMemory(self, _cmd, [self count] + 1);
}

- (void)removeObject:(id)object
{
    checkMutable(self, _cmd);
    if (object == nil)
        __CFRaiseNil(self, _cmd, "object");
    CFBasicHashRemoveValue(TABLE(self), (uintptr_t)object);
}

- (void)removeAllObjects
{
    checkMutable(self, _cmd);
    CFBasicHashRemoveAllValues(TABLE(self));
}

- (BOOL)isEqual:(id)other
{
    if (holdsObjects(self))
        return [super isEqual:other];
    return other != nil && _CFNonObjCEqual(self, other);
}

- (NSString *)description
{
    if (holdsObjects(self))
        return [super description];
    return (NSString *)CFAutorelease(CFCopyDescription(self));
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    if (!CFBasicHashIsMutable(TABLE(self)))
        return [self retain];
    if (!holdsObjects(self))
        return (id)CFSetCreateCopy(kCFAllocatorSystemDefault, (CFSetRef)self);
    return createSetFrom(self, _cmd, self);
}

- (id)mutableCopyWithZone:(struct _NSZone *)zone
{
    if (holdsObjects(self))
        return [super mutableCopyWithZone:zone];
    return (id)CFSetCreateMutableCopy(kCFAllocatorSystemDefault, 0, (CFSetRef)self);
}

@end

#pragma mark What +alloc gives

@implementation __NSPlaceholderSet

CF_STATIC_LIFECYCLE

- (id)init
{
    return self == (id)&placeholder ? emptySet() : createMutable(self, _cmd, 0);
}

- (id)initWithCapacity:(NSUInteger)capacity
{
    NSUInteger const most = 1 << 16;

    /* A capacity is only a hint, so a large one is not taken at its word. */
    __CFCheckCapacity(self, _cmd, capacity);
    return self == (id)&placeholder ? emptySet()
                                    : createMutable(self, _cmd, capacity < most ? capacity : most);
}

- (id)initWithObjects:(id const *)objects count:(NSUInteger)count
{
    id set;

    __CFCheckObjects(self, _cmd, objects, count);
    if (self == (id)&placeholder)
        return createSet(self, _cmd, objects, count);
    set = createMutable(self, _cmd, count);
    fill(set, _cmd, objects, count);
    return set;
}

- (id)initWithSet:(NSSet *)other copyItems:(BOOL)copy
{
    if (copy || self != (id)&placeholder)
        return [super initWithSet:other copyItems:copy];
    return cannotChange(other) ? [other retain] : createSetFrom(self, _cmd, other);
}

@end
