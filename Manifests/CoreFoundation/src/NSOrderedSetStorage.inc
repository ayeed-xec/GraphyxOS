/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The methods that read an ordered set, for the implementations of __NSOrderedSetI and
 * __NSOrderedSetM in NSOrderedSet.m, which define OBJECTS, COUNT and FIND.
 */

- (NSUInteger)count
{
    return COUNT;
}

- (id)objectAtIndex:(NSUInteger)index
{
    NSUInteger const count = COUNT;

    if (index >= count)
        __CFRaiseIndex(self, _cmd, index, count);
    return OBJECTS[index];
}

- (NSUInteger)indexOfObject:(id)object
{
    return object == nil ? NSNotFound : FIND(object);
}

- (BOOL)containsObject:(id)object
{
    /* The table alone has the answer. */
    if (object != nil && _table != NULL)
        return CFBasicHashFindBucket(_table, (uintptr_t)object).count > 0;
    return object != nil && FIND(object) != NSNotFound;
}

- (void)getObjects:(id *)objects range:(NSRange)range
{
    __CFCheckRange(self, _cmd, range, COUNT);
    if (range.length > 0)
        memcpy(objects, OBJECTS + range.location, range.length * sizeof(id));
}

- (id const *)__contiguousObjects
{
    return OBJECTS;
}

- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)state
                                  objects:(id *)buffer
                                    count:(NSUInteger)length
{
    (void)buffer;
    (void)length;
    return __CFEnumerateList(OBJECTS, COUNT, [self __mutations], state);
}
