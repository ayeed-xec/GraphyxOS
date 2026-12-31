/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The methods of an array whose storage is a CFArray, for the implementations of __NSArrayM and
 * __NSCFArray in NSArray.m. No function called here sends a message to the array. Only an array
 * of a CF function can be immutable, which each mutating method asks.
 */

CF_STORAGE_LIFECYCLE(_kCFRuntimeIDCFArray)

- (NSUInteger)count
{
    return (NSUInteger)_CFNonObjCArrayGetCount((CFArrayRef)self);
}

- (id)objectAtIndex:(NSUInteger)index
{
    Boolean outside = false;
    id const object =
        (id)_CFArrayCheckAndGetValueAtIndex((CFArrayRef)self, (CFIndex)index, &outside);

    if (outside)
        __CFRaiseIndex(self, _cmd, index, [self count]);
    return object;
}

- (id)objectAtIndexedSubscript:(NSUInteger)index
{
    Boolean outside = false;
    id const object =
        (id)_CFArrayCheckAndGetValueAtIndex((CFArrayRef)self, (CFIndex)index, &outside);

    if (outside)
        __CFRaiseIndex(self, _cmd, index, [self count]);
    return object;
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    __CFCheckRange(self, _cmd, range, [self count]);
    if (range.length > 0)
        memcpy(objects, _CFArrayGetValuesPtr((CFArrayRef)self) + range.location,
               range.length * sizeof(id));
}

- (id const *)__contiguousObjects
{
    return (id const *)_CFArrayGetValuesPtr((CFArrayRef)self);
}

- (unsigned long const *)__mutations
{
    return _CFArrayGetMutationsPtr((CFArrayRef)self);
}

- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)state
                                  objects:(id *)buffer
                                    count:(NSUInteger)length
{
    (void)buffer;
    (void)length;
    return __CFEnumerateList([self __contiguousObjects], [self count], [self __mutations], state);
}

#pragma mark Changes

- (void)addObject:(id)object
{
    CHECK_MUTABLE;
    if (object == nil)
        __CFRaiseNil(self, @selector(insertObject:atIndex:), "object");
    replace(self, _cmd, NSMakeRange([self count], 0), &object, 1);
}

- (void)insertObject:(id)object atIndex:(NSUInteger)index
{
    NSUInteger const count = [self count];

    CHECK_MUTABLE;
    if (object == nil)
        __CFRaiseNil(self, _cmd, "object");
    if (index > count)
        __CFRaiseIndex(self, _cmd, index, count);
    replace(self, _cmd, NSMakeRange(index, 0), &object, 1);
}

- (void)removeObjectAtIndex:(NSUInteger)index
{
    NSUInteger const count = [self count];

    CHECK_MUTABLE;
    if (index >= count)
        __CFRaiseIndex(self, _cmd, index, count);
    replace(self, _cmd, NSMakeRange(index, 1), NULL, 0);
}

- (void)removeLastObject
{
    NSUInteger const count = [self count];

    CHECK_MUTABLE;
    if (count > 0)
        replace(self, _cmd, NSMakeRange(count - 1, 1), NULL, 0);
}

- (void)removeAllObjects
{
    CHECK_MUTABLE;
    _CFArrayRemoveAllValues((CFMutableArrayRef)self);
}

- (void)removeObjectsInRange:(NSRange)range
{
    CHECK_MUTABLE;
    __CFCheckRange(self, _cmd, range, [self count]);
    if (range.length > 0)
        replace(self, _cmd, range, NULL, 0);
}

- (void)replaceObjectAtIndex:(NSUInteger)index withObject:(id)object
{
    NSUInteger const count = [self count];

    CHECK_MUTABLE;
    if (object == nil)
        __CFRaiseNil(self, _cmd, "object");
    if (index >= count)
        __CFRaiseIndex(self, _cmd, index, count);
    replace(self, _cmd, NSMakeRange(index, 1), &object, 1);
}

- (void)setObject:(id)object atIndexedSubscript:(NSUInteger)index
{
    NSUInteger const count = [self count];

    CHECK_MUTABLE;
    if (object == nil)
        __CFRaiseNil(self, _cmd, "object");
    if (index > count)
        __CFRaiseIndex(self, _cmd, index, count);
    replace(self, _cmd, NSMakeRange(index, index < count ? 1 : 0), &object, 1);
}

- (void)replaceObjectsInRange:(NSRange)range withObjects:(id *)objects count:(NSUInteger)count
{
    CHECK_MUTABLE;
    __CFCheckRange(self, _cmd, range, [self count]);
    __CFCheckObjects(self, _cmd, objects, count);
    if (range.length > 0 || count > 0)
        replace(self, _cmd, range, objects, count);
}

- (void)exchangeObjectAtIndex:(NSUInteger)first withObjectAtIndex:(NSUInteger)second
{
    NSUInteger const count = [self count];
    id *const objects = (id *)[self __contiguousObjects];

    CHECK_MUTABLE;
    if (first >= count || second >= count)
        __CFRaiseIndex(self, _cmd, first >= count ? first : second, count);
    id const object = objects[first];
    objects[first] = objects[second];
    objects[second] = object;
    ++*_CFArrayGetMutationsPtr((CFArrayRef)self);
}

- (void)__keepObjects:(BOOL (^)(id object))test inRange:(NSRange)range
{
    NSUInteger const count = [self count];
    unsigned long const mutations = *[self __mutations];
    NSUInteger kept = 0, removed = 0;

    CHECK_MUTABLE;
    __CFCheckRange(self, @selector(removeObjectsInRange:), range, count);
    if (range.length == 0)
        return;
    /* The test can run any code, so it comes before the first change. */
    CF_OBJECT_LIST(order, count);
    CF_OBJECT_LIST(gone, range.length);
    [self getObjects:order range:NSMakeRange(0, count)];
    for (NSUInteger i = NSMaxRange(range); i > range.location; i--) {
        BOOL const stays = test(order[i - 1]);

        /* It may have released the next one. */
        if (*[self __mutations] != mutations)
            __CFRaiseMutated(self);
        gone[i - 1 - range.location] = stays ? nil : order[i - 1];
    }
    for (NSUInteger i = 0; i < count; i++) {
        if (i >= range.location && i < NSMaxRange(range) && gone[i - range.location] != nil)
            gone[removed++] = order[i];
        else
            order[kept++] = order[i];
    }
    if (removed == 0)
        return;
    _CFArrayArrangeValues((CFMutableArrayRef)self, (const void **)order, (CFIndex)kept,
                          (const void **)gone, (CFIndex)removed);
}

- (void)sortWithOptions:(NSSortOptions)options usingComparator:(NSComparator)comparator
{
    NSUInteger const count = [self count];

    CHECK_MUTABLE;
    CF_OBJECT_LIST(order, count);
    [self getObjects:order range:NSMakeRange(0, count)];
    __CFSortObjects(self, _cmd, order, count, options, comparator, [self __mutations]);
    _CFArrayArrangeValues((CFMutableArrayRef)self, (const void **)order, (CFIndex)count, NULL, 0);
}

#pragma mark Copies

- (id)mutableCopyWithZone:(struct _NSZone *)zone
{
    NSUInteger const count = [self count];

    (void)zone;
    if (!_CFArrayHoldsObjects((CFArrayRef)self)) {
        id const copy =
            (id)CFArrayCreateMutableCopy(kCFAllocatorSystemDefault, 0, (CFArrayRef)self);

        if (copy == nil)
            __CFRaiseNoMemory(self, _cmd, count);
        return copy;
    }
    return addAll(createMutable(self, _cmd, count), _cmd, [self __contiguousObjects], count);
}
