/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSEnumerator and the enumerators of the collections. An enumerator keeps its collection until
 * it has given the last object, and raises if the collection changes before.
 */

#include "CFCollections.h"

@implementation NSEnumerator

- (id)nextObject
{
    __CFRaiseAbstract(self, _cmd, "NSEnumerator");
}

- (NSArray *)allObjects
{
    __attribute__((cleanup(__CFFreeArguments))) __CFArgumentList list = {NULL, 0, 0};
    id object;

    while ((object = [self nextObject]) != nil) {
        if (list.count == list.capacity) {
            NSUInteger const capacity = list.capacity == 0 ? 16 : list.capacity * 2;
            id *const objects = realloc(list.objects, capacity * sizeof(id));

            if (objects == NULL)
                __CFRaiseNoMemory(self, _cmd, capacity);
            list.objects = objects;
            list.capacity = capacity;
        }
        list.objects[list.count++] = object;
    }
    return [[[NSArray alloc] initWithObjects:list.objects count:list.count] autorelease];
}

- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)state
                                  objects:(id *)buffer
                                    count:(NSUInteger)length
{
    static unsigned long const never = 0;
    id object;

    /* One object at a time: the one before may live only until the next is asked for. */
    if (length == 0 || (object = [self nextObject]) == nil)
        return 0;
    state->state = 1;
    state->mutationsPtr = (unsigned long *)&never;
    state->itemsPtr = buffer;
    buffer[0] = object;
    return 1;
}

@end

#pragma mark Forwards

/* Gives what the fast enumeration of any collection gives. */
__attribute__((visibility("hidden")))
@interface __NSFastEnumerationEnumerator : NSEnumerator {
  @package
    id<NSFastEnumeration> _collection;
    NSFastEnumerationState _state;
    NSUInteger _count, _next;
    unsigned long _mutations;
    id _buffer[16];
}
@end

@implementation __NSFastEnumerationEnumerator

- (id)nextObject
{
    id object;

    if (_collection == nil)
        return nil;
    if (_next == _count) {
        BOOL const first = _state.state == 0;

        _next = 0;
        _count = [_collection countByEnumeratingWithState:&_state
                                                  objects:_buffer
                                                    count:sizeof(_buffer) / sizeof(_buffer[0])];
        if (_count == 0) {
            /* The caller still has the objects, which may have no other owner. */
            [(id)_collection autorelease];
            _collection = nil;
            return nil;
        }
        if (first)
            _mutations = *_state.mutationsPtr;
    }
    if (*_state.mutationsPtr != _mutations)
        __CFRaiseMutated(_collection);
    object = _state.itemsPtr[_next++];
    return object;
}

- (void)dealloc
{
    [(id)_collection release];
    [super dealloc];
}

@end

NSEnumerator *__CFEnumeratorOf(id<NSFastEnumeration> collection)
{
    __NSFastEnumerationEnumerator *const enumerator = __CFAllocateObject(
        [__NSFastEnumerationEnumerator class], (id)collection, @selector(objectEnumerator));

    enumerator->_collection = [(id)collection retain];
    return [enumerator autorelease];
}

#pragma mark Backwards

/* Both classes ask an array or an ordered set for its objects from the last to the first. */
__attribute__((visibility("hidden")))
@interface __NSArrayReverseEnumerator : NSEnumerator {
  @package
    NSArray *_collection;
    NSUInteger _next;
}
@end

__attribute__((visibility("hidden")))
@interface __NSOrderedSetReverseEnumerator : __NSArrayReverseEnumerator
@end

@implementation __NSArrayReverseEnumerator

- (id)nextObject
{
    if (_collection == nil)
        return nil;
    if (_next == 0) {
        [_collection autorelease];
        _collection = nil;
        return nil;
    }
    /* Objects may go while they are enumerated backwards, which is why programs do it; an index
       that is no longer there raises. */
    return [_collection objectAtIndex:--_next];
}

- (void)dealloc
{
    [_collection release];
    [super dealloc];
}

@end

@implementation __NSOrderedSetReverseEnumerator
@end

NSEnumerator *__CFReverseEnumeratorOf(id collection)
{
    BOOL const isArray = [collection isKindOfClass:[NSArray class]];
    __NSArrayReverseEnumerator *const enumerator = __CFAllocateObject(
        isArray ? [__NSArrayReverseEnumerator class] : [__NSOrderedSetReverseEnumerator class],
        collection, @selector(reverseObjectEnumerator));

    enumerator->_next = [collection count];
    enumerator->_collection = [collection retain];
    return [enumerator autorelease];
}

#pragma mark None and one

__attribute__((visibility("hidden"), objc_nonlazy_class))
@interface __NSEnumerator0 : NSEnumerator
@end

@implementation __NSEnumerator0

CF_STATIC_LIFECYCLE

- (id)nextObject
{
    return nil;
}

@end

CF_STATIC_OBJECT(emptyEnumerator, "__NSEnumerator0");

NSEnumerator *__CFEmptyEnumerator(void)
{
    return (NSEnumerator *)&emptyEnumerator;
}

__attribute__((visibility("hidden")))
@interface __NSSingleObjectEnumerator : NSEnumerator {
  @package
    id _object;
}
@end

@implementation __NSSingleObjectEnumerator

- (id)nextObject
{
    id const object = _object;

    _object = nil;
    return [object autorelease];
}

- (void)dealloc
{
    [_object release];
    [super dealloc];
}

@end

NSEnumerator *__CFSingleObjectEnumerator(id object)
{
    __NSSingleObjectEnumerator *const enumerator =
        __CFAllocateObject([__NSSingleObjectEnumerator class], object, @selector(objectEnumerator));

    enumerator->_object = [object retain];
    return [enumerator autorelease];
}
