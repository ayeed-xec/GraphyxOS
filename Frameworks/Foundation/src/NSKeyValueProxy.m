
/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#import "NSKeyValueProxy.h"
#import "FoundationPrivate.h"

#include <objc/message.h>
#include <objc/runtime.h>
#include <stdlib.h>
#include <string.h>

#pragma mark Shared helpers

static SEL kv_accessor(id object, const char *prefix, const char *key, BOOL capitalize,
                       const char *suffix)
{
    SEL sel = kv_c_selector(prefix, key, capitalize, suffix);

    return sel != NULL && [object respondsToSelector:sel] ? sel : NULL;
}

static SEL kv_replace_bulk_selector(const char *key)
{
    char *first = kv_c_name("replace", key, YES, "AtIndexes:with");
    char *second = kv_c_name("", key, YES, ":");
    SEL sel = NULL;

    if (first != NULL && second != NULL) {
        size_t firstLength = strlen(first);
        size_t secondLength = strlen(second);
        char *name = malloc(firstLength + secondLength + 1);

        if (name != NULL) {
            memcpy(name, first, firstLength);
            memcpy(name + firstLength, second, secondLength + 1);
            sel = sel_registerName(name);
            free(name);
        }
    }
    free(first);
    free(second);
    return sel;
}

static NSUInteger kv_send_count(id object, SEL selector)
{
    return ((NSUInteger(*)(id, SEL))objc_msgSend)(object, selector);
}

static id kv_send_object(id object, SEL selector)
{
    return ((id(*)(id, SEL))objc_msgSend)(object, selector);
}

static id kv_send_object_arg(id object, SEL selector, id argument)
{
    return ((id(*)(id, SEL, id))objc_msgSend)(object, selector, argument);
}

static void kv_send_object_arg_void(id object, SEL selector, id argument)
{
    ((void (*)(id, SEL, id))objc_msgSend)(object, selector, argument);
}

static NSUInteger kv_send_object_index(id object, SEL selector, id argument)
{
    return ((NSUInteger(*)(id, SEL, id))objc_msgSend)(object, selector, argument);
}

static id kv_send_index(id object, SEL selector, NSUInteger index)
{
    return ((id(*)(id, SEL, NSUInteger))objc_msgSend)(object, selector, index);
}

static void kv_send_index_void(id object, SEL selector, NSUInteger index)
{
    ((void (*)(id, SEL, NSUInteger))objc_msgSend)(object, selector, index);
}

static void kv_send_get_range(id object, SEL selector, id *objects, NSRange range)
{
    ((void (*)(id, SEL, id *, NSRange))objc_msgSend)(object, selector, objects, range);
}

static id kv_send_indexes(id object, SEL selector, NSIndexSet *indexes)
{
    return ((id(*)(id, SEL, id))objc_msgSend)(object, selector, indexes);
}

static void kv_send_indexes_void(id object, SEL selector, NSIndexSet *indexes)
{
    ((void (*)(id, SEL, id))objc_msgSend)(object, selector, indexes);
}

static void kv_send_insert(id object, SEL selector, id argument, NSUInteger index)
{
    ((void (*)(id, SEL, id, NSUInteger))objc_msgSend)(object, selector, argument, index);
}

static void kv_send_objects_indexes(id object, SEL selector, NSArray *objects, NSIndexSet *indexes)
{
    ((void (*)(id, SEL, id, id))objc_msgSend)(object, selector, objects, indexes);
}

static void kv_send_replace(id object, SEL selector, NSUInteger index, id argument)
{
    ((void (*)(id, SEL, NSUInteger, id))objc_msgSend)(object, selector, index, argument);
}

static void kv_send_replace_bulk(id object, SEL selector, NSIndexSet *indexes, NSArray *objects)
{
    ((void (*)(id, SEL, id, id))objc_msgSend)(object, selector, indexes, objects);
}

static void kv_raise_count_mismatch(const char *classDesc, NSString *selectorName,
                                    NSUInteger objectsCount, NSUInteger indexesCount)
{
    _NSRaise(NSInvalidArgumentException,
             @"*** -[%s %@]: count of array (%lu) differs from count of index set (%lu)", classDesc,
             selectorName, (unsigned long)objectsCount, (unsigned long)indexesCount);
}

static void kv_raise_index_beyond(const char *classDesc, NSString *selectorName, NSUInteger index,
                                  NSUInteger count)
{
    _NSRaise(NSRangeException, @"*** -[%s %@]: index %lu beyond bounds [0 .. %ld]", classDesc,
             selectorName, (unsigned long)index, (long)count - 1);
}

static void kv_raise_indexes_beyond(const char *classDesc, NSString *selectorName,
                                    NSUInteger lastIndex, NSUInteger count)
{
    _NSRaise(NSRangeException, @"*** -[%s %@]: index %lu in index set beyond bounds [0 .. %ld]",
             classDesc, selectorName, (unsigned long)lastIndex, (long)count - 1);
}

static void kv_raise_range_beyond(const char *classDesc, NSRange range, NSUInteger count)
{
    _NSRaise(NSRangeException,
             @"*** -[%s getObjects:range:]: range {%lu, %lu} extends beyond bounds [0 .. %ld]",
             classDesc, (unsigned long)range.location, (unsigned long)range.length,
             (long)count - 1);
}

static NSArray *kv_objects_at_indexes_generic(id proxy, NSIndexSet *indexes, const char *classDesc)
{
    NSMutableArray *result = [NSMutableArray array];
    NSUInteger count = [proxy count];

    if ([indexes count] != 0 && [indexes lastIndex] >= count)
        kv_raise_indexes_beyond(classDesc, @"objectsAtIndexes:", [indexes lastIndex], count);
    (void)[proxy count];
    for (NSUInteger index = [indexes firstIndex]; index != NSNotFound;
         index = [indexes indexGreaterThanIndex:index])
        [result addObject:[proxy objectAtIndex:index]];
    return result;
}

static void kv_validate_array_objects(id proxy, NSArray *objects, NSIndexSet *indexes,
                                      NSString *selectorName)
{
    NSUInteger count = [proxy count];

    if ([objects count] != [indexes count])
        kv_raise_count_mismatch("NSMutableArray", selectorName, [objects count], [indexes count]);
    if ([indexes count] != 0 && [indexes lastIndex] >= count + [objects count])
        _NSRaise(NSRangeException,
                 @"*** -[NSMutableArray %@]: index %lu in index set beyond bounds [0 .. %ld]",
                 selectorName, (unsigned long)[indexes lastIndex],
                 (long)(count + [objects count]) - 1);
    (void)[proxy count];
}

static char kv_proxy_cache_association;

static id kv_proxy_from_cache(id object, NSString *name)
{
    NSDictionary *cache = objc_getAssociatedObject(object, &kv_proxy_cache_association);

    return cache != nil ? [cache objectForKey:name] : nil;
}

static void kv_proxy_into_cache(id object, NSString *name, id proxy)
{
    NSMutableDictionary *cache = objc_getAssociatedObject(object, &kv_proxy_cache_association);

    if (cache == nil) {
        cache = [NSMutableDictionary dictionary];
        objc_setAssociatedObject(object, &kv_proxy_cache_association, cache,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    [cache setObject:proxy forKey:name];
}

#pragma mark Collection-get proxies

@interface NSKeyValueArray : NSArray {
  @private
    id _container;
    NSString *_key;
}
- (id)initWithContainer:(id)container key:(NSString *)key;
@end

@implementation NSKeyValueArray

- (id)initWithContainer:(id)container key:(NSString *)key
{
    self = [super init];
    if (self != nil) {
        _container = [container retain];
        _key = [key copy];
    }
    return self;
}

- (void)dealloc
{
    [_container release];
    [_key release];
    [super dealloc];
}

- (NSUInteger)count
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "countOf", key, YES, "");

    return sel != NULL ? kv_send_count(_container, sel) : 0;
}

- (id)objectAtIndex:(NSUInteger)index
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "objectIn", key, YES, "AtIndex:");

    if (sel != NULL)
        return kv_send_index(_container, sel, index);
    sel = kv_accessor(_container, "", key, NO, "AtIndexes:");
    if (sel == NULL)
        return nil;
    return [kv_send_indexes(_container, sel, [NSIndexSet indexSetWithIndex:index]) objectAtIndex:0];
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "get", key, YES, ":range:");

    if (sel != NULL) {
        kv_send_get_range(_container, sel, objects, range);
        return;
    }
    NSUInteger count = [self count];
    if (range.length != 0 && range.location + range.length > count)
        kv_raise_range_beyond("NSArray", range, count);
    for (NSUInteger i = 0; i < range.length; i++)
        objects[i] = [self objectAtIndex:range.location + i];
}

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "", key, NO, "AtIndexes:");

    if (sel != NULL)
        return kv_send_indexes(_container, sel, indexes);
    return kv_objects_at_indexes_generic(self, indexes, "NSArray");
}

@end

@interface NSKeyValueSet : NSSet {
  @private
    id _container;
    NSString *_key;
}
- (id)initWithContainer:(id)container key:(NSString *)key;
@end

@implementation NSKeyValueSet

- (id)initWithContainer:(id)container key:(NSString *)key
{
    self = [super init];
    if (self != nil) {
        _container = [container retain];
        _key = [key copy];
    }
    return self;
}

- (void)dealloc
{
    [_container release];
    [_key release];
    [super dealloc];
}

- (NSUInteger)count
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "countOf", key, YES, "");

    return sel != NULL ? kv_send_count(_container, sel) : 0;
}

- (id)member:(id)object
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "memberOf", key, YES, ":");

    return sel != NULL ? kv_send_object_arg(_container, sel, object) : nil;
}

- (NSEnumerator *)objectEnumerator
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "enumeratorOf", key, YES, "");

    return sel != NULL ? kv_send_object(_container, sel) : nil;
}

@end

@interface NSKeyValueOrderedSet : NSOrderedSet {
  @private
    id _container;
    NSString *_key;
}
- (id)initWithContainer:(id)container key:(NSString *)key;
@end

@implementation NSKeyValueOrderedSet

- (id)initWithContainer:(id)container key:(NSString *)key
{
    self = [super init];
    if (self != nil) {
        _container = [container retain];
        _key = [key copy];
    }
    return self;
}

- (void)dealloc
{
    [_container release];
    [_key release];
    [super dealloc];
}

- (NSUInteger)count
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "countOf", key, YES, "");

    return sel != NULL ? kv_send_count(_container, sel) : 0;
}

- (id)objectAtIndex:(NSUInteger)index
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "objectIn", key, YES, "AtIndex:");

    if (sel != NULL)
        return kv_send_index(_container, sel, index);
    sel = kv_accessor(_container, "", key, NO, "AtIndexes:");
    if (sel == NULL)
        return nil;
    return [kv_send_indexes(_container, sel, [NSIndexSet indexSetWithIndex:index]) objectAtIndex:0];
}

- (NSUInteger)indexOfObject:(id)object
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "indexIn", key, YES, "OfObject:");

    return sel != NULL ? kv_send_object_index(_container, sel, object) : NSNotFound;
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "get", key, YES, ":range:");

    if (sel != NULL) {
        kv_send_get_range(_container, sel, objects, range);
        return;
    }
    NSUInteger count = [self count];
    if (range.length != 0 && range.location + range.length > count)
        kv_raise_range_beyond("NSOrderedSet", range, count);
    for (NSUInteger i = 0; i < range.length; i++)
        objects[i] = [self objectAtIndex:range.location + i];
}

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "", key, NO, "AtIndexes:");

    if (sel != NULL)
        return kv_send_indexes(_container, sel, indexes);
    return kv_objects_at_indexes_generic(self, indexes, "NSOrderedSet");
}

@end

id kv_collection_get_proxy(id object, NSString *key)
{
    const char *bytes = [key UTF8String];
    BOOL arrayReading;
    NSString *name;
    Class cls;
    id proxy;

    if (bytes == NULL || kv_accessor(object, "countOf", bytes, YES, "") == NULL)
        return nil;
    arrayReading = kv_accessor(object, "objectIn", bytes, YES, "AtIndex:") != NULL ||
                   kv_accessor(object, "", bytes, NO, "AtIndexes:") != NULL;
    if (arrayReading) {
        if (kv_accessor(object, "indexIn", bytes, YES, "OfObject:") != NULL) {
            name = [NSString stringWithFormat:@"collection.orderedSet:%@", key];
            cls = [NSKeyValueOrderedSet class];
        }
        else {
            name = [NSString stringWithFormat:@"collection.array:%@", key];
            cls = [NSKeyValueArray class];
        }
    }
    else if (kv_accessor(object, "enumeratorOf", bytes, YES, "") != NULL &&
             kv_accessor(object, "memberOf", bytes, YES, ":") != NULL) {
        name = [NSString stringWithFormat:@"collection.set:%@", key];
        cls = [NSKeyValueSet class];
    }
    else {
        return nil;
    }
    proxy = kv_proxy_from_cache(object, name);
    if (proxy != nil)
        return proxy;
    proxy = [[cls alloc] initWithContainer:object key:key];
    kv_proxy_into_cache(object, name, proxy);
    return [proxy autorelease];
}

#pragma mark Mutable array proxies

@interface NSKeyValueMutableArray : NSMutableArray {
  @protected
    id _container;
    NSString *_key;
}
- (id)initWithContainer:(id)container key:(NSString *)key;
@end

@implementation NSKeyValueMutableArray

- (id)initWithContainer:(id)container key:(NSString *)key
{
    self = [super init];
    if (self != nil) {
        _container = [container retain];
        _key = [key copy];
    }
    return self;
}

- (void)dealloc
{
    [_container release];
    [_key release];
    [super dealloc];
}

- (void)addObject:(id)object
{
    [self insertObject:object atIndex:[self count]];
}

- (void)addObjectsFromArray:(NSArray *)array
{
    NSUInteger location = [self count];
    NSIndexSet *indexes =
        [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(location, [array count])];
    NSUInteger i = 0;

    kv_validate_array_objects(self, array, indexes, @"insertObjects:atIndexes:");
    for (NSUInteger index = [indexes firstIndex]; index != NSNotFound;
         index = [indexes indexGreaterThanIndex:index])
        [self insertObject:[array objectAtIndex:i++] atIndex:index];
}

- (void)exchangeObjectAtIndex:(NSUInteger)first withObjectAtIndex:(NSUInteger)second
{
    if (first >= [self count] || second >= [self count]) {
        NSUInteger count = [self count];

        kv_raise_index_beyond("NSMutableArray", @"exchangeObjectAtIndex:withObjectAtIndex:",
                              first >= count ? first : second, count);
    }
    id firstObject = [self objectAtIndex:first];
    id secondObject = [self objectAtIndex:second];

    [self replaceObjectAtIndex:first withObject:secondObject];
    [self replaceObjectAtIndex:second withObject:firstObject];
}

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    [self doesNotRecognizeSelector:_cmd];
}

- (void)insertObjects:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "insert", key, YES, ":atIndexes:");
    NSUInteger i = 0;

    if (sel != NULL) {
        kv_send_objects_indexes(_container, sel, objects, indexes);
        return;
    }
    kv_validate_array_objects(self, objects, indexes, @"insertObjects:atIndexes:");
    for (NSUInteger index = [indexes firstIndex]; index != NSNotFound;
         index = [indexes indexGreaterThanIndex:index])
        [self insertObject:[objects objectAtIndex:i++] atIndex:index];
}

- (void)removeLastObject
{
    [self removeObjectAtIndex:[self count] - 1];
}

- (void)removeObject:(id)object
{
    NSUInteger i = [self count];

    while (i-- > 0) {
        if ([[self objectAtIndex:i] isEqual:object])
            [self removeObjectAtIndex:i];
    }
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    [self doesNotRecognizeSelector:_cmd];
}

- (void)removeObjectsAtIndexes:(NSIndexSet *)indexes
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "remove", key, YES, "AtIndexes:");
    NSUInteger removed = 0;

    if (sel != NULL) {
        kv_send_indexes_void(_container, sel, indexes);
        return;
    }
    NSUInteger count = [self count];
    if ([indexes count] != 0 && [indexes lastIndex] >= count)
        kv_raise_indexes_beyond("NSMutableArray", @"removeObjectsAtIndexes:", [indexes lastIndex],
                                count);
    (void)[self count];
    for (NSUInteger index = [indexes firstIndex]; index != NSNotFound;
         index = [indexes indexGreaterThanIndex:index])
        [self removeObjectAtIndex:index - removed++];
}

- (void)removeAllObjects
{
    NSUInteger i = [self count];

    while (i > 0)
        [self removeObjectAtIndex:--i];
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "replaceObjectIn", key, YES, "AtIndex:withObject:");

    if (sel != NULL) {
        kv_send_replace(_container, sel, index, object);
        return;
    }
    SEL bulk = kv_replace_bulk_selector(key);
    if (bulk != NULL && [_container respondsToSelector:bulk]) {
        kv_send_replace_bulk(_container, bulk, [NSIndexSet indexSetWithIndex:index],
                             [NSArray arrayWithObject:object]);
        return;
    }
    [self removeObjectAtIndex:index];
    [self insertObject:object atIndex:index];
}

- (void)replaceObjectsAtIndexes:(NSIndexSet *)indexes withObjects:(NSArray *)objects
{
    const char *key = [_key UTF8String];
    SEL bulk = kv_replace_bulk_selector(key);
    NSUInteger i = 0;

    if (bulk != NULL && [_container respondsToSelector:bulk]) {
        kv_send_replace_bulk(_container, bulk, indexes, objects);
        return;
    }
    kv_validate_array_objects(self, objects, indexes, @"replaceObjectsAtIndexes:withObjects:");
    for (NSUInteger index = [indexes firstIndex]; index != NSNotFound;
         index = [indexes indexGreaterThanIndex:index])
        [self replaceObjectAtIndex:index withObject:[objects objectAtIndex:i++]];
}

- (void)setArray:(NSArray *)array
{
    [self removeAllObjects];
    [self addObjectsFromArray:array];
}

@end

@interface NSKeyValueFastMutableArray : NSKeyValueMutableArray
@end

@implementation NSKeyValueFastMutableArray

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "insertObject:in", key, YES, "AtIndex:");

    if (sel != NULL) {
        kv_send_insert(_container, sel, object, index);
        return;
    }
    sel = kv_accessor(_container, "insert", key, YES, ":atIndexes:");
    kv_send_objects_indexes(_container, sel, [NSArray arrayWithObject:object],
                            [NSIndexSet indexSetWithIndex:index]);
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "removeObjectFrom", key, YES, "AtIndex:");

    if (sel != NULL) {
        kv_send_index_void(_container, sel, index);
        return;
    }
    sel = kv_accessor(_container, "remove", key, YES, "AtIndexes:");
    kv_send_indexes_void(_container, sel, [NSIndexSet indexSetWithIndex:index]);
}

@end

@interface NSKeyValueFastMutableArray1 : NSKeyValueFastMutableArray
@end

@implementation NSKeyValueFastMutableArray1

- (NSUInteger)count
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "countOf", key, YES, "");

    return sel != NULL ? kv_send_count(_container, sel) : 0;
}

- (id)objectAtIndex:(NSUInteger)index
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "objectIn", key, YES, "AtIndex:");

    if (sel != NULL)
        return kv_send_index(_container, sel, index);
    sel = kv_accessor(_container, "", key, NO, "AtIndexes:");
    if (sel == NULL)
        return nil;
    return [kv_send_indexes(_container, sel, [NSIndexSet indexSetWithIndex:index]) objectAtIndex:0];
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "get", key, YES, ":range:");

    if (sel != NULL) {
        kv_send_get_range(_container, sel, objects, range);
        return;
    }
    NSUInteger count = [self count];
    if (range.length != 0 && range.location + range.length > count)
        kv_raise_range_beyond("NSMutableArray", range, count);
    for (NSUInteger i = 0; i < range.length; i++)
        objects[i] = [self objectAtIndex:range.location + i];
}

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "", key, NO, "AtIndexes:");

    if (sel != NULL)
        return kv_send_indexes(_container, sel, indexes);
    return kv_objects_at_indexes_generic(self, indexes, "NSMutableArray");
}

@end

@interface NSKeyValueFastMutableArray2 : NSKeyValueFastMutableArray
@end

@implementation NSKeyValueFastMutableArray2

- (id)_value
{
    return [_container valueForKey:_key];
}

- (NSUInteger)count
{
    return [[self _value] count];
}

- (id)objectAtIndex:(NSUInteger)index
{
    return [[self _value] objectAtIndex:index];
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    [[self _value] getObjects:objects range:range];
}

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    return [[self _value] objectsAtIndexes:indexes];
}

@end

@interface NSKeyValueSlowMutableArray : NSKeyValueMutableArray
@end

static id kv_slow_array_value(id proxy, SEL command, id container, NSString *key)
{
    id value = [container valueForKey:key];

    if (value == nil)
        _NSRaise(NSInternalInconsistencyException,
                 @"*** -[%s %@]: value for key %@ of object %p is nil", object_getClassName(proxy),
                 NSStringFromSelector(command), key, container);
    return value;
}

@implementation NSKeyValueSlowMutableArray

- (NSUInteger)count
{
    return [kv_slow_array_value(self, _cmd, _container, _key) count];
}

- (id)objectAtIndex:(NSUInteger)index
{
    return [kv_slow_array_value(self, _cmd, _container, _key) objectAtIndex:index];
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    [kv_slow_array_value(self, _cmd, _container, _key) getObjects:objects range:range];
}

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    return [kv_slow_array_value(self, _cmd, _container, _key) objectsAtIndexes:indexes];
}

- (void)addObject:(id)object
{
    NSMutableArray *value = [kv_slow_array_value(self, _cmd, _container, _key) mutableCopy];
    [value addObject:object];
    [_container setValue:value forKey:_key];
    [value release];
}

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    NSMutableArray *value = [kv_slow_array_value(self, _cmd, _container, _key) mutableCopy];
    [value insertObject:object atIndex:index];
    [_container setValue:value forKey:_key];
    [value release];
}

- (void)insertObjects:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    NSMutableArray *value = [kv_slow_array_value(self, _cmd, _container, _key) mutableCopy];

    [value insertObjects:objects atIndexes:indexes];
    [_container setValue:value forKey:_key];
    [value release];
}

- (void)removeLastObject
{
    NSMutableArray *value = [kv_slow_array_value(self, _cmd, _container, _key) mutableCopy];
    [value removeLastObject];
    [_container setValue:value forKey:_key];
    [value release];
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    NSMutableArray *value = [kv_slow_array_value(self, _cmd, _container, _key) mutableCopy];
    [value removeObjectAtIndex:index];
    [_container setValue:value forKey:_key];
    [value release];
}

- (void)removeObjectsAtIndexes:(NSIndexSet *)indexes
{
    NSMutableArray *value = [kv_slow_array_value(self, _cmd, _container, _key) mutableCopy];

    [value removeObjectsAtIndexes:indexes];
    [_container setValue:value forKey:_key];
    [value release];
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    NSMutableArray *value = [kv_slow_array_value(self, _cmd, _container, _key) mutableCopy];

    [value replaceObjectAtIndex:index withObject:object];
    [_container setValue:value forKey:_key];
    [value release];
}

- (void)replaceObjectsAtIndexes:(NSIndexSet *)indexes withObjects:(NSArray *)objects
{
    NSMutableArray *value = [kv_slow_array_value(self, _cmd, _container, _key) mutableCopy];

    [value replaceObjectsAtIndexes:indexes withObjects:objects];
    [_container setValue:value forKey:_key];
    [value release];
}

@end

@interface NSKeyValueIvarMutableArray : NSKeyValueMutableArray {
  @private
    Ivar _variable;
}
- (id)initWithContainer:(id)container key:(NSString *)key variable:(Ivar)variable;
@end

@implementation NSKeyValueIvarMutableArray

- (id)initWithContainer:(id)container key:(NSString *)key variable:(Ivar)variable
{
    self = [super initWithContainer:container key:key];
    if (self != nil)
        _variable = variable;
    return self;
}

- (id)_value
{
    return object_getIvar(_container, _variable);
}

- (NSMutableArray *)_mutableValue
{
    id value = [self _value];

    if (value == nil) {
        value = [NSMutableArray array];
        object_setIvarWithStrongDefault(_container, _variable, value);
    }
    return value;
}

- (NSUInteger)count
{
    return [[self _value] count];
}

- (id)objectAtIndex:(NSUInteger)index
{
    return [[self _value] objectAtIndex:index];
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    [[self _value] getObjects:objects range:range];
}

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    return [[self _value] objectsAtIndexes:indexes];
}

- (void)addObject:(id)object
{
    [[self _mutableValue] addObject:object];
}

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    [[self _mutableValue] insertObject:object atIndex:index];
}

- (void)insertObjects:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    [[self _mutableValue] insertObjects:objects atIndexes:indexes];
}

- (void)removeLastObject
{
    [[self _mutableValue] removeLastObject];
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    [[self _mutableValue] removeObjectAtIndex:index];
}

- (void)removeObjectsAtIndexes:(NSIndexSet *)indexes
{
    [[self _mutableValue] removeObjectsAtIndexes:indexes];
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    [[self _mutableValue] replaceObjectAtIndex:index withObject:object];
}

- (void)replaceObjectsAtIndexes:(NSIndexSet *)indexes withObjects:(NSArray *)objects
{
    [[self _mutableValue] replaceObjectsAtIndexes:indexes withObjects:objects];
}

@end

#pragma mark Mutable set proxies

@interface NSKeyValueMutableSet : NSMutableSet {
  @protected
    id _container;
    NSString *_key;
}
- (id)initWithContainer:(id)container key:(NSString *)key;
@end

@interface NSKeyValueFastMutableSet : NSKeyValueMutableSet
@end

@interface NSKeyValueFastMutableSet1 : NSKeyValueFastMutableSet
@end

@interface NSKeyValueFastMutableSet2 : NSKeyValueFastMutableSet
@end

@interface NSKeyValueSlowMutableSet : NSKeyValueMutableSet
@end

@interface NSKeyValueIvarMutableSet : NSKeyValueMutableSet {
  @private
    Ivar _variable;
}
- (id)initWithContainer:(id)container key:(NSString *)key variable:(Ivar)variable;
@end

static NSArray *kv_set_snapshot(NSSet *proxy)
{
    NSMutableArray *result = [NSMutableArray array];

    for (id object in proxy)
        [result addObject:[proxy member:object]];
    return result;
}

@implementation NSKeyValueMutableSet

- (id)initWithContainer:(id)container key:(NSString *)key
{
    self = [super init];
    if (self != nil) {
        _container = [container retain];
        _key = [key copy];
    }
    return self;
}

- (void)dealloc
{
    [_container release];
    [_key release];
    [super dealloc];
}

- (void)addObject:(id)object
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "add", key, YES, "Object:");

    if (sel != NULL) {
        kv_send_object_arg_void(_container, sel, object);
        return;
    }
    sel = kv_accessor(_container, "add", key, YES, ":");
    kv_send_object_arg_void(_container, sel, [NSSet setWithObject:object]);
}

- (void)addObjectsFromArray:(NSArray *)array
{
    const char *key = [_key UTF8String];
    SEL bulk = kv_accessor(_container, "add", key, YES, ":");

    if (bulk != NULL) {
        kv_send_object_arg_void(_container, bulk, [NSSet setWithArray:array]);
        return;
    }
    for (id object in array)
        [self addObject:object];
}

- (void)unionSet:(NSSet *)set
{
    const char *key = [_key UTF8String];
    SEL bulk = kv_accessor(_container, "add", key, YES, ":");

    if (bulk != NULL) {
        kv_send_object_arg_void(_container, bulk, set);
        return;
    }
    for (id object in set)
        [self addObject:object];
}

- (void)minusSet:(NSSet *)set
{
    const char *key = [_key UTF8String];
    SEL bulk = kv_accessor(_container, "remove", key, YES, ":");

    if (bulk != NULL) {
        kv_send_object_arg_void(_container, bulk, set);
        return;
    }
    for (id object in set)
        [self removeObject:object];
}

- (void)removeObject:(id)object
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "remove", key, YES, "Object:");

    if (sel != NULL) {
        kv_send_object_arg_void(_container, sel, object);
        return;
    }
    sel = kv_accessor(_container, "remove", key, YES, ":");
    kv_send_object_arg_void(_container, sel, [NSSet setWithObject:object]);
}

- (void)intersectSet:(NSSet *)set
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "intersect", key, YES, ":");

    if (sel != NULL) {
        kv_send_object_arg_void(_container, sel, set);
        return;
    }
    /* macOS walks the members twice, once per snapshot. */
    (void)kv_set_snapshot(self);
    NSArray *snapshot = kv_set_snapshot(self);
    for (id object in snapshot) {
        if (![set containsObject:object])
            [self removeObject:object];
    }
}

- (void)setSet:(NSSet *)set
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "set", key, YES, ":");

    if (sel != NULL) {
        kv_send_object_arg_void(_container, sel, set);
        return;
    }
    (void)[self count];
    NSArray *old = kv_set_snapshot(self);
    for (id object in old) {
        if (![set containsObject:object])
            [self removeObject:object];
    }
    for (id object in set) {
        if (![old containsObject:object])
            [self addObject:object];
    }
}

- (void)removeAllObjects
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "set", key, YES, ":");

    if (sel != NULL) {
        kv_send_object_arg_void(_container, sel, [NSSet set]);
        return;
    }
    (void)[self count];
    NSArray *old = kv_set_snapshot(self);
    for (id object in old)
        [self removeObject:object];
}

@end

@implementation NSKeyValueFastMutableSet

@end

@implementation NSKeyValueFastMutableSet1

- (NSUInteger)count
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "countOf", key, YES, "");

    return sel != NULL ? kv_send_count(_container, sel) : 0;
}

- (id)member:(id)object
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "memberOf", key, YES, ":");

    return sel != NULL ? kv_send_object_arg(_container, sel, object) : nil;
}

- (NSEnumerator *)objectEnumerator
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "enumeratorOf", key, YES, "");

    return sel != NULL ? kv_send_object(_container, sel) : nil;
}

@end

@implementation NSKeyValueFastMutableSet2

- (id)_value
{
    return [_container valueForKey:_key];
}

- (NSUInteger)count
{
    return [[self _value] count];
}

- (id)member:(id)object
{
    return [[self _value] member:object];
}

- (NSEnumerator *)objectEnumerator
{
    return [[self _value] objectEnumerator];
}

@end

@implementation NSKeyValueSlowMutableSet

- (id)_value
{
    return [_container valueForKey:_key];
}

- (NSMutableSet *)_mutableValue
{
    id value = [self _value];

    return value != nil ? [[value mutableCopy] autorelease] : [NSMutableSet set];
}

- (NSUInteger)count
{
    return [[self _value] count];
}

- (id)member:(id)object
{
    return [[self _value] member:object];
}

- (NSEnumerator *)objectEnumerator
{
    id value = [self _value];

    return value != nil ? [value objectEnumerator] : [[NSSet set] objectEnumerator];
}

- (void)addObject:(id)object
{
    NSMutableSet *value = [self _mutableValue];
    [value addObject:object];
    [_container setValue:value forKey:_key];
}

- (void)addObjectsFromArray:(NSArray *)array
{
    NSMutableSet *value = [self _mutableValue];
    [value addObjectsFromArray:array];
    [_container setValue:value forKey:_key];
}

- (void)unionSet:(NSSet *)set
{
    NSMutableSet *value = [self _mutableValue];
    [value unionSet:set];
    [_container setValue:value forKey:_key];
}

- (void)minusSet:(NSSet *)set
{
    NSMutableSet *value = [self _mutableValue];
    [value minusSet:set];
    [_container setValue:value forKey:_key];
}

- (void)intersectSet:(NSSet *)set
{
    NSMutableSet *value = [self _mutableValue];
    [value intersectSet:set];
    [_container setValue:value forKey:_key];
}

- (void)removeObject:(id)object
{
    NSMutableSet *value = [self _mutableValue];
    [value removeObject:object];
    [_container setValue:value forKey:_key];
}

- (void)setSet:(NSSet *)set
{
    SEL getter = NULL;

    if (kv_getter_method(_container, [_key UTF8String], &getter) != NULL)
        (void)[self _value];
    [_container setValue:set forKey:_key];
}

- (void)removeAllObjects
{
    [self setSet:[NSSet set]];
}

@end

@implementation NSKeyValueIvarMutableSet

- (id)initWithContainer:(id)container key:(NSString *)key variable:(Ivar)variable
{
    self = [super initWithContainer:container key:key];
    if (self != nil)
        _variable = variable;
    return self;
}

- (id)_value
{
    return object_getIvar(_container, _variable);
}

- (id)_mutableValue
{
    id value = [self _value];

    if (value == nil) {
        value = [NSMutableSet set];
        object_setIvarWithStrongDefault(_container, _variable, value);
    }
    return value;
}

- (NSUInteger)count
{
    return [[self _value] count];
}

- (id)member:(id)object
{
    return [[self _value] member:object];
}

- (NSEnumerator *)objectEnumerator
{
    return [[self _value] objectEnumerator];
}

- (void)addObject:(id)object
{
    [[self _mutableValue] addObject:object];
}

- (void)removeObject:(id)object
{
    [[self _mutableValue] removeObject:object];
}

@end

#pragma mark Mutable ordered set proxies

@interface NSKeyValueMutableOrderedSet : NSMutableOrderedSet {
  @protected
    id _container;
    NSString *_key;
}
- (id)initWithContainer:(id)container key:(NSString *)key;
@end

@interface NSKeyValueFastMutableOrderedSet : NSKeyValueMutableOrderedSet
@end

@interface NSKeyValueFastMutableOrderedSet1 : NSKeyValueFastMutableOrderedSet
@end

@interface NSKeyValueFastMutableOrderedSet2 : NSKeyValueFastMutableOrderedSet
@end

@interface NSKeyValueSlowMutableOrderedSet : NSKeyValueMutableOrderedSet
@end

@interface NSKeyValueIvarMutableOrderedSet : NSKeyValueMutableOrderedSet {
  @private
    Ivar _variable;
}
- (id)initWithContainer:(id)container key:(NSString *)key variable:(Ivar)variable;
@end

static void kv_validate_ordered_objects(id proxy, NSArray *objects, NSIndexSet *indexes,
                                        NSString *selectorName)
{
    NSUInteger count = [proxy count];

    if ([objects count] != [indexes count])
        kv_raise_count_mismatch("NSMutableOrderedSet", selectorName, [objects count],
                                [indexes count]);
    if ([indexes count] != 0 && [indexes lastIndex] >= count + [objects count])
        _NSRaise(NSRangeException,
                 @"*** -[NSMutableOrderedSet %@]: index %lu in index set beyond bounds [0 .. %lu]",
                 selectorName, (unsigned long)[indexes lastIndex],
                 (unsigned long)(count + [objects count] - 1));
    /* macOS reads the count twice more before inserting into an ordered set. */
    (void)[proxy count];
    (void)[proxy count];
}

@implementation NSKeyValueMutableOrderedSet

- (id)initWithContainer:(id)container key:(NSString *)key
{
    self = [super init];
    if (self != nil) {
        _container = [container retain];
        _key = [key copy];
    }
    return self;
}

- (void)dealloc
{
    [_container release];
    [_key release];
    [super dealloc];
}

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    return kv_objects_at_indexes_generic(self, indexes, "NSOrderedSet");
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "get", key, YES, ":range:");

    if (sel != NULL) {
        kv_send_get_range(_container, sel, objects, range);
        return;
    }
    NSUInteger count = [self count];
    if (range.location > count || range.length > count - range.location)
        kv_raise_range_beyond("NSOrderedSet", range, count);
    for (NSUInteger i = 0; i < range.length; i++)
        objects[i] = [self objectAtIndex:range.location + i];
}

- (void)addObject:(id)object
{
    [self insertObject:object atIndex:[self count]];
}

- (void)addObjectsFromArray:(NSArray *)array
{
    NSUInteger location = [self count];
    NSIndexSet *indexes =
        [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(location, [array count])];

    kv_validate_ordered_objects(self, array, indexes, @"insertObjects:atIndexes:");
    NSUInteger k = 0;
    for (NSUInteger index = [indexes firstIndex]; index != NSNotFound;
         index = [indexes indexGreaterThanIndex:index]) {
        (void)[self count];
        [self insertObject:[array objectAtIndex:k++] atIndex:index];
    }
}

- (void)insertObjects:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "insert", key, YES, ":atIndexes:");

    if (sel != NULL) {
        kv_send_objects_indexes(_container, sel, objects, indexes);
        return;
    }
    kv_validate_ordered_objects(self, objects, indexes, @"insertObjects:atIndexes:");
    NSUInteger k = 0;
    for (NSUInteger index = [indexes firstIndex]; index != NSNotFound;
         index = [indexes indexGreaterThanIndex:index]) {
        (void)[self count];
        [self insertObject:[objects objectAtIndex:k++] atIndex:index];
    }
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "replaceObjectIn", key, YES, "AtIndex:withObject:");

    if (sel != NULL) {
        kv_send_replace(_container, sel, index, object);
        return;
    }
    SEL bulk = kv_replace_bulk_selector(key);
    if (bulk != NULL && [_container respondsToSelector:bulk]) {
        kv_send_replace_bulk(_container, bulk, [NSIndexSet indexSetWithIndex:index],
                             [NSArray arrayWithObject:object]);
        return;
    }
    [self removeObjectAtIndex:index];
    [self insertObject:object atIndex:index];
}

- (void)replaceObjectsAtIndexes:(NSIndexSet *)indexes withObjects:(NSArray *)objects
{
    const char *key = [_key UTF8String];
    SEL bulk = kv_replace_bulk_selector(key);

    if (bulk != NULL && [_container respondsToSelector:bulk]) {
        kv_send_replace_bulk(_container, bulk, indexes, objects);
        return;
    }
    kv_validate_ordered_objects(self, objects, indexes, @"replaceObjectsAtIndexes:withObjects:");
    NSUInteger k = 0;
    for (NSUInteger index = [indexes firstIndex]; index != NSNotFound;
         index = [indexes indexGreaterThanIndex:index])
        [self replaceObjectAtIndex:index withObject:[objects objectAtIndex:k++]];
}

- (void)removeObjectsAtIndexes:(NSIndexSet *)indexes
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "remove", key, YES, "AtIndexes:");

    if (sel != NULL) {
        kv_send_indexes_void(_container, sel, indexes);
        return;
    }
    NSUInteger count = [self count];
    if ([indexes count] != 0 && [indexes lastIndex] >= count)
        kv_raise_indexes_beyond("NSMutableOrderedSet",
                                @"removeObjectsAtIndexes:", [indexes lastIndex], count);
    (void)[self count];
    NSUInteger removed = 0;
    for (NSUInteger index = [indexes firstIndex]; index != NSNotFound;
         index = [indexes indexGreaterThanIndex:index]) {
        [self removeObjectAtIndex:index - removed];
        removed++;
    }
}

- (void)exchangeObjectAtIndex:(NSUInteger)first withObjectAtIndex:(NSUInteger)second
{
    NSUInteger count = [self count];

    if (first >= count)
        kv_raise_index_beyond("NSMutableOrderedSet",
                              @"exchangeObjectAtIndex:withObjectAtIndex:", first, count);
    count = [self count];
    if (second >= count)
        kv_raise_index_beyond("NSMutableOrderedSet",
                              @"exchangeObjectAtIndex:withObjectAtIndex:", second, count);
    id firstObject = [self objectAtIndex:first];
    id secondObject = [self objectAtIndex:second];
    [self replaceObjectAtIndex:first withObject:secondObject];
    [self replaceObjectAtIndex:second withObject:firstObject];
}

- (void)removeObject:(id)object
{
    NSUInteger index = [self indexOfObject:object];

    if (index != NSNotFound)
        [self removeObjectAtIndex:index];
}

- (void)removeAllObjects
{
    for (NSUInteger i = [self count]; i > 0;) {
        i--;
        [self removeObjectAtIndex:i];
    }
}

- (void)removeLastObject
{
    [self removeObjectAtIndex:[self count] - 1];
}

- (void)unionSet:(NSSet *)set
{
    for (id object in set)
        [self addObject:object];
}

- (void)minusSet:(NSSet *)set
{
    for (id object in set)
        [self removeObject:object];
}

- (void)intersectSet:(NSSet *)set
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "intersect", key, YES, ":");

    if (sel != NULL) {
        kv_send_object_arg_void(_container, sel, set);
        return;
    }
    NSUInteger count = [self count];
    NSArray *snapshot =
        [self objectsAtIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, count)]];
    for (id object in snapshot) {
        if (![set containsObject:object]) {
            NSUInteger index = [self indexOfObject:object];
            if (index != NSNotFound)
                [self removeObjectAtIndex:index];
        }
    }
}

@end

@implementation NSKeyValueFastMutableOrderedSet

@end

@implementation NSKeyValueFastMutableOrderedSet1

- (NSUInteger)count
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "countOf", key, YES, "");

    return sel != NULL ? kv_send_count(_container, sel) : 0;
}

- (id)objectAtIndex:(NSUInteger)index
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "objectIn", key, YES, "AtIndex:");

    if (sel != NULL)
        return kv_send_index(_container, sel, index);
    sel = kv_accessor(_container, "", key, NO, "AtIndexes:");
    if (sel == NULL)
        return nil;
    return [kv_send_indexes(_container, sel, [NSIndexSet indexSetWithIndex:index]) objectAtIndex:0];
}

- (NSUInteger)indexOfObject:(id)object
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "indexIn", key, YES, "OfObject:");

    return sel != NULL ? kv_send_object_index(_container, sel, object) : NSNotFound;
}

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "insertObject:in", key, YES, "AtIndex:");

    if (sel != NULL) {
        kv_send_insert(_container, sel, object, index);
        return;
    }
    sel = kv_accessor(_container, "insert", key, YES, ":atIndexes:");
    kv_send_objects_indexes(_container, sel, [NSArray arrayWithObject:object],
                            [NSIndexSet indexSetWithIndex:index]);
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "removeObjectFrom", key, YES, "AtIndex:");

    if (sel != NULL) {
        kv_send_index_void(_container, sel, index);
        return;
    }
    sel = kv_accessor(_container, "remove", key, YES, "AtIndexes:");
    kv_send_indexes_void(_container, sel, [NSIndexSet indexSetWithIndex:index]);
}

@end

@implementation NSKeyValueFastMutableOrderedSet2

- (id)_value
{
    return [_container valueForKey:_key];
}

- (NSUInteger)count
{
    return [[self _value] count];
}

- (id)objectAtIndex:(NSUInteger)index
{
    return [[self _value] objectAtIndex:index];
}

- (NSUInteger)indexOfObject:(id)object
{
    id value = [self _value];

    return value != nil ? [value indexOfObject:object] : NSNotFound;
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    [[self _value] getObjects:objects range:range];
}

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "insertObject:in", key, YES, "AtIndex:");

    if (sel != NULL) {
        kv_send_insert(_container, sel, object, index);
        return;
    }
    sel = kv_accessor(_container, "insert", key, YES, ":atIndexes:");
    kv_send_objects_indexes(_container, sel, [NSArray arrayWithObject:object],
                            [NSIndexSet indexSetWithIndex:index]);
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    const char *key = [_key UTF8String];
    SEL sel = kv_accessor(_container, "removeObjectFrom", key, YES, "AtIndex:");

    if (sel != NULL) {
        kv_send_index_void(_container, sel, index);
        return;
    }
    sel = kv_accessor(_container, "remove", key, YES, "AtIndexes:");
    kv_send_indexes_void(_container, sel, [NSIndexSet indexSetWithIndex:index]);
}

@end

@implementation NSKeyValueSlowMutableOrderedSet

- (id)_value
{
    return [_container valueForKey:_key];
}

- (NSMutableOrderedSet *)_mutableValue
{
    id value = [self _value];

    return value != nil ? [[value mutableCopy] autorelease] : [NSMutableOrderedSet orderedSet];
}

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    NSUInteger count = [self count];

    if ([indexes count] > 0 && [indexes lastIndex] >= count)
        kv_raise_indexes_beyond("NSOrderedSet", @"objectsAtIndexes:", [indexes lastIndex], count);
    return [[self _value] objectsAtIndexes:indexes];
}

- (NSUInteger)count
{
    return [[self _value] count];
}

- (id)objectAtIndex:(NSUInteger)index
{
    return [[self _value] objectAtIndex:index];
}

- (NSUInteger)indexOfObject:(id)object
{
    id value = [self _value];

    return value != nil ? [value indexOfObject:object] : NSNotFound;
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    [[self _value] getObjects:objects range:range];
}

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    NSMutableOrderedSet *value = [self _mutableValue];
    [value insertObject:object atIndex:index];
    [_container setValue:value forKey:_key];
}

- (void)insertObjects:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    NSMutableOrderedSet *value = [self _mutableValue];
    [value insertObjects:objects atIndexes:indexes];
    [_container setValue:value forKey:_key];
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    NSMutableOrderedSet *value = [self _mutableValue];
    [value removeObjectAtIndex:index];
    [_container setValue:value forKey:_key];
}

- (void)removeObjectsAtIndexes:(NSIndexSet *)indexes
{
    NSMutableOrderedSet *value = [self _mutableValue];
    [value removeObjectsAtIndexes:indexes];
    [_container setValue:value forKey:_key];
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    NSMutableOrderedSet *value = [self _mutableValue];
    [value replaceObjectAtIndex:index withObject:object];
    [_container setValue:value forKey:_key];
}

- (void)replaceObjectsAtIndexes:(NSIndexSet *)indexes withObjects:(NSArray *)objects
{
    NSMutableOrderedSet *value = [self _mutableValue];
    [value replaceObjectsAtIndexes:indexes withObjects:objects];
    [_container setValue:value forKey:_key];
}

- (void)removeAllObjects
{
    NSUInteger count = [[self _value] count];

    if (count > 0)
        [self removeObjectsAtIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, count)]];
}

@end

@implementation NSKeyValueIvarMutableOrderedSet

- (id)initWithContainer:(id)container key:(NSString *)key variable:(Ivar)variable
{
    self = [super initWithContainer:container key:key];
    if (self != nil)
        _variable = variable;
    return self;
}

- (id)_value
{
    return object_getIvar(_container, _variable);
}

- (id)_mutableValue
{
    id value = [self _value];

    if (value == nil) {
        value = [NSMutableOrderedSet orderedSet];
        object_setIvarWithStrongDefault(_container, _variable, value);
    }
    return value;
}

- (NSUInteger)count
{
    return [[self _value] count];
}

- (id)objectAtIndex:(NSUInteger)index
{
    return [[self _value] objectAtIndex:index];
}

- (NSUInteger)indexOfObject:(id)object
{
    id value = [self _value];

    return value != nil ? [value indexOfObject:object] : NSNotFound;
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    [[self _value] getObjects:objects range:range];
}

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    [[self _mutableValue] insertObject:object atIndex:index];
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    [[self _mutableValue] removeObjectAtIndex:index];
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    [[self _mutableValue] replaceObjectAtIndex:index withObject:object];
}

@end

#pragma mark Proxy selection

static Ivar kv_proxy_ivar(id object, const char *bytes, BOOL accessor)
{
    Ivar ivar;
    const char *type;

    if (accessor || ![[object class] accessInstanceVariablesDirectly])
        return NULL;
    ivar = kv_instance_variable(object, bytes);
    if (ivar == NULL)
        return NULL;
    type = ivar_getTypeEncoding(ivar);
    return type != NULL && type[0] == '@' ? ivar : NULL;
}

id kv_mutable_array_proxy(id object, NSString *key)
{
    NSString *name = [NSString stringWithFormat:@"mutableArray:%@", key];
    id proxy = kv_proxy_from_cache(object, name);
    const char *bytes;
    BOOL reading, insert, remove, accessor;
    SEL sel;
    Ivar ivar;

    if (proxy != nil)
        return proxy;
    bytes = [key UTF8String];
    reading = kv_accessor(object, "countOf", bytes, YES, "") != NULL &&
              (kv_accessor(object, "objectIn", bytes, YES, "AtIndex:") != NULL ||
               kv_accessor(object, "", bytes, NO, "AtIndexes:") != NULL);
    insert = kv_accessor(object, "insertObject:in", bytes, YES, "AtIndex:") != NULL ||
             kv_accessor(object, "insert", bytes, YES, ":atIndexes:") != NULL;
    remove = kv_accessor(object, "removeObjectFrom", bytes, YES, "AtIndex:") != NULL ||
             kv_accessor(object, "remove", bytes, YES, "AtIndexes:") != NULL;
    accessor = kv_getter_method(object, bytes, &sel) != NULL ||
               kv_setter_method(object, bytes, &sel) != NULL;
    ivar = kv_proxy_ivar(object, bytes, accessor);
    if (reading && insert && remove)
        proxy = [[NSKeyValueFastMutableArray1 alloc] initWithContainer:object key:key];
    else if (insert && remove)
        proxy = [[NSKeyValueFastMutableArray2 alloc] initWithContainer:object key:key];
    else if (ivar != NULL)
        proxy = [[NSKeyValueIvarMutableArray alloc] initWithContainer:object key:key variable:ivar];
    else
        proxy = [[NSKeyValueSlowMutableArray alloc] initWithContainer:object key:key];
    kv_proxy_into_cache(object, name, proxy);
    [proxy release];
    return proxy;
}

id kv_mutable_set_proxy(id object, NSString *key)
{
    NSString *name = [NSString stringWithFormat:@"mutableSet:%@", key];
    id proxy = kv_proxy_from_cache(object, name);
    const char *bytes;
    BOOL reading, add, remove, accessor;
    SEL sel;
    Ivar ivar;

    if (proxy != nil)
        return proxy;
    bytes = [key UTF8String];
    reading = kv_accessor(object, "countOf", bytes, YES, "") != NULL &&
              kv_accessor(object, "enumeratorOf", bytes, YES, "") != NULL &&
              kv_accessor(object, "memberOf", bytes, YES, ":") != NULL;
    add = kv_accessor(object, "add", bytes, YES, "Object:") != NULL ||
          kv_accessor(object, "add", bytes, YES, ":") != NULL;
    remove = kv_accessor(object, "remove", bytes, YES, "Object:") != NULL ||
             kv_accessor(object, "remove", bytes, YES, ":") != NULL;
    accessor = kv_getter_method(object, bytes, &sel) != NULL ||
               kv_setter_method(object, bytes, &sel) != NULL;
    ivar = kv_proxy_ivar(object, bytes, accessor);
    if (reading && add && remove)
        proxy = [[NSKeyValueFastMutableSet1 alloc] initWithContainer:object key:key];
    else if (add && remove)
        proxy = [[NSKeyValueFastMutableSet2 alloc] initWithContainer:object key:key];
    else if (ivar != NULL)
        proxy = [[NSKeyValueIvarMutableSet alloc] initWithContainer:object key:key variable:ivar];
    else
        proxy = [[NSKeyValueSlowMutableSet alloc] initWithContainer:object key:key];
    kv_proxy_into_cache(object, name, proxy);
    [proxy release];
    return proxy;
}

id kv_mutable_ordered_set_proxy(id object, NSString *key)
{
    NSString *name = [NSString stringWithFormat:@"mutableOrderedSet:%@", key];
    id proxy = kv_proxy_from_cache(object, name);
    const char *bytes;
    BOOL reading, insert, remove, accessor;
    SEL sel;
    Ivar ivar;

    if (proxy != nil)
        return proxy;
    bytes = [key UTF8String];
    reading = kv_accessor(object, "countOf", bytes, YES, "") != NULL &&
              (kv_accessor(object, "objectIn", bytes, YES, "AtIndex:") != NULL ||
               kv_accessor(object, "", bytes, NO, "AtIndexes:") != NULL) &&
              kv_accessor(object, "indexIn", bytes, YES, "OfObject:") != NULL;
    insert = kv_accessor(object, "insertObject:in", bytes, YES, "AtIndex:") != NULL ||
             kv_accessor(object, "insert", bytes, YES, ":atIndexes:") != NULL;
    remove = kv_accessor(object, "removeObjectFrom", bytes, YES, "AtIndex:") != NULL ||
             kv_accessor(object, "remove", bytes, YES, "AtIndexes:") != NULL;
    accessor = kv_getter_method(object, bytes, &sel) != NULL ||
               kv_setter_method(object, bytes, &sel) != NULL;
    ivar = kv_proxy_ivar(object, bytes, accessor);
    if (reading && insert && remove)
        proxy = [[NSKeyValueFastMutableOrderedSet1 alloc] initWithContainer:object key:key];
    else if (insert && remove)
        proxy = [[NSKeyValueFastMutableOrderedSet2 alloc] initWithContainer:object key:key];
    else if (ivar != NULL)
        proxy = [[NSKeyValueIvarMutableOrderedSet alloc] initWithContainer:object
                                                                       key:key
                                                                  variable:ivar];
    else
        proxy = [[NSKeyValueSlowMutableOrderedSet alloc] initWithContainer:object key:key];
    kv_proxy_into_cache(object, name, proxy);
    [proxy release];
    return proxy;
}
