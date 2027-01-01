/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#import "NSKeyValueProxy.h"
#import "FoundationPrivate.h"

#include <objc/message.h>
#include <objc/runtime.h>
#include <os/lock.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

/* What every proxy knows: the object it serves, which it retains, the key, and the accessors
   the object's class has for the key. They are resolved once for the class, so a proxy method
   is one message to the object and allocates nothing. */
struct kv_proxy_state {
    id container;
    struct kv_key *key;
    const struct kv_collection *accessors;
    /* The instance variable an Ivar proxy works on. */
    const struct kv_access *variable;
    uint8_t family;
};

#pragma mark Sending accessors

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

static void kv_send_insert(id object, SEL selector, id argument, NSUInteger index)
{
    ((void (*)(id, SEL, id, NSUInteger))objc_msgSend)(object, selector, argument, index);
}

static void kv_send_two_objects(id object, SEL selector, id first, id second)
{
    ((void (*)(id, SEL, id, id))objc_msgSend)(object, selector, first, second);
}

static void kv_send_replace(id object, SEL selector, NSUInteger index, id argument)
{
    ((void (*)(id, SEL, NSUInteger, id))objc_msgSend)(object, selector, index, argument);
}

#pragma mark Exceptions

static void kv_raise_count_mismatch(const char *classDesc, NSString *selectorName,
                                    NSUInteger objectsCount, NSUInteger indexesCount)
{
    _NSRaise(NSInvalidArgumentException,
             @"*** -[%s %@]: count of array (%lu) differs from count of index set (%lu)", classDesc,
             selectorName, (unsigned long)objectsCount, (unsigned long)indexesCount);
}

/* Open (entry "empty-bounds-text" of the probe requests): the text for an empty collection,
   where the upper bound below comes out as -1. */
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

#pragma mark Reading through the accessors

static NSUInteger kv_count(const struct kv_proxy_state *state)
{
    return kv_send_count(state->container, state->accessors->count);
}

/* A proxy that reads through the accessors is only made for a class that has countOf<Key> and
   one of the two indexed getters. */
static id kv_object_at_index(const struct kv_proxy_state *state, NSUInteger index)
{
    const struct kv_collection *const accessors = state->accessors;

    if (accessors->objectAtIndex != NULL)
        return kv_send_index(state->container, accessors->objectAtIndex, index);
    return [kv_send_object_arg(state->container, accessors->objectsAtIndexes,
                               [NSIndexSet indexSetWithIndex:index]) objectAtIndex:0];
}

static void kv_get_each(id proxy, id *objects, NSRange range, const char *classDesc)
{
    NSUInteger const count = [proxy count];

    if (range.location > count || range.length > count - range.location)
        kv_raise_range_beyond(classDesc, range, count);
    for (NSUInteger i = 0; i < range.length; i++)
        objects[i] = [proxy objectAtIndex:range.location + i];
}

static void kv_get_objects(const struct kv_proxy_state *state, id proxy, id *objects, NSRange range,
                           const char *classDesc)
{
    if (state->accessors->getRange != NULL)
        kv_send_get_range(state->container, state->accessors->getRange, objects, range);
    else
        kv_get_each(proxy, objects, range, classDesc);
}

/* How often a proxy asks its object for the count is part of what macOS was measured to do
   (request R68, probe foundation/kvc, the array-proxy and mutable-... lines): a program's
   countOf<Key> may be costly or may log, so the number of calls is kept the same. Where a
   function below reads the count again without using it, that is why. */

static NSArray *kv_objects_one_by_one(id proxy, NSIndexSet *indexes, const char *classDesc)
{
    NSMutableArray *const result = [NSMutableArray array];
    NSUInteger const count = [proxy count];

    if ([indexes count] != 0 && [indexes lastIndex] >= count)
        kv_raise_indexes_beyond(classDesc, @"objectsAtIndexes:", [indexes lastIndex], count);
    (void)[proxy count];
    for (NSUInteger index = [indexes firstIndex]; index != NSNotFound;
         index = [indexes indexGreaterThanIndex:index])
        [result addObject:[proxy objectAtIndex:index]];
    return result;
}

static NSArray *kv_objects_at_indexes(const struct kv_proxy_state *state, id proxy,
                                      NSIndexSet *indexes, const char *classDesc)
{
    if (state->accessors->objectsAtIndexes != NULL)
        return kv_send_object_arg(state->container, state->accessors->objectsAtIndexes, indexes);
    return kv_objects_one_by_one(proxy, indexes, classDesc);
}

/* What the key's value is now, for the proxies that have no accessors to read with. */
static id kv_current_value(const struct kv_proxy_state *state)
{
    return [state->container valueForKey:state->key->key];
}

static void kv_set_current_value(const struct kv_proxy_state *state, id value)
{
    [state->container setValue:value forKey:state->key->key];
}

/* The collection in the instance variable of an Ivar proxy, with a reference that lasts for
   the call made on it. */
static id kv_variable_value(const struct kv_proxy_state *state)
{
    return kv_read_object_ivar(state->container, state->variable);
}

/* The same for a change: an empty variable first gets a new collection of the class given.
   Open (entry "ivar-proxy-weak" of the probe requests): in a weak variable the new collection
   lives only as long as the caller's autorelease pool. */
static id kv_variable_for_change(const struct kv_proxy_state *state, Class emptyClass)
{
    id value = kv_variable_value(state);

    if (value == nil) {
        value = [[[emptyClass alloc] init] autorelease];
        kv_write_object_ivar(state->container, state->variable, value);
    }
    return value;
}

#pragma mark Live proxies

/* While a proxy is alive, asking again for the same object, key and kind answers the same
   proxy. The object must not own its proxies (a proxy retains the object, and the two would
   never be freed), so the proxies are found through one process-wide hash table that holds
   them without a reference: open addressing, keyed by the object, the key's entry and the kind,
   under one lock. A lookup takes a reference only if the proxy is not already being
   deallocated, and a proxy takes itself out in -dealloc under the same lock, so the table never
   hands out a dead one. The entry belongs to the object's class at the time, so an object whose
   class is replaced later (key-value observing does that) gets a proxy of its own. */

struct kv_live {
    id container;
    struct kv_key *key;
    id proxy;
    uint8_t family;
};

static os_unfair_lock kv_live_lock = OS_UNFAIR_LOCK_INIT;
static struct kv_live *kv_live_slots;
static size_t kv_live_capacity;
/* Slots that are not empty: live ones and the ones a proxy left. */
static size_t kv_live_filled;
static size_t kv_live_alive;

/* What the proxy field of a slot holds after its proxy is gone. */
static char kv_live_left;

static size_t kv_live_hash(id container, struct kv_key *key, int family)
{
    uintptr_t mixed =
        ((uintptr_t)(void *)container >> 4) ^ ((uintptr_t)key >> 3) ^ (uintptr_t)family;

    mixed *= (uintptr_t)0x9E3779B97F4A7C15;
    return (size_t)(mixed ^ (mixed >> (sizeof mixed * 4)));
}

static struct kv_live *kv_live_find(id container, struct kv_key *key, int family)
{
    if (kv_live_capacity == 0)
        return NULL;
    for (size_t i = kv_live_hash(container, key, family) & (kv_live_capacity - 1);;
         i = (i + 1) & (kv_live_capacity - 1)) {
        struct kv_live *const slot = &kv_live_slots[i];

        if (slot->proxy == nil)
            return NULL;
        if (slot->container == container && slot->key == key && slot->family == family)
            return slot;
    }
}

static void kv_live_place(struct kv_live *slots, size_t capacity, struct kv_live live)
{
    size_t i = kv_live_hash(live.container, live.key, live.family) & (capacity - 1);

    while (slots[i].proxy != nil)
        i = (i + 1) & (capacity - 1);
    slots[i] = live;
}

/* Adds a proxy that is not in the table. Without memory the proxy is not added; it works all
   the same and is only not found again. */
static void kv_live_add(id container, struct kv_key *key, int family, id proxy)
{
    size_t i;

    if ((kv_live_filled + 1) * 2 > kv_live_capacity) {
        size_t capacity = 64;
        struct kv_live *slots;

        while (capacity < (kv_live_alive + 1) * 4)
            capacity *= 2;
        slots = calloc(capacity, sizeof *slots);
        if (slots == NULL)
            return;
        for (size_t old = 0; old < kv_live_capacity; old++) {
            if (kv_live_slots[old].container != nil)
                kv_live_place(slots, capacity, kv_live_slots[old]);
        }
        free(kv_live_slots);
        kv_live_slots = slots;
        kv_live_capacity = capacity;
        kv_live_filled = kv_live_alive;
    }
    i = kv_live_hash(container, key, family) & (kv_live_capacity - 1);
    while (kv_live_slots[i].proxy != nil && kv_live_slots[i].container != nil)
        i = (i + 1) & (kv_live_capacity - 1);
    if (kv_live_slots[i].proxy == nil)
        kv_live_filled++;
    kv_live_slots[i] = (struct kv_live){container, key, proxy, (uint8_t)family};
    kv_live_alive++;
}

/* The end of every proxy: out of the table if it is still the one there, then the object goes. */
static void kv_proxy_dispose(id proxy, struct kv_proxy_state *state)
{
    struct kv_live *slot;

    os_unfair_lock_lock(&kv_live_lock);
    slot = kv_live_find(state->container, state->key, state->family);
    if (slot != NULL && slot->proxy == proxy) {
        /* The slot stays filled so that a search for a later one does not stop here. */
        *slot = (struct kv_live){nil, NULL, (id)(void *)&kv_live_left, 0};
        kv_live_alive--;
    }
    os_unfair_lock_unlock(&kv_live_lock);
    [state->container release];
    state->container = nil;
}

#pragma mark Collection-get proxies

@interface NSKeyValueArray : NSArray {
  @package
    struct kv_proxy_state _state;
}
@end

@implementation NSKeyValueArray

- (void)dealloc
{
    kv_proxy_dispose(self, &_state);
    [super dealloc];
}

- (NSUInteger)count
{
    return kv_count(&_state);
}

- (id)objectAtIndex:(NSUInteger)index
{
    return kv_object_at_index(&_state, index);
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    kv_get_objects(&_state, self, objects, range, "NSArray");
}

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    return kv_objects_at_indexes(&_state, self, indexes, "NSArray");
}

@end

@interface NSKeyValueSet : NSSet {
  @package
    struct kv_proxy_state _state;
}
@end

@implementation NSKeyValueSet

- (void)dealloc
{
    kv_proxy_dispose(self, &_state);
    [super dealloc];
}

- (NSUInteger)count
{
    return kv_count(&_state);
}

- (id)member:(id)object
{
    return kv_send_object_arg(_state.container, _state.accessors->member, object);
}

- (NSEnumerator *)objectEnumerator
{
    return kv_send_object(_state.container, _state.accessors->enumerator);
}

@end

@interface NSKeyValueOrderedSet : NSOrderedSet {
  @package
    struct kv_proxy_state _state;
}
@end

@implementation NSKeyValueOrderedSet

- (void)dealloc
{
    kv_proxy_dispose(self, &_state);
    [super dealloc];
}

- (NSUInteger)count
{
    return kv_count(&_state);
}

- (id)objectAtIndex:(NSUInteger)index
{
    return kv_object_at_index(&_state, index);
}

- (NSUInteger)indexOfObject:(id)object
{
    return kv_send_object_index(_state.container, _state.accessors->indexOfObject, object);
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    kv_get_objects(&_state, self, objects, range, "NSOrderedSet");
}

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    return kv_objects_at_indexes(&_state, self, indexes, "NSOrderedSet");
}

@end

#pragma mark Mutable array proxies

/* What every mutable array proxy does the same way, in terms of the four methods each kind
   has of its own: count, objectAtIndex:, insertObject:atIndex: and removeObjectAtIndex:. */
@interface NSKeyValueMutableArray : NSMutableArray {
  @package
    struct kv_proxy_state _state;
}
@end

/* `again` is how many more times the count is read after the check: once for an array, twice
   for an ordered set (measured, R68: insertMany and addMany of mutable-array and
   mutable-ordered-set). */
static void kv_check_objects_for_indexes(id proxy, NSArray *objects, NSIndexSet *indexes,
                                         const char *classDesc, NSString *selectorName, int again)
{
    NSUInteger const count = [proxy count];

    if ([objects count] != [indexes count])
        kv_raise_count_mismatch(classDesc, selectorName, [objects count], [indexes count]);
    if ([indexes count] != 0 && [indexes lastIndex] >= count + [objects count])
        kv_raise_indexes_beyond(classDesc, selectorName, [indexes lastIndex],
                                count + [objects count]);
    while (again-- > 0)
        (void)[proxy count];
}

/* The parts the array and the ordered set proxies share; `proxy` is either. */
static void kv_insert_one_by_one(id proxy, NSArray *objects, NSIndexSet *indexes,
                                 const char *classDesc, BOOL ordered)
{
    NSUInteger i = 0;

    kv_check_objects_for_indexes(proxy, objects, indexes, classDesc,
                                 @"insertObjects:atIndexes:", ordered ? 2 : 1);
    for (NSUInteger index = [indexes firstIndex]; index != NSNotFound;
         index = [indexes indexGreaterThanIndex:index]) {
        /* An ordered set reads its count before each object (measured, R68). */
        if (ordered)
            (void)[proxy count];
        [proxy insertObject:[objects objectAtIndex:i++] atIndex:index];
    }
}

/* Adding many objects is inserting them at the indexes after the last one, each through
   insertObject:atIndex: even when the class has insert<Key>:atIndexes: (measured, R68: addMany
   of by-indexes and both-forms). */
static void kv_add_one_by_one(id proxy, NSArray *objects, const char *classDesc, BOOL ordered)
{
    NSUInteger const location = [proxy count];

    kv_insert_one_by_one(
        proxy, objects,
        [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(location, [objects count])], classDesc,
        ordered);
}

static void kv_remove_one_by_one(id proxy, NSIndexSet *indexes, const char *classDesc)
{
    NSUInteger const count = [proxy count];
    NSUInteger removed = 0;

    if ([indexes count] != 0 && [indexes lastIndex] >= count)
        kv_raise_indexes_beyond(classDesc, @"removeObjectsAtIndexes:", [indexes lastIndex], count);
    (void)[proxy count];
    for (NSUInteger index = [indexes firstIndex]; index != NSNotFound;
         index = [indexes indexGreaterThanIndex:index])
        [proxy removeObjectAtIndex:index - removed++];
}

static void kv_replace_one_by_one(id proxy, NSIndexSet *indexes, NSArray *objects,
                                  const char *classDesc)
{
    NSUInteger i = 0;

    kv_check_objects_for_indexes(proxy, objects, indexes, classDesc,
                                 @"replaceObjectsAtIndexes:withObjects:", 1);
    for (NSUInteger index = [indexes firstIndex]; index != NSNotFound;
         index = [indexes indexGreaterThanIndex:index])
        [proxy replaceObjectAtIndex:index withObject:[objects objectAtIndex:i++]];
}

static void kv_exchange(id proxy, NSUInteger first, NSUInteger second, const char *classDesc)
{
    NSUInteger count = [proxy count];
    id firstObject, secondObject;

    /* Each index is checked against a count of its own (measured, R68: exchange). */
    if (first >= count)
        kv_raise_index_beyond(classDesc, @"exchangeObjectAtIndex:withObjectAtIndex:", first, count);
    count = [proxy count];
    if (second >= count)
        kv_raise_index_beyond(classDesc, @"exchangeObjectAtIndex:withObjectAtIndex:", second,
                              count);
    /* The first replacement may release what the collection held. */
    firstObject = [[[proxy objectAtIndex:first] retain] autorelease];
    secondObject = [[[proxy objectAtIndex:second] retain] autorelease];
    [proxy replaceObjectAtIndex:first withObject:secondObject];
    [proxy replaceObjectAtIndex:second withObject:firstObject];
}

@implementation NSKeyValueMutableArray

- (void)dealloc
{
    kv_proxy_dispose(self, &_state);
    [super dealloc];
}

- (void)addObject:(id)object
{
    [self insertObject:object atIndex:[self count]];
}

- (void)addObjectsFromArray:(NSArray *)array
{
    kv_add_one_by_one(self, array, "NSMutableArray", NO);
}

- (void)exchangeObjectAtIndex:(NSUInteger)first withObjectAtIndex:(NSUInteger)second
{
    kv_exchange(self, first, second, "NSMutableArray");
}

- (void)insertObjects:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    kv_insert_one_by_one(self, objects, indexes, "NSMutableArray", NO);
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

- (void)removeObjectsAtIndexes:(NSIndexSet *)indexes
{
    kv_remove_one_by_one(self, indexes, "NSMutableArray");
}

- (void)removeAllObjects
{
    NSUInteger i = [self count];

    while (i > 0)
        [self removeObjectAtIndex:--i];
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    [self removeObjectAtIndex:index];
    [self insertObject:object atIndex:index];
}

- (void)replaceObjectsAtIndexes:(NSIndexSet *)indexes withObjects:(NSArray *)objects
{
    kv_replace_one_by_one(self, indexes, objects, "NSMutableArray");
}

- (void)setArray:(NSArray *)array
{
    [self removeAllObjects];
    [self addObjectsFromArray:array];
}

@end

/* A class with an insert and a remove accessor: every change goes through them, one object at
   a time when it has that form and as a one-element index set otherwise. */
static void kv_fast_insert(const struct kv_proxy_state *state, id object, NSUInteger index)
{
    const struct kv_collection *const accessors = state->accessors;

    if (accessors->insertObject != NULL)
        kv_send_insert(state->container, accessors->insertObject, object, index);
    else
        kv_send_two_objects(state->container, accessors->insertObjects,
                            [NSArray arrayWithObject:object], [NSIndexSet indexSetWithIndex:index]);
}

static void kv_fast_remove(const struct kv_proxy_state *state, NSUInteger index)
{
    const struct kv_collection *const accessors = state->accessors;

    if (accessors->removeObjectAtIndex != NULL)
        kv_send_index_void(state->container, accessors->removeObjectAtIndex, index);
    else
        kv_send_object_arg_void(state->container, accessors->removeObjectsAtIndexes,
                                [NSIndexSet indexSetWithIndex:index]);
}

/* NO when the class has no replace accessor; the caller then removes and inserts. */
static BOOL kv_fast_replace(const struct kv_proxy_state *state, NSUInteger index, id object)
{
    const struct kv_collection *const accessors = state->accessors;

    if (accessors->replaceObject != NULL)
        kv_send_replace(state->container, accessors->replaceObject, index, object);
    else if (accessors->replaceObjects != NULL)
        kv_send_two_objects(state->container, accessors->replaceObjects,
                            [NSIndexSet indexSetWithIndex:index], [NSArray arrayWithObject:object]);
    else
        return NO;
    return YES;
}

@interface NSKeyValueFastMutableArray : NSKeyValueMutableArray
@end

@implementation NSKeyValueFastMutableArray

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    kv_fast_insert(&_state, object, index);
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    kv_fast_remove(&_state, index);
}

- (void)insertObjects:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    if (_state.accessors->insertObjects != NULL)
        kv_send_two_objects(_state.container, _state.accessors->insertObjects, objects, indexes);
    else
        [super insertObjects:objects atIndexes:indexes];
}

- (void)removeObjectsAtIndexes:(NSIndexSet *)indexes
{
    if (_state.accessors->removeObjectsAtIndexes != NULL)
        kv_send_object_arg_void(_state.container, _state.accessors->removeObjectsAtIndexes,
                                indexes);
    else
        [super removeObjectsAtIndexes:indexes];
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    if (!kv_fast_replace(&_state, index, object))
        [super replaceObjectAtIndex:index withObject:object];
}

- (void)replaceObjectsAtIndexes:(NSIndexSet *)indexes withObjects:(NSArray *)objects
{
    if (_state.accessors->replaceObjects != NULL)
        kv_send_two_objects(_state.container, _state.accessors->replaceObjects, indexes, objects);
    else
        [super replaceObjectsAtIndexes:indexes withObjects:objects];
}

@end

/* Reads with countOf<Key> and the indexed getter. */
@interface NSKeyValueFastMutableArray1 : NSKeyValueFastMutableArray
@end

@implementation NSKeyValueFastMutableArray1

- (NSUInteger)count
{
    return kv_count(&_state);
}

- (id)objectAtIndex:(NSUInteger)index
{
    return kv_object_at_index(&_state, index);
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    kv_get_objects(&_state, self, objects, range, "NSMutableArray");
}

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    return kv_objects_at_indexes(&_state, self, indexes, "NSMutableArray");
}

@end

/* Reads the key's value, for a class that has no reading accessors. */
@interface NSKeyValueFastMutableArray2 : NSKeyValueFastMutableArray
@end

@implementation NSKeyValueFastMutableArray2

- (NSUInteger)count
{
    return [kv_current_value(&_state) count];
}

- (id)objectAtIndex:(NSUInteger)index
{
    return [kv_current_value(&_state) objectAtIndex:index];
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    [kv_current_value(&_state) getObjects:objects range:range];
}

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    return [kv_current_value(&_state) objectsAtIndexes:indexes];
}

@end

/* Reads the key's value and writes a changed copy back with setValue:forKey:. */
@interface NSKeyValueSlowMutableArray : NSKeyValueMutableArray
@end

static id kv_slow_array_value(id proxy, SEL command, const struct kv_proxy_state *state)
{
    id const value = kv_current_value(state);

    if (value == nil)
        _NSRaise(NSInternalInconsistencyException,
                 @"*** -[%s %@]: value for key %@ of object %p is nil", object_getClassName(proxy),
                 NSStringFromSelector(command), state->key->key, (void *)state->container);
    return value;
}

/* The copy is autoreleased: the change made on it, or the set that follows, may raise. */
static NSMutableArray *kv_slow_array_copy(id proxy, SEL command, const struct kv_proxy_state *state)
{
    return [[kv_slow_array_value(proxy, command, state) mutableCopy] autorelease];
}

@implementation NSKeyValueSlowMutableArray

- (NSUInteger)count
{
    return [kv_slow_array_value(self, _cmd, &_state) count];
}

- (id)objectAtIndex:(NSUInteger)index
{
    return [kv_slow_array_value(self, _cmd, &_state) objectAtIndex:index];
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    [kv_slow_array_value(self, _cmd, &_state) getObjects:objects range:range];
}

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    return [kv_slow_array_value(self, _cmd, &_state) objectsAtIndexes:indexes];
}

- (void)addObject:(id)object
{
    NSMutableArray *const value = kv_slow_array_copy(self, _cmd, &_state);

    [value addObject:object];
    kv_set_current_value(&_state, value);
}

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    NSMutableArray *const value = kv_slow_array_copy(self, _cmd, &_state);

    [value insertObject:object atIndex:index];
    kv_set_current_value(&_state, value);
}

- (void)insertObjects:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    NSMutableArray *const value = kv_slow_array_copy(self, _cmd, &_state);

    [value insertObjects:objects atIndexes:indexes];
    kv_set_current_value(&_state, value);
}

- (void)removeLastObject
{
    NSMutableArray *const value = kv_slow_array_copy(self, _cmd, &_state);

    [value removeLastObject];
    kv_set_current_value(&_state, value);
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    NSMutableArray *const value = kv_slow_array_copy(self, _cmd, &_state);

    [value removeObjectAtIndex:index];
    kv_set_current_value(&_state, value);
}

- (void)removeObjectsAtIndexes:(NSIndexSet *)indexes
{
    NSMutableArray *const value = kv_slow_array_copy(self, _cmd, &_state);

    [value removeObjectsAtIndexes:indexes];
    kv_set_current_value(&_state, value);
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    NSMutableArray *const value = kv_slow_array_copy(self, _cmd, &_state);

    [value replaceObjectAtIndex:index withObject:object];
    kv_set_current_value(&_state, value);
}

- (void)replaceObjectsAtIndexes:(NSIndexSet *)indexes withObjects:(NSArray *)objects
{
    NSMutableArray *const value = kv_slow_array_copy(self, _cmd, &_state);

    [value replaceObjectsAtIndexes:indexes withObjects:objects];
    kv_set_current_value(&_state, value);
}

@end

/* Works on the collection in the object's instance variable, in place. */
@interface NSKeyValueIvarMutableArray : NSKeyValueMutableArray
@end

@implementation NSKeyValueIvarMutableArray

- (NSUInteger)count
{
    return [kv_variable_value(&_state) count];
}

- (id)objectAtIndex:(NSUInteger)index
{
    return [kv_variable_value(&_state) objectAtIndex:index];
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    [kv_variable_value(&_state) getObjects:objects range:range];
}

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    return [kv_variable_value(&_state) objectsAtIndexes:indexes];
}

- (void)addObject:(id)object
{
    [kv_variable_for_change(&_state, [NSMutableArray class]) addObject:object];
}

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    [kv_variable_for_change(&_state, [NSMutableArray class]) insertObject:object atIndex:index];
}

- (void)insertObjects:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    [kv_variable_for_change(&_state, [NSMutableArray class]) insertObjects:objects
                                                                 atIndexes:indexes];
}

- (void)removeLastObject
{
    [kv_variable_for_change(&_state, [NSMutableArray class]) removeLastObject];
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    [kv_variable_for_change(&_state, [NSMutableArray class]) removeObjectAtIndex:index];
}

- (void)removeObjectsAtIndexes:(NSIndexSet *)indexes
{
    [kv_variable_for_change(&_state, [NSMutableArray class]) removeObjectsAtIndexes:indexes];
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    [kv_variable_for_change(&_state, [NSMutableArray class]) replaceObjectAtIndex:index
                                                                       withObject:object];
}

- (void)replaceObjectsAtIndexes:(NSIndexSet *)indexes withObjects:(NSArray *)objects
{
    [kv_variable_for_change(&_state, [NSMutableArray class]) replaceObjectsAtIndexes:indexes
                                                                         withObjects:objects];
}

@end

#pragma mark Mutable set proxies

/* What every mutable set proxy does the same way, in terms of count, member:,
   objectEnumerator, addObject: and removeObject: of each kind. */
@interface NSKeyValueMutableSet : NSMutableSet {
  @package
    struct kv_proxy_state _state;
}
@end

/* The members as they are now; a change made while walking the proxy itself would disturb
   the walk. One walk is the count, the enumerator and member: for each object it gives
   (measured, R68: intersect, setSet and removeAll of mutable-set objects and sets). */
static NSArray *kv_members(NSSet *proxy)
{
    NSMutableArray *const result = [NSMutableArray arrayWithCapacity:[proxy count]];
    NSEnumerator *const walk = [proxy objectEnumerator];

    for (id object; (object = [walk nextObject]) != nil;) {
        id const member = [proxy member:object];

        if (member != nil)
            [result addObject:member];
    }
    return result;
}

@implementation NSKeyValueMutableSet

- (void)dealloc
{
    kv_proxy_dispose(self, &_state);
    [super dealloc];
}

- (void)addObjectsFromArray:(NSArray *)array
{
    for (id object in array)
        [self addObject:object];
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
    NSArray *members;

    /* macOS walks the members twice before it removes any (measured, R68). */
    (void)kv_members(self);
    members = kv_members(self);
    for (id object in members) {
        if (![set containsObject:object])
            [self removeObject:object];
    }
}

/* setSet: and removeAllObjects read the count once more before their walk (measured, R68). */
- (void)setSet:(NSSet *)set
{
    NSArray *old;
    NSSet *before;

    (void)[self count];
    old = kv_members(self);
    before = [NSSet setWithArray:old];

    for (id object in old) {
        if (![set containsObject:object])
            [self removeObject:object];
    }
    for (id object in set) {
        if (![before containsObject:object])
            [self addObject:object];
    }
}

- (void)removeAllObjects
{
    (void)[self count];
    for (id object in kv_members(self))
        [self removeObject:object];
}

@end

/* A class with an add and a remove accessor. */
@interface NSKeyValueFastMutableSet : NSKeyValueMutableSet
@end

@implementation NSKeyValueFastMutableSet

- (void)addObject:(id)object
{
    if (_state.accessors->addObject != NULL)
        kv_send_object_arg_void(_state.container, _state.accessors->addObject, object);
    else
        kv_send_object_arg_void(_state.container, _state.accessors->addSet,
                                [NSSet setWithObject:object]);
}

- (void)removeObject:(id)object
{
    if (_state.accessors->removeObject != NULL)
        kv_send_object_arg_void(_state.container, _state.accessors->removeObject, object);
    else
        kv_send_object_arg_void(_state.container, _state.accessors->removeSet,
                                [NSSet setWithObject:object]);
}

- (void)addObjectsFromArray:(NSArray *)array
{
    if (_state.accessors->addSet != NULL)
        kv_send_object_arg_void(_state.container, _state.accessors->addSet,
                                [NSSet setWithArray:array]);
    else
        [super addObjectsFromArray:array];
}

- (void)unionSet:(NSSet *)set
{
    if (_state.accessors->addSet != NULL)
        kv_send_object_arg_void(_state.container, _state.accessors->addSet, set);
    else
        [super unionSet:set];
}

- (void)minusSet:(NSSet *)set
{
    if (_state.accessors->removeSet != NULL)
        kv_send_object_arg_void(_state.container, _state.accessors->removeSet, set);
    else
        [super minusSet:set];
}

- (void)intersectSet:(NSSet *)set
{
    if (_state.accessors->intersectSet != NULL)
        kv_send_object_arg_void(_state.container, _state.accessors->intersectSet, set);
    else
        [super intersectSet:set];
}

- (void)setSet:(NSSet *)set
{
    if (_state.accessors->setSet != NULL)
        kv_send_object_arg_void(_state.container, _state.accessors->setSet, set);
    else
        [super setSet:set];
}

- (void)removeAllObjects
{
    if (_state.accessors->setSet != NULL)
        kv_send_object_arg_void(_state.container, _state.accessors->setSet, [NSSet set]);
    else
        [super removeAllObjects];
}

@end

@interface NSKeyValueFastMutableSet1 : NSKeyValueFastMutableSet
@end

@implementation NSKeyValueFastMutableSet1

- (NSUInteger)count
{
    return kv_count(&_state);
}

- (id)member:(id)object
{
    return kv_send_object_arg(_state.container, _state.accessors->member, object);
}

- (NSEnumerator *)objectEnumerator
{
    return kv_send_object(_state.container, _state.accessors->enumerator);
}

@end

@interface NSKeyValueFastMutableSet2 : NSKeyValueFastMutableSet
@end

@implementation NSKeyValueFastMutableSet2

- (NSUInteger)count
{
    return [kv_current_value(&_state) count];
}

- (id)member:(id)object
{
    return [kv_current_value(&_state) member:object];
}

- (NSEnumerator *)objectEnumerator
{
    return [kv_current_value(&_state) objectEnumerator];
}

@end

@interface NSKeyValueSlowMutableSet : NSKeyValueMutableSet
@end

/* A copy of the key's value to change, or an empty collection when the value is nil. */
static id kv_slow_copy(const struct kv_proxy_state *state, Class emptyClass)
{
    id const value = kv_current_value(state);

    return value != nil ? [[value mutableCopy] autorelease]
                        : [[[emptyClass alloc] init] autorelease];
}

@implementation NSKeyValueSlowMutableSet

- (NSUInteger)count
{
    return [kv_current_value(&_state) count];
}

- (id)member:(id)object
{
    return [kv_current_value(&_state) member:object];
}

- (NSEnumerator *)objectEnumerator
{
    id const value = kv_current_value(&_state);

    return value != nil ? [value objectEnumerator] : [[NSSet set] objectEnumerator];
}

- (void)addObject:(id)object
{
    NSMutableSet *const value = kv_slow_copy(&_state, [NSMutableSet class]);

    [value addObject:object];
    kv_set_current_value(&_state, value);
}

- (void)addObjectsFromArray:(NSArray *)array
{
    NSMutableSet *const value = kv_slow_copy(&_state, [NSMutableSet class]);

    [value addObjectsFromArray:array];
    kv_set_current_value(&_state, value);
}

- (void)unionSet:(NSSet *)set
{
    NSMutableSet *const value = kv_slow_copy(&_state, [NSMutableSet class]);

    [value unionSet:set];
    kv_set_current_value(&_state, value);
}

- (void)minusSet:(NSSet *)set
{
    NSMutableSet *const value = kv_slow_copy(&_state, [NSMutableSet class]);

    [value minusSet:set];
    kv_set_current_value(&_state, value);
}

- (void)intersectSet:(NSSet *)set
{
    NSMutableSet *const value = kv_slow_copy(&_state, [NSMutableSet class]);

    [value intersectSet:set];
    kv_set_current_value(&_state, value);
}

- (void)removeObject:(id)object
{
    NSMutableSet *const value = kv_slow_copy(&_state, [NSMutableSet class]);

    [value removeObject:object];
    kv_set_current_value(&_state, value);
}

/* Measured, R68 (mutable-set setter and nothing): the value is read before it is replaced when
   the class has a way to read the key, and a class with neither raises for the set, not for
   the get.
   Open (entry "slow-set-read" of the probe requests): what "a way to read" is for a class that
   answers valueForUndefinedKey: itself; here it is what valueForKey: finds without that
   method. */
- (void)setSet:(NSSet *)set
{
    if (kv_key_getter(_state.key)->via != KVViaUndefined)
        (void)kv_current_value(&_state);
    kv_set_current_value(&_state, set);
}

- (void)removeAllObjects
{
    [self setSet:[NSSet set]];
}

@end

@interface NSKeyValueIvarMutableSet : NSKeyValueMutableSet
@end

@implementation NSKeyValueIvarMutableSet

- (NSUInteger)count
{
    return [kv_variable_value(&_state) count];
}

- (id)member:(id)object
{
    return [kv_variable_value(&_state) member:object];
}

- (NSEnumerator *)objectEnumerator
{
    return [kv_variable_value(&_state) objectEnumerator];
}

- (void)addObject:(id)object
{
    [kv_variable_for_change(&_state, [NSMutableSet class]) addObject:object];
}

- (void)removeObject:(id)object
{
    [kv_variable_for_change(&_state, [NSMutableSet class]) removeObject:object];
}

- (void)addObjectsFromArray:(NSArray *)array
{
    [kv_variable_for_change(&_state, [NSMutableSet class]) addObjectsFromArray:array];
}

- (void)unionSet:(NSSet *)set
{
    [kv_variable_for_change(&_state, [NSMutableSet class]) unionSet:set];
}

- (void)minusSet:(NSSet *)set
{
    [kv_variable_for_change(&_state, [NSMutableSet class]) minusSet:set];
}

- (void)intersectSet:(NSSet *)set
{
    [kv_variable_for_change(&_state, [NSMutableSet class]) intersectSet:set];
}

- (void)setSet:(NSSet *)set
{
    [kv_variable_for_change(&_state, [NSMutableSet class]) setSet:set];
}

- (void)removeAllObjects
{
    [kv_variable_for_change(&_state, [NSMutableSet class]) removeAllObjects];
}

@end

#pragma mark Mutable ordered set proxies

/* What every mutable ordered set proxy does the same way, in terms of count, objectAtIndex:,
   indexOfObject:, insertObject:atIndex: and removeObjectAtIndex: of each kind. */
@interface NSKeyValueMutableOrderedSet : NSMutableOrderedSet {
  @package
    struct kv_proxy_state _state;
}
@end

@implementation NSKeyValueMutableOrderedSet

- (void)dealloc
{
    kv_proxy_dispose(self, &_state);
    [super dealloc];
}

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    return kv_objects_one_by_one(self, indexes, "NSOrderedSet");
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    kv_get_each(self, objects, range, "NSOrderedSet");
}

- (void)addObject:(id)object
{
    [self insertObject:object atIndex:[self count]];
}

- (void)addObjectsFromArray:(NSArray *)array
{
    kv_add_one_by_one(self, array, "NSMutableOrderedSet", YES);
}

- (void)insertObjects:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    kv_insert_one_by_one(self, objects, indexes, "NSMutableOrderedSet", YES);
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    [self removeObjectAtIndex:index];
    [self insertObject:object atIndex:index];
}

- (void)replaceObjectsAtIndexes:(NSIndexSet *)indexes withObjects:(NSArray *)objects
{
    kv_replace_one_by_one(self, indexes, objects, "NSMutableOrderedSet");
}

- (void)removeObjectsAtIndexes:(NSIndexSet *)indexes
{
    kv_remove_one_by_one(self, indexes, "NSMutableOrderedSet");
}

- (void)exchangeObjectAtIndex:(NSUInteger)first withObjectAtIndex:(NSUInteger)second
{
    kv_exchange(self, first, second, "NSMutableOrderedSet");
}

- (void)removeObject:(id)object
{
    NSUInteger const index = [self indexOfObject:object];

    if (index != NSNotFound)
        [self removeObjectAtIndex:index];
}

- (void)removeAllObjects
{
    for (NSUInteger i = [self count]; i > 0;)
        [self removeObjectAtIndex:--i];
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
    NSUInteger const count = [self count];
    NSArray *const snapshot =
        [self objectsAtIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, count)]];

    for (id object in snapshot) {
        if (![set containsObject:object])
            [self removeObject:object];
    }
}

@end

@interface NSKeyValueFastMutableOrderedSet : NSKeyValueMutableOrderedSet
@end

@implementation NSKeyValueFastMutableOrderedSet

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    kv_fast_insert(&_state, object, index);
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    kv_fast_remove(&_state, index);
}

- (void)insertObjects:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    if (_state.accessors->insertObjects != NULL)
        kv_send_two_objects(_state.container, _state.accessors->insertObjects, objects, indexes);
    else
        [super insertObjects:objects atIndexes:indexes];
}

- (void)removeObjectsAtIndexes:(NSIndexSet *)indexes
{
    if (_state.accessors->removeObjectsAtIndexes != NULL)
        kv_send_object_arg_void(_state.container, _state.accessors->removeObjectsAtIndexes,
                                indexes);
    else
        [super removeObjectsAtIndexes:indexes];
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    if (!kv_fast_replace(&_state, index, object))
        [super replaceObjectAtIndex:index withObject:object];
}

- (void)replaceObjectsAtIndexes:(NSIndexSet *)indexes withObjects:(NSArray *)objects
{
    if (_state.accessors->replaceObjects != NULL)
        kv_send_two_objects(_state.container, _state.accessors->replaceObjects, indexes, objects);
    else
        [super replaceObjectsAtIndexes:indexes withObjects:objects];
}

- (void)intersectSet:(NSSet *)set
{
    if (_state.accessors->intersectSet != NULL)
        kv_send_object_arg_void(_state.container, _state.accessors->intersectSet, set);
    else
        [super intersectSet:set];
}

@end

@interface NSKeyValueFastMutableOrderedSet1 : NSKeyValueFastMutableOrderedSet
@end

@implementation NSKeyValueFastMutableOrderedSet1

- (NSUInteger)count
{
    return kv_count(&_state);
}

- (id)objectAtIndex:(NSUInteger)index
{
    return kv_object_at_index(&_state, index);
}

- (NSUInteger)indexOfObject:(id)object
{
    return kv_send_object_index(_state.container, _state.accessors->indexOfObject, object);
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    kv_get_objects(&_state, self, objects, range, "NSOrderedSet");
}

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    return kv_objects_at_indexes(&_state, self, indexes, "NSOrderedSet");
}

@end

@interface NSKeyValueFastMutableOrderedSet2 : NSKeyValueFastMutableOrderedSet
@end

@implementation NSKeyValueFastMutableOrderedSet2

- (NSUInteger)count
{
    return [kv_current_value(&_state) count];
}

- (id)objectAtIndex:(NSUInteger)index
{
    return [kv_current_value(&_state) objectAtIndex:index];
}

- (NSUInteger)indexOfObject:(id)object
{
    id const value = kv_current_value(&_state);

    return value != nil ? [value indexOfObject:object] : NSNotFound;
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    [kv_current_value(&_state) getObjects:objects range:range];
}

@end

@interface NSKeyValueSlowMutableOrderedSet : NSKeyValueMutableOrderedSet
@end

@implementation NSKeyValueSlowMutableOrderedSet

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    NSUInteger const count = [self count];

    if ([indexes count] > 0 && [indexes lastIndex] >= count)
        kv_raise_indexes_beyond("NSOrderedSet", @"objectsAtIndexes:", [indexes lastIndex], count);
    return [kv_current_value(&_state) objectsAtIndexes:indexes];
}

- (NSUInteger)count
{
    return [kv_current_value(&_state) count];
}

- (id)objectAtIndex:(NSUInteger)index
{
    return [kv_current_value(&_state) objectAtIndex:index];
}

- (NSUInteger)indexOfObject:(id)object
{
    id const value = kv_current_value(&_state);

    return value != nil ? [value indexOfObject:object] : NSNotFound;
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    [kv_current_value(&_state) getObjects:objects range:range];
}

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    NSMutableOrderedSet *const value = kv_slow_copy(&_state, [NSMutableOrderedSet class]);

    [value insertObject:object atIndex:index];
    kv_set_current_value(&_state, value);
}

- (void)insertObjects:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    NSMutableOrderedSet *const value = kv_slow_copy(&_state, [NSMutableOrderedSet class]);

    [value insertObjects:objects atIndexes:indexes];
    kv_set_current_value(&_state, value);
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    NSMutableOrderedSet *const value = kv_slow_copy(&_state, [NSMutableOrderedSet class]);

    [value removeObjectAtIndex:index];
    kv_set_current_value(&_state, value);
}

- (void)removeObjectsAtIndexes:(NSIndexSet *)indexes
{
    NSMutableOrderedSet *const value = kv_slow_copy(&_state, [NSMutableOrderedSet class]);

    [value removeObjectsAtIndexes:indexes];
    kv_set_current_value(&_state, value);
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    NSMutableOrderedSet *const value = kv_slow_copy(&_state, [NSMutableOrderedSet class]);

    [value replaceObjectAtIndex:index withObject:object];
    kv_set_current_value(&_state, value);
}

- (void)replaceObjectsAtIndexes:(NSIndexSet *)indexes withObjects:(NSArray *)objects
{
    NSMutableOrderedSet *const value = kv_slow_copy(&_state, [NSMutableOrderedSet class]);

    [value replaceObjectsAtIndexes:indexes withObjects:objects];
    kv_set_current_value(&_state, value);
}

/* Two replacements cannot exchange members of a real ordered set: the second object is still
   a member when it is put in the first place. */
- (void)exchangeObjectAtIndex:(NSUInteger)first withObjectAtIndex:(NSUInteger)second
{
    NSMutableOrderedSet *const value = kv_slow_copy(&_state, [NSMutableOrderedSet class]);

    [value exchangeObjectAtIndex:first withObjectAtIndex:second];
    kv_set_current_value(&_state, value);
}

- (void)removeAllObjects
{
    NSUInteger const count = [kv_current_value(&_state) count];

    if (count > 0)
        [self removeObjectsAtIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, count)]];
}

@end

@interface NSKeyValueIvarMutableOrderedSet : NSKeyValueMutableOrderedSet
@end

@implementation NSKeyValueIvarMutableOrderedSet

- (NSUInteger)count
{
    return [kv_variable_value(&_state) count];
}

- (id)objectAtIndex:(NSUInteger)index
{
    return [kv_variable_value(&_state) objectAtIndex:index];
}

- (NSUInteger)indexOfObject:(id)object
{
    id const value = kv_variable_value(&_state);

    return value != nil ? [value indexOfObject:object] : NSNotFound;
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    [kv_variable_value(&_state) getObjects:objects range:range];
}

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    [kv_variable_for_change(&_state, [NSMutableOrderedSet class]) insertObject:object
                                                                       atIndex:index];
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    [kv_variable_for_change(&_state, [NSMutableOrderedSet class]) removeObjectAtIndex:index];
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    [kv_variable_for_change(&_state, [NSMutableOrderedSet class]) replaceObjectAtIndex:index
                                                                            withObject:object];
}

/* The rest goes to the ordered set as a whole, which knows its members. */
- (void)addObject:(id)object
{
    [kv_variable_for_change(&_state, [NSMutableOrderedSet class]) addObject:object];
}

- (void)addObjectsFromArray:(NSArray *)array
{
    [kv_variable_for_change(&_state, [NSMutableOrderedSet class]) addObjectsFromArray:array];
}

- (void)insertObjects:(NSArray *)objects atIndexes:(NSIndexSet *)indexes
{
    [kv_variable_for_change(&_state, [NSMutableOrderedSet class]) insertObjects:objects
                                                                      atIndexes:indexes];
}

- (void)removeObjectsAtIndexes:(NSIndexSet *)indexes
{
    [kv_variable_for_change(&_state, [NSMutableOrderedSet class]) removeObjectsAtIndexes:indexes];
}

- (void)replaceObjectsAtIndexes:(NSIndexSet *)indexes withObjects:(NSArray *)objects
{
    [kv_variable_for_change(&_state, [NSMutableOrderedSet class]) replaceObjectsAtIndexes:indexes
                                                                              withObjects:objects];
}

- (void)exchangeObjectAtIndex:(NSUInteger)first withObjectAtIndex:(NSUInteger)second
{
    [kv_variable_for_change(&_state, [NSMutableOrderedSet class]) exchangeObjectAtIndex:first
                                                                      withObjectAtIndex:second];
}

- (void)removeObject:(id)object
{
    [kv_variable_for_change(&_state, [NSMutableOrderedSet class]) removeObject:object];
}

- (void)removeAllObjects
{
    [kv_variable_for_change(&_state, [NSMutableOrderedSet class]) removeAllObjects];
}

- (void)unionSet:(NSSet *)set
{
    [kv_variable_for_change(&_state, [NSMutableOrderedSet class]) unionSet:set];
}

- (void)minusSet:(NSSet *)set
{
    [kv_variable_for_change(&_state, [NSMutableOrderedSet class]) minusSet:set];
}

- (void)intersectSet:(NSSet *)set
{
    [kv_variable_for_change(&_state, [NSMutableOrderedSet class]) intersectSet:set];
}

- (NSArray *)objectsAtIndexes:(NSIndexSet *)indexes
{
    return [kv_variable_value(&_state) objectsAtIndexes:indexes];
}

@end

#pragma mark Proxy selection

/* The instance variable a mutable proxy works on in place, as the documented search of
   mutableArrayValueForKey: has it: after the insert and remove accessors comes a setter method
   (the Slow proxy), and only a class without one that lets its instance variables be accessed
   gets the Ivar proxy. A getter plays no part in the choice.
   Open (entry "ivar-proxy-with-getter" of the probe requests): macOS was measured with a
   getter and no variable, and with a variable and no getter, but not with both. */
static const struct kv_access *kv_proxy_variable(struct kv_key *key)
{
    const struct kv_access *const setter = kv_key_setter(key);

    return setter->via == KVViaIvar && setter->code == '@' ? setter : NULL;
}

static struct kv_proxy_state *kv_state_of(id proxy, int family)
{
    switch (family) {
    case KVFamilyArray:
        return &((NSKeyValueArray *)proxy)->_state;
    case KVFamilySet:
        return &((NSKeyValueSet *)proxy)->_state;
    case KVFamilyOrderedSet:
        return &((NSKeyValueOrderedSet *)proxy)->_state;
    case KVFamilyMutableArray:
        return &((NSKeyValueMutableArray *)proxy)->_state;
    case KVFamilyMutableSet:
        return &((NSKeyValueMutableSet *)proxy)->_state;
    default:
        return &((NSKeyValueMutableOrderedSet *)proxy)->_state;
    }
}

/* A new proxy with a reference for the caller. This is the one place that decides which class
   serves an object, a key and a kind; a proxy that tells observers about changes would be
   chosen here from the object's class. */
static id kv_proxy_make(id container, struct kv_key *key, int family)
{
    const struct kv_collection *const accessors = kv_key_collection(key);
    const struct kv_access *variable = NULL;
    BOOL const indexed = accessors->count != NULL &&
                         (accessors->objectAtIndex != NULL || accessors->objectsAtIndexes != NULL);
    BOOL const inserts =
        (accessors->insertObject != NULL || accessors->insertObjects != NULL) &&
        (accessors->removeObjectAtIndex != NULL || accessors->removeObjectsAtIndexes != NULL);
    struct kv_proxy_state *state;
    Class cls;
    id proxy;

    switch (family) {
    case KVFamilyArray:
        cls = [NSKeyValueArray class];
        break;
    case KVFamilySet:
        cls = [NSKeyValueSet class];
        break;
    case KVFamilyOrderedSet:
        cls = [NSKeyValueOrderedSet class];
        break;
    case KVFamilyMutableArray:
        if (inserts)
            cls =
                indexed ? [NSKeyValueFastMutableArray1 class] : [NSKeyValueFastMutableArray2 class];
        else if ((variable = kv_proxy_variable(key)) != NULL)
            cls = [NSKeyValueIvarMutableArray class];
        else
            cls = [NSKeyValueSlowMutableArray class];
        break;
    case KVFamilyMutableSet:
        if ((accessors->addObject != NULL || accessors->addSet != NULL) &&
            (accessors->removeObject != NULL || accessors->removeSet != NULL))
            cls = accessors->count != NULL && accessors->enumerator != NULL &&
                          accessors->member != NULL
                      ? [NSKeyValueFastMutableSet1 class]
                      : [NSKeyValueFastMutableSet2 class];
        else if ((variable = kv_proxy_variable(key)) != NULL)
            cls = [NSKeyValueIvarMutableSet class];
        else
            cls = [NSKeyValueSlowMutableSet class];
        break;
    default:
        if (inserts)
            cls = indexed && accessors->indexOfObject != NULL
                      ? [NSKeyValueFastMutableOrderedSet1 class]
                      : [NSKeyValueFastMutableOrderedSet2 class];
        else if ((variable = kv_proxy_variable(key)) != NULL)
            cls = [NSKeyValueIvarMutableOrderedSet class];
        else
            cls = [NSKeyValueSlowMutableOrderedSet class];
        break;
    }
    proxy = [[cls alloc] init];
    state = kv_state_of(proxy, family);
    state->container = [container retain];
    state->key = key;
    state->accessors = accessors;
    state->variable = variable;
    state->family = (uint8_t)family;
    return proxy;
}

static id kv_proxy_obtain(id container, struct kv_key *key, int family)
{
    struct kv_live *slot;
    id proxy = nil;
    id made;

    os_unfair_lock_lock(&kv_live_lock);
    slot = kv_live_find(container, key, family);
    if (slot != NULL && _objc_rootTryRetain(slot->proxy))
        proxy = slot->proxy;
    os_unfair_lock_unlock(&kv_live_lock);
    if (proxy != nil)
        return [proxy autorelease];

    /* Made without the lock: making one runs the classes' own code. */
    made = kv_proxy_make(container, key, family);
    os_unfair_lock_lock(&kv_live_lock);
    slot = kv_live_find(container, key, family);
    if (slot != NULL && _objc_rootTryRetain(slot->proxy))
        proxy = slot->proxy;
    else if (slot != NULL)
        /* The one in the table is being deallocated and waits for the lock to leave. */
        slot->proxy = made;
    else
        kv_live_add(container, key, family, made);
    os_unfair_lock_unlock(&kv_live_lock);
    if (proxy == nil)
        return [made autorelease];
    /* Another thread was first; everybody gets its proxy. */
    [made release];
    return [proxy autorelease];
}

id kv_collection_get_proxy(id object, struct kv_key *entry, int family)
{
    return kv_proxy_obtain(object, entry, family);
}

id kv_mutable_proxy(id object, NSString *key, int family)
{
    return kv_proxy_obtain(object, kv_key_of_object(object, key), family);
}
