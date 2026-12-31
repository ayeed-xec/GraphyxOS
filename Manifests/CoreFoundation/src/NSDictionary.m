/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSDictionary and NSMutableDictionary. The public classes implement everything on the
 * primitives; the hidden ones have the storage (ADR-490, ADR-491, ADR-496).
 */

#include "CFCollections.h"

#define TABLE(dictionary) ((CFBasicHashRef)(dictionary))

__attribute__((visibility("hidden"), objc_nonlazy_class))
@interface __NSDictionary0 : NSDictionary
@end

__attribute__((visibility("hidden")))
@interface __NSSingleEntryDictionaryI : NSDictionary {
  @package
    id _key, _object;
}
@end

__attribute__((visibility("hidden")))
@interface __NSDictionaryI : NSDictionary
@end

__attribute__((visibility("hidden")))
@interface __NSDictionaryM : NSMutableDictionary
@end

__attribute__((visibility("hidden"), objc_nonlazy_class))
@interface __NSPlaceholderDictionary : NSMutableDictionary
@end

__attribute__((visibility("hidden")))
@interface __NSDictionaryObjectEnumerator : NSEnumerator {
  @package
    NSDictionary *_dictionary;
    NSEnumerator *_keys;
}
@end

CF_STATIC_OBJECT(emptyDictionary, "__NSDictionary0");
CF_STATIC_OBJECT(placeholder, "__NSPlaceholderDictionary");
CF_STATIC_OBJECT(mutablePlaceholder, "__NSPlaceholderDictionary");

/* CFInternal.h has this name for CoreFoundation's own functions. */
id const __NSDictionary0__ = (id)&emptyDictionary;

#pragma mark Making dictionaries

/* Gives the key as the table keeps it. */
static uintptr_t copyKey(uintptr_t key)
{
    return (uintptr_t)[(id)key copyWithZone:NULL];
}

static uintptr_t retainKey(uintptr_t key)
{
    return (uintptr_t)[(id)key retain];
}

/* A dictionary that can change, with room for `capacity` entries. */
static id createMutable(id receiver, SEL selector, NSUInteger capacity)
{
    CFMutableDictionaryRef dictionary;

    __CFCheckCapacity(receiver, selector, capacity);
    dictionary =
        CFDictionaryCreateMutable(kCFAllocatorSystemDefault, 0, &kCFTypeDictionaryKeyCallBacks,
                                  &kCFTypeDictionaryValueCallBacks);
    if (dictionary != NULL && capacity > 0 &&
        !CFBasicHashTryReserve(TABLE(dictionary), (CFIndex)capacity)) {
        CFRelease(dictionary);
        dictionary = NULL;
    }
    if (dictionary == NULL)
        __CFRaiseNoMemory(receiver, selector, capacity);
    return __CFAsObjectOf(dictionary, [__NSDictionaryM class]);
}

static id freeze(id dictionary)
{
    CFBasicHashMakeImmutable(TABLE(dictionary));
    return __CFAsObjectOf(dictionary, [__NSDictionaryI class]);
}

static id createSingle(id receiver, SEL selector, id object, id key,
                       uintptr_t (*makeKey)(uintptr_t))
{
    __NSSingleEntryDictionaryI *const dictionary =
        class_createInstance([__NSSingleEntryDictionaryI class], 0);

    if (dictionary == nil)
        __CFRaiseNoMemory(receiver, selector, 1);
    @try {
        dictionary->_key = (id)makeKey((uintptr_t)key);
    }
    @catch (id exception) {
        [dictionary release];
        @throw;
    }
    dictionary->_object = [object retain];
    return dictionary;
}

/* Of the class that the count asks for. A key that is there twice keeps its first object. */
static id createDictionary(id receiver, SEL selector, id const *objects, id const *keys,
                           NSUInteger count, uintptr_t (*makeKey)(uintptr_t))
{
    id dictionary, single = nil;

    if (count == 0)
        return __NSDictionary0__;
    if (count == 1)
        return createSingle(receiver, selector, objects[0], keys[0], makeKey);
    dictionary = createMutable(receiver, selector, count);
    @try {
        for (NSUInteger i = 0; i < count; i++) {
            if (!CFBasicHashTrySetValue(TABLE(dictionary), (uintptr_t)keys[i],
                                        (uintptr_t)objects[i], makeKey, false))
                __CFRaiseNoMemory(receiver, selector, count);
        }
        if ([dictionary count] == 1) {
            id key, object;

            [dictionary getObjects:&object andKeys:&key count:1];
            single = createSingle(receiver, selector, object, key, retainKey);
        }
    }
    @catch (id exception) {
        [dictionary release];
        @throw;
    }
    if (single != nil) {
        [dictionary release];
        return single;
    }
    return freeze(dictionary);
}

/* The entries of any dictionary, whose keys were copied when they went into it. */
static id createDictionaryFrom(id self, SEL _cmd, NSDictionary *other)
{
    NSUInteger const count = [other count];
    CF_OBJECT_LIST(objects, count);
    CF_OBJECT_LIST(keys, count);

    [other getObjects:objects andKeys:keys count:count];
    __CFCheckObjects(self, _cmd, keys, count);
    __CFCheckObjects(self, _cmd, objects, count);
    return createDictionary(self, _cmd, objects, keys, count, retainKey);
}

static id createMutableFrom(id self, SEL _cmd, NSDictionary *other)
{
    NSUInteger const count = [other count];
    CF_OBJECT_LIST(objects, count);
    CF_OBJECT_LIST(keys, count);
    id dictionary;

    [other getObjects:objects andKeys:keys count:count];
    __CFCheckObjects(self, _cmd, keys, count);
    __CFCheckObjects(self, _cmd, objects, count);
    dictionary = createMutable(self, _cmd, count);
    @try {
        for (NSUInteger i = 0; i < count; i++) {
            if (!CFBasicHashTrySetValue(TABLE(dictionary), (uintptr_t)keys[i],
                                        (uintptr_t)objects[i], retainKey, false))
                __CFRaiseNoMemory(self, _cmd, count);
        }
    }
    @catch (id exception) {
        [dictionary release];
        @throw;
    }
    return dictionary;
}

/* The same table in one step, if it is not much larger than its entries. */
static CFBasicHashRef copyTable(id self, SEL _cmd)
{
    CFBasicHashRef const table = TABLE(self);
    CFBasicHashRef copy;

    if (CFBasicHashGetNumBuckets(table) > 4 * CFBasicHashGetCount(table) + 16)
        return NULL;
    copy = CFBasicHashCreateCopy(kCFAllocatorSystemDefault, table);
    if (copy == NULL)
        __CFRaiseNoMemory(self, _cmd, [self count]);
    _CFRuntimeSetInstanceTypeIDAndIsa(copy, _kCFRuntimeIDCFDictionary);
    return copy;
}

static BOOL cannotChange(NSDictionary *dictionary)
{
    Class const class = object_getClass(dictionary);

    return class == [__NSDictionaryI class] || class == [__NSSingleEntryDictionaryI class] ||
           class == [__NSDictionary0 class];
}

#pragma mark Tables that a CF function made

static BOOL holdsObjects(id self)
{
    CFBasicHashCallbacks const callBacks = __CFBasicHashGetCallbacks(self);

    return callBacks.equateKeys ==
               (Boolean(*)(uintptr_t, uintptr_t))kCFTypeDictionaryKeyCallBacks.equal &&
           callBacks.equateValues ==
               (Boolean(*)(uintptr_t, uintptr_t))kCFTypeDictionaryValueCallBacks.equal;
}

static BOOL sameCallbacks(id first, id second)
{
    CFBasicHashCallbacks const mine = __CFBasicHashGetCallbacks(first);
    CFBasicHashCallbacks const theirs = __CFBasicHashGetCallbacks(second);

    return mine.equateKeys == theirs.equateKeys && mine.equateValues == theirs.equateValues &&
           mine.hashKey == theirs.hashKey;
}

/* Whether one of the two has values that need not be objects: only callbacks know what they are. */
static BOOL holdOther(NSDictionary *first, NSDictionary *second)
{
    Class const made = [__NSCFDictionary class];

    return (object_getClass(first) == made && !holdsObjects(first)) ||
           (object_getClass(second) == made && !holdsObjects(second));
}

/* Such a table is equal only to one with the same callbacks. */
static BOOL sameTables(id first, id second)
{
    Class const made = [__NSCFDictionary class];

    return object_getClass(first) == made && object_getClass(second) == made &&
           sameCallbacks(first, second) && _CFNonObjCEqual(first, second);
}

#pragma mark NSDictionary

@implementation NSDictionary

+ (id)allocWithZone:(struct _NSZone *)zone
{
    if (self == [NSDictionary class])
        return (id)&placeholder;
    if (self == [NSMutableDictionary class])
        return (id)&mutablePlaceholder;
    return [super allocWithZone:zone];
}

+ (id)dictionary
{
    return [[[self alloc] init] autorelease];
}

+ (id)dictionaryWithObject:(id)object forKey:(id)key
{
    return [[[self alloc] initWithObjects:&object forKeys:&key count:1] autorelease];
}

+ (id)dictionaryWithObjects:(id const *)objects forKeys:(id const *)keys count:(NSUInteger)count
{
    return [[[self alloc] initWithObjects:objects forKeys:keys count:count] autorelease];
}

+ (id)dictionaryWithObjects:(NSArray *)objects forKeys:(NSArray *)keys
{
    return [[[self alloc] initWithObjects:objects forKeys:keys] autorelease];
}

+ (id)dictionaryWithDictionary:(NSDictionary *)other
{
    return [[[self alloc] initWithDictionary:other copyItems:NO] autorelease];
}

/* Object, key, object, key, nil: the lists for the initializer. */
static void splitPairs(__CFArgumentList *list, __CFArgumentList *keys, id receiver, SEL selector)
{
    NSUInteger const count = list->count / 2;

    if (list->count % 2 != 0)
        __CFRaiseWrongClass(receiver, selector,
                            "second object of each pair must be non-nil.  Or, did you forget to "
                            "nil-terminate your parameter list?");
    if (count == 0)
        return;
    keys->objects = malloc(count * sizeof(id));
    if (keys->objects == NULL)
        __CFRaiseNoMemory(receiver, selector, count);
    for (NSUInteger i = 0; i < count; i++) {
        keys->objects[i] = list->objects[2 * i + 1];
        list->objects[i] = list->objects[2 * i];
    }
    list->count = keys->count = count;
}

+ (id)dictionaryWithObjectsAndKeys:(id)first, ...
{
    __attribute__((cleanup(__CFFreeArguments))) __CFArgumentList list = {NULL, 0, 0};
    __attribute__((cleanup(__CFFreeArguments))) __CFArgumentList keys = {NULL, 0, 0};
    va_list arguments;

    va_start(arguments, first);
    __CFCollectArguments(&list, self, _cmd, first, arguments);
    va_end(arguments);
    splitPairs(&list, &keys, self, _cmd);
    return [[[self alloc] initWithObjects:list.objects forKeys:keys.objects
                                    count:list.count] autorelease];
}

/* Any object can be a key set; what the documentation promises for it is only less memory. */
+ (id)sharedKeySetForKeys:(NSArray *)keys
{
    return [NSSet setWithArray:keys];
}

- (id)init
{
    return self;
}

- (id)initWithObjects:(id const *)objects forKeys:(id const *)keys count:(NSUInteger)count
{
    (void)objects;
    (void)keys;
    (void)count;
    __CFRaiseNotConcrete([self autorelease], _cmd);
}

- (id)initWithObjectsAndKeys:(id)first, ...
{
    __attribute__((cleanup(__CFFreeArguments))) __CFArgumentList list = {NULL, 0, 0};
    __attribute__((cleanup(__CFFreeArguments))) __CFArgumentList keys = {NULL, 0, 0};
    va_list arguments;

    va_start(arguments, first);
    __CFCollectArguments(&list, self, _cmd, first, arguments);
    va_end(arguments);
    splitPairs(&list, &keys, self, _cmd);
    return [self initWithObjects:list.objects forKeys:keys.objects count:list.count];
}

- (id)initWithObjects:(NSArray *)objects forKeys:(NSArray *)keys
{
    NSUInteger const count = [objects count];

    if ([keys count] != count)
        __CFRaise(CFSTR("NSInvalidArgumentException"),
                  CFSTR("*** -[%s %s]: count of objects (%lu) differs from count of keys (%lu)"),
                  "NSDictionary", sel_getName(_cmd), (unsigned long)count,
                  (unsigned long)[keys count]);
    CF_OBJECT_LIST(objectList, count);
    CF_OBJECT_LIST(keyList, count);
    [objects getObjects:objectList range:NSMakeRange(0, count)];
    [keys getObjects:keyList range:NSMakeRange(0, count)];
    return [self initWithObjects:objectList forKeys:keyList count:count];
}

- (id)initWithDictionary:(NSDictionary *)other
{
    return [self initWithDictionary:other copyItems:NO];
}

- (id)initWithDictionary:(NSDictionary *)other copyItems:(BOOL)copy
{
    NSUInteger const count = [other count];
    CF_OBJECT_LIST(objects, count);
    CF_OBJECT_LIST(keys, count);
    NSUInteger copied = 0;

    [other getObjects:objects andKeys:keys count:count];
    if (!copy)
        return [self initWithObjects:objects forKeys:keys count:count];
    @try {
        for (; copied < count; copied++)
            objects[copied] = [objects[copied] copyWithZone:NULL];
        self = [self initWithObjects:objects forKeys:keys count:count];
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
    __CFRaiseAbstract(self, _cmd, "NSDictionary");
}

- (id)objectForKey:(id)key
{
    (void)key;
    __CFRaiseAbstract(self, _cmd, "NSDictionary");
}

- (NSEnumerator *)keyEnumerator
{
    __CFRaiseAbstract(self, _cmd, "NSDictionary");
}

#pragma mark Entries

- (id)objectForKeyedSubscript:(id)key
{
    return [self objectForKey:key];
}

- (NSUInteger)countForKey:(id)key
{
    return [self objectForKey:key] == nil ? 0 : 1;
}

- (NSUInteger)countForObject:(id)object
{
    NSUInteger count = 0;

    for (id key in self) {
        if (__CFObjectsEqual(object, [self objectForKey:key]))
            count++;
    }
    return count;
}

- (BOOL)containsKey:(id)key
{
    return [self objectForKey:key] != nil;
}

- (BOOL)containsObject:(id)object
{
    return [self countForObject:object] > 0;
}

- (BOOL)__getValue:(id *)value forKey:(id)key
{
    id const object = [self objectForKey:key];

    if (object != nil && value != NULL)
        *value = object;
    return object != nil;
}

- (BOOL)__getKey:(id *)actual forKey:(id)key
{
    if ([self objectForKey:key] == nil)
        return NO;
    if (actual == NULL)
        return YES;
    for (id candidate in self) {
        if (__CFObjectsEqual(key, candidate)) {
            *actual = candidate;
            return YES;
        }
    }
    return NO;
}

- (void)getObjects:(id *)objects andKeys:(id *)keys
{
    [self getObjects:objects andKeys:keys count:[self count]];
}

- (void)getObjects:(id *)objects andKeys:(id *)keys count:(NSUInteger)count
{
    NSUInteger i = 0;

    if (count == 0)
        return;
    for (id key in self) {
        if (keys != NULL)
            keys[i] = key;
        if (objects != NULL)
            objects[i] = [self objectForKey:key];
        if (++i == count)
            return;
    }
    /* A subclass can have fewer than its -count says. */
    for (; i < count; i++) {
        if (keys != NULL)
            keys[i] = nil;
        if (objects != NULL)
            objects[i] = nil;
    }
}

- (NSArray *)allKeys
{
    NSUInteger const count = [self count];
    CF_OBJECT_LIST(keys, count);

    [self getObjects:NULL andKeys:keys count:count];
    return [NSArray arrayWithObjects:keys count:count];
}

- (NSArray *)allValues
{
    NSUInteger const count = [self count];
    CF_OBJECT_LIST(objects, count);

    [self getObjects:objects andKeys:NULL count:count];
    return [NSArray arrayWithObjects:objects count:count];
}

- (NSArray *)allKeysForObject:(id)object
{
    NSMutableArray *const keys = [NSMutableArray array];

    [self enumerateKeysAndObjectsUsingBlock:^(id key, id candidate, BOOL *stop) {
      (void)stop;
      if (__CFObjectsEqual(object, candidate))
          [keys addObject:key];
    }];
    return [[keys copy] autorelease];
}

- (NSArray *)objectsForKeys:(NSArray *)keys notFoundMarker:(id)marker
{
    NSUInteger const count = [keys count];
    CF_OBJECT_LIST(objects, count);

    if (marker == nil)
        __CFRaiseNil(self, _cmd, "marker");
    [keys getObjects:objects range:NSMakeRange(0, count)];
    for (NSUInteger i = 0; i < count; i++) {
        id const object = [self objectForKey:objects[i]];
        objects[i] = object == nil ? marker : object;
    }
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
    NSEnumerator *keys;
    id key;

    /* The pool of the loop's caller has the enumerator, extra[1] only its address. */
    if (state->state == 0) {
        state->extra[1] = (unsigned long)[self keyEnumerator];
        state->mutationsPtr = &state->extra[0];
        state->state = 1;
    }
    state->extra[0] = [self count];
    state->itemsPtr = buffer;
    keys = (NSEnumerator *)state->extra[1];
    while (filled < length && (key = [keys nextObject]) != nil)
        buffer[filled++] = key;
    return filled;
}

- (NSEnumerator *)objectEnumerator
{
    NSEnumerator *const keys = [self keyEnumerator];
    __NSDictionaryObjectEnumerator *const enumerator =
        __CFAllocateObject([__NSDictionaryObjectEnumerator class], self, _cmd);

    enumerator->_dictionary = [self retain];
    enumerator->_keys = [keys retain];
    return [enumerator autorelease];
}

- (void)__apply:(void (*)(const void *, const void *, void *))applier context:(void *)context
{
    [self enumerateKeysAndObjectsUsingBlock:^(id key, id object, BOOL *stop) {
      (void)stop;
      applier(key, object, context);
    }];
}

- (void)enumerateKeysAndObjectsUsingBlock:(void (^)(id, id, BOOL *))block
{
    [self enumerateKeysAndObjectsWithOptions:0 usingBlock:block];
}

- (void)enumerateKeysAndObjectsWithOptions:(NSEnumerationOptions)options
                                usingBlock:(void (^)(id, id, BOOL *))block
{
    BOOL stop = NO;

    /* Whether a program's subclass can answer several threads is not known. */
    (void)options;
    if (block == NULL)
        __CFRaiseNil(self, _cmd, "block");
    for (id key in self) {
        block(key, [self objectForKey:key], &stop);
        if (stop)
            return;
    }
}

- (NSSet *)keysOfEntriesPassingTest:(BOOL (^)(id, id, BOOL *))predicate
{
    return [self keysOfEntriesWithOptions:0 passingTest:predicate];
}

- (NSSet *)keysOfEntriesWithOptions:(NSEnumerationOptions)options
                        passingTest:(BOOL (^)(id, id, BOOL *))predicate
{
    NSMutableSet *const keys = [[[NSMutableSet alloc] init] autorelease];

    if (predicate == NULL)
        __CFRaiseNil(self, _cmd, "predicate");
    [self enumerateKeysAndObjectsWithOptions:options
                                  usingBlock:^(id key, id object, BOOL *stop) {
                                    if (predicate(key, object, stop)) {
                                        @synchronized(keys) {
                                            [keys addObject:key];
                                        }
                                    }
                                  }];
    return [[keys copy] autorelease];
}

#pragma mark Sorting

- (NSArray *)keysSortedByValueWithOptions:(NSSortOptions)options
                          usingComparator:(NSComparator)comparator
{
    NSUInteger const count = [self count];
    CF_OBJECT_LIST(objects, count);
    CF_OBJECT_LIST(keys, count);
    CF_OBJECT_LIST(order, count);
    id *const objectList = objects, *const orderList = order;
    unsigned long const *const mutations = [self __mutations];
    unsigned long const start = __CFMutationCount(mutations);

    if (comparator == NULL)
        __CFRaiseNil(self, _cmd, "comparator");
    [self getObjects:objects andKeys:keys count:count];
    if (mutations == NULL) {
        __CFKeepObjects(objects, count);
        __CFKeepObjects(keys, count);
    }
    for (NSUInteger i = 0; i < count; i++)
        ((CFIndex *)orderList)[i] = (CFIndex)i;
    if (!_CFTrySortValues((CFIndex *)orderList, (CFIndex)count, options,
                          ^CFComparisonResult(CFIndex first, CFIndex second) {
                            NSComparisonResult const result =
                                comparator(objectList[first], objectList[second]);

                            if (__CFMutationCount(mutations) != start)
                                __CFRaiseMutated(self);
                            return result;
                          }))
        __CFRaiseNoMemory(self, _cmd, count);
    for (NSUInteger i = 0; i < count; i++)
        orderList[i] = keys[((CFIndex *)orderList)[i]];
    return [NSArray arrayWithObjects:orderList count:count];
}

- (NSArray *)keysSortedByValueUsingComparator:(NSComparator)comparator
{
    return [self keysSortedByValueWithOptions:0 usingComparator:comparator];
}

- (NSArray *)keysSortedByValueUsingSelector:(SEL)comparison
{
    if (comparison == NULL)
        __CFRaiseNil(self, _cmd, "selector");
    return [self keysSortedByValueWithOptions:0
                              usingComparator:^NSComparisonResult(id first, id second) {
                                return ((NSComparisonResult(*)(id, SEL, id))objc_msgSend)(
                                    first, comparison, second);
                              }];
}

#pragma mark Comparison

- (BOOL)isEqual:(id)other
{
    return other == self || ([other isKindOfClass:[NSDictionary class]] &&
                             [self isEqualToDictionary:(NSDictionary *)other]);
}

- (NSUInteger)hash
{
    return [self count];
}

- (BOOL)isEqualToDictionary:(NSDictionary *)other
{
    __block BOOL equal = YES;

    if (other == self)
        return YES;
    if (other == nil || [other count] != [self count])
        return NO;
    if (holdOther(self, other))
        return sameTables(self, other);
    [self enumerateKeysAndObjectsUsingBlock:^(id key, id object, BOOL *stop) {
      id const theirs = [other objectForKey:key];

      if (theirs == nil || !__CFObjectsEqual(object, theirs)) {
          equal = NO;
          *stop = YES;
      }
    }];
    return equal;
}

- (CFTypeID)_cfTypeID
{
    return _kCFRuntimeIDCFDictionary;
}

#pragma mark Copies

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return createDictionaryFrom(self, _cmd, self);
}

- (id)mutableCopyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return [[NSMutableDictionary alloc] initWithDictionary:self copyItems:NO];
}

- (id)_cfMutableCopy
{
    return [self mutableCopyWithZone:NULL];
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
    NSUInteger const count = [self count];
    CF_OBJECT_LIST(keys, count);
    CFMutableStringRef const text = (CFMutableStringRef)__CFAutoreleaseNew(
        CFStringCreateMutable(kCFAllocatorSystemDefault, 0), self, _cmd);
    BOOL allStrings = YES;

    [self getObjects:NULL andKeys:keys count:count];
    /* The text of an object can be made by any code. */
    __CFKeepObjects(keys, count);
    for (NSUInteger i = 0; i < count && allStrings; i++)
        allStrings = CFGetTypeID(keys[i]) == _kCFRuntimeIDCFString;
    if (allStrings)
        __CFSortObjects(
            self, _cmd, keys, count, NSSortStable,
            ^NSComparisonResult(id first, id second) {
              return CFStringCompare((CFStringRef)first, (CFStringRef)second, 0);
            },
            NULL);
    __CFAppendIndent(text, level);
    CFStringAppend(text, CFSTR("{\n"));
    for (NSUInteger i = 0; i < count; i++) {
        __CFAppendIndent(text, level + 1);
        __CFAppendObject(text, keys[i], locale, level + 1);
        CFStringAppend(text, CFSTR(" = "));
        __CFAppendObject(text, [[[self objectForKey:keys[i]] retain] autorelease], locale,
                         level + 1);
        CFStringAppend(text, CFSTR(";\n"));
    }
    __CFAppendIndent(text, level);
    CFStringAppend(text, CFSTR("}"));
    return (NSString *)text;
}

#pragma mark Keys

- (id)valueForKey:(NSString *)key
{
    if (key != nil && CFStringHasPrefix((CFStringRef)key, CFSTR("@"))) {
        CFRange const rest = CFRangeMake(1, CFStringGetLength((CFStringRef)key) - 1);

        return [super
            valueForKey:__CFAutoreleaseNew(CFStringCreateWithSubstring(kCFAllocatorSystemDefault,
                                                                       (CFStringRef)key, rest),
                                           self, _cmd)];
    }
    return [self objectForKey:key];
}

@end

#pragma mark NSMutableDictionary

@implementation NSMutableDictionary

+ (id)dictionaryWithCapacity:(NSUInteger)capacity
{
    return [[[self alloc] initWithCapacity:capacity] autorelease];
}

+ (id)dictionaryWithSharedKeySet:(id)keySet
{
    if (![keySet isKindOfClass:[NSSet class]])
        __CFRaiseWrongClass(self, _cmd, "the argument is not from +sharedKeySetForKeys:");
    return [self dictionaryWithCapacity:[(NSSet *)keySet count]];
}

- (id)initWithCapacity:(NSUInteger)capacity
{
    __CFCheckCapacity(self, _cmd, capacity);
    /* Not self: a subclass may have an -init that calls this. */
    return [super init];
}

- (id)initWithObjects:(id const *)objects forKeys:(id const *)keys count:(NSUInteger)count
{
    __CFCheckObjects(self, _cmd, objects, count);
    __CFCheckObjects(self, _cmd, keys, count);
    self = [self init];
    for (NSUInteger i = 0; self != nil && i < count; i++) {
        if ([self objectForKey:keys[i]] == nil)
            [self setObject:objects[i] forKey:keys[i]];
    }
    return self;
}

#pragma mark Primitives

- (void)setObject:(id)object forKey:(id)key
{
    (void)object;
    (void)key;
    __CFRaiseAbstract(self, _cmd, "NSMutableDictionary");
}

- (void)removeObjectForKey:(id)key
{
    (void)key;
    __CFRaiseAbstract(self, _cmd, "NSMutableDictionary");
}

#pragma mark Changes

- (void)setObject:(id)object forKeyedSubscript:(id)key
{
    if (key == nil)
        __CFRaiseNil(self, _cmd, "key");
    if (object == nil)
        [self removeObjectForKey:key];
    else
        [self setObject:object forKey:key];
}

- (void)setValue:(id)value forKey:(NSString *)key
{
    [self setObject:value forKeyedSubscript:key];
}

/* What the CF functions do: Add leaves an entry that is there, Replace makes none. */

- (void)__addObject:(id)object forKey:(id)key
{
    if ([self objectForKey:key] == nil)
        [self setObject:object forKey:key];
}

- (void)__setObject:(id)object forKey:(id)key
{
    [self setObject:object forKey:key];
}

- (void)replaceObject:(id)object forKey:(id)key
{
    if ([self objectForKey:key] != nil)
        [self setObject:object forKey:key];
}

- (void)addEntriesFromDictionary:(NSDictionary *)other
{
    if (other == self)
        return;
    [other enumerateKeysAndObjectsUsingBlock:^(id key, id object, BOOL *stop) {
      (void)stop;
      [self setObject:object forKey:key];
    }];
}

- (void)setDictionary:(NSDictionary *)other
{
    if (other == self)
        return;
    /* `other` may have its last reference in this dictionary. */
    [[other retain] autorelease];
    [self removeAllObjects];
    [self addEntriesFromDictionary:other];
}

- (void)removeAllObjects
{
    NSUInteger const count = [self count];
    CF_OBJECT_LIST(keys, count);

    [self getObjects:NULL andKeys:keys count:count];
    __CFKeepObjects(keys, count);
    for (NSUInteger i = 0; i < count; i++)
        [self removeObjectForKey:keys[i]];
}

- (void)removeObjectsForKeys:(NSArray *)keys
{
    for (id key in keys)
        [self removeObjectForKey:key];
}

@end

#pragma mark None

@implementation __NSDictionary0

CF_ALLOC_GIVES(placeholder)

CF_STATIC_LIFECYCLE

- (NSUInteger)count
{
    return 0;
}

- (id)objectForKey:(id)key
{
    (void)key;
    return nil;
}

- (NSEnumerator *)keyEnumerator
{
    return __CFEmptyEnumerator();
}

- (NSEnumerator *)objectEnumerator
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

@implementation __NSSingleEntryDictionaryI

CF_ALLOC_GIVES(placeholder)

- (void)dealloc
{
    [_key release];
    [_object release];
    [super dealloc];
}

- (NSUInteger)count
{
    return 1;
}

- (id)objectForKey:(id)key
{
    return key != nil && __CFObjectsEqual(_key, key) ? _object : nil;
}

- (NSEnumerator *)keyEnumerator
{
    return __CFSingleObjectEnumerator(_key);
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
    return __CFEnumerateList(&_key, 1, NULL, state);
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end

#pragma mark Several

@implementation __NSDictionaryI

CF_ALLOC_GIVES(placeholder)

#include "NSDictionaryStorage.inc"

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
    return __CFAsObjectOf(table, [__NSDictionaryM class]);
}

@end

#pragma mark Several that can change

static void checkEntry(id receiver, SEL selector, id object, id key)
{
    if (key == nil)
        __CFRaiseNil(receiver, selector, "key");
    if (object == nil)
        __CFRaise(CFSTR("NSInvalidArgumentException"),
                  CFSTR("*** -[%s %s]: object cannot be nil (key: %@)"),
                  object_getClassName(receiver), sel_getName(selector), key);
}

static void setEntry(id self, SEL selector, id object, id key, uintptr_t (*makeKey)(uintptr_t),
                     BOOL replace)
{
    checkEntry(self, selector, object, key);
    if (!CFBasicHashTrySetValue(TABLE(self), (uintptr_t)key, (uintptr_t)object, makeKey, replace))
        __CFRaiseNoMemory(self, selector, [self count] + 1);
}

@implementation __NSDictionaryM

CF_ALLOC_GIVES(mutablePlaceholder)

#include "NSDictionaryStorage.inc"

- (void)setObject:(id)object forKey:(id)key
{
    setEntry(self, _cmd, object, key, copyKey, YES);
}

- (void)__setObject:(id)object forKey:(id)key
{
    setEntry(self, _cmd, object, key, retainKey, YES);
}

- (void)__addObject:(id)object forKey:(id)key
{
    setEntry(self, _cmd, object, key, retainKey, NO);
}

- (void)removeObjectForKey:(id)key
{
    if (key == nil)
        __CFRaiseNil(self, _cmd, "key");
    CFBasicHashRemoveValue(TABLE(self), (uintptr_t)key);
}

- (void)removeAllObjects
{
    CFBasicHashRemoveAllValues(TABLE(self));
}

- (void)setDictionary:(NSDictionary *)other
{
    if (other == self)
        return;
    /* The old entries go with it, when the new ones are in their place. */
    id const entries = createMutableFrom(self, _cmd, other);
    CFBasicHashExchangeContents(TABLE(self), TABLE(entries));
    [entries release];
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    CFBasicHashRef const table = [self count] < 2 ? NULL : copyTable(self, _cmd);

    (void)zone;
    return table == NULL ? createDictionaryFrom(self, _cmd, self) : freeze((id)table);
}

- (id)mutableCopyWithZone:(struct _NSZone *)zone
{
    CFBasicHashRef const table = copyTable(self, _cmd);

    if (table == NULL)
        return [super mutableCopyWithZone:zone];
    return __CFAsObjectOf(table, [__NSDictionaryM class]);
}

@end

#pragma mark A dictionary that a CF function made

/* Whether the dictionary releases its keys, so that it can be given a copy. */
static BOOL ownsKeys(id self)
{
    return __CFBasicHashGetCallbacks(self).releaseKey ==
           (void (*)(CFAllocatorRef, uintptr_t))kCFTypeDictionaryKeyCallBacks.release;
}

@implementation __NSCFDictionary

CF_ALLOC_GIVES(mutablePlaceholder)

#include "NSDictionaryStorage.inc"

static void checkMutable(id self, SEL selector)
{
    if (!CFBasicHashIsMutable(TABLE(self)))
        __CFRaiseImmutable(self, selector);
}

/* The callbacks say what becomes of the key and the object. */

- (void)setObject:(id)object forKey:(id)key
{
    checkMutable(self, _cmd);
    if (holdsObjects(self) && ownsKeys(self))
        setEntry(self, _cmd, object, key, copyKey, YES);
    else
        CFBasicHashSetValue(TABLE(self), (uintptr_t)key, (uintptr_t)object);
}

- (void)removeObjectForKey:(id)key
{
    checkMutable(self, _cmd);
    if (key == nil)
        __CFRaiseNil(self, _cmd, "key");
    CFBasicHashRemoveValue(TABLE(self), (uintptr_t)key);
}

- (void)removeAllObjects
{
    checkMutable(self, _cmd);
    CFBasicHashRemoveAllValues(TABLE(self));
}

- (NSString *)descriptionWithLocale:(id)locale indent:(NSUInteger)level
{
    if (holdsObjects(self))
        return [super descriptionWithLocale:locale indent:level];
    return __CFAutoreleaseNew(CFCopyDescription(self), self, _cmd);
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    if (!CFBasicHashIsMutable(TABLE(self)))
        return [self retain];
    if (!holdsObjects(self))
        return __CFCheckNew(
            CFDictionaryCreateCopy(kCFAllocatorSystemDefault, (CFDictionaryRef)self), self, _cmd);
    return createDictionaryFrom(self, _cmd, self);
}

- (id)mutableCopyWithZone:(struct _NSZone *)zone
{
    if (holdsObjects(self))
        return [super mutableCopyWithZone:zone];
    return __CFCheckNew(
        CFDictionaryCreateMutableCopy(kCFAllocatorSystemDefault, 0, (CFDictionaryRef)self), self,
        _cmd);
}

@end

#pragma mark Its objects

@implementation __NSDictionaryObjectEnumerator

- (id)nextObject
{
    id const key = [_keys nextObject];

    if (key == nil) {
        [_keys release];
        _keys = nil;
        [_dictionary autorelease];
        _dictionary = nil;
        return nil;
    }
    return [_dictionary objectForKey:key];
}

- (void)dealloc
{
    [_keys release];
    [_dictionary release];
    [super dealloc];
}

@end

#pragma mark What +alloc gives

@implementation __NSPlaceholderDictionary

CF_STATIC_LIFECYCLE

- (id)init
{
    return self == (id)&placeholder ? __NSDictionary0__ : createMutable(self, _cmd, 0);
}

- (id)initWithCapacity:(NSUInteger)capacity
{
    NSUInteger const most = 1 << 16;

    /* A capacity is only a hint, so a large one is not taken at its word. */
    __CFCheckCapacity(self, _cmd, capacity);
    return self == (id)&placeholder ? __NSDictionary0__
                                    : createMutable(self, _cmd, capacity < most ? capacity : most);
}

- (id)initWithObjects:(id const *)objects forKeys:(id const *)keys count:(NSUInteger)count
{
    id dictionary;

    __CFCheckObjects(self, _cmd, objects, count);
    if (keys == NULL && count > 0)
        __CFRaiseNil(self, _cmd, "keys");
    for (NSUInteger i = 0; i < count; i++) {
        if (keys[i] == nil)
            __CFRaise(CFSTR("NSInvalidArgumentException"),
                      CFSTR("*** -[%s %s]: attempt to insert nil key from keys[%lu]"),
                      object_getClassName(self), sel_getName(_cmd), (unsigned long)i);
    }
    if (self == (id)&placeholder)
        return createDictionary(self, _cmd, objects, keys, count, copyKey);
    dictionary = createMutable(self, _cmd, count);
    @try {
        for (NSUInteger i = 0; i < count; i++)
            setEntry(dictionary, _cmd, objects[i], keys[i], copyKey, NO);
    }
    @catch (id exception) {
        [dictionary release];
        @throw;
    }
    return dictionary;
}

- (id)initWithDictionary:(NSDictionary *)other copyItems:(BOOL)copy
{
    if (copy)
        return [super initWithDictionary:other copyItems:YES];
    /* The keys of a dictionary were copied when they went into it, and a CFDictionary can have keys
       without a copy method. */
    if (self != (id)&placeholder)
        return createMutableFrom(self, _cmd, other);
    return cannotChange(other) ? [other retain] : createDictionaryFrom(self, _cmd, other);
}

@end
