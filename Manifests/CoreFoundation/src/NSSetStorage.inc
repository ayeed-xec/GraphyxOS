/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The methods that read a set whose storage is a CFBasicHash, for the implementations of
 * __NSSetI, __NSSetM and __NSCFSet in NSSet.m. No function called here sends a message to the
 * set.
 */

CF_STORAGE_LIFECYCLE(_kCFRuntimeIDCFSet)

- (NSUInteger)count
{
    return (NSUInteger)CFBasicHashGetCount(TABLE(self));
}

- (id)member:(id)object
{
    CFBasicHashBucket bucket;

    if (object == nil)
        return nil;
    bucket = CFBasicHashFindBucket(TABLE(self), (uintptr_t)object);
    return bucket.count > 0 ? (id)bucket.weak_value : nil;
}

- (BOOL)containsObject:(id)object
{
    return object != nil && CFBasicHashFindBucket(TABLE(self), (uintptr_t)object).count > 0;
}

- (unsigned long const *)__mutations
{
    return CFBasicHashGetMutationsPtr(TABLE(self));
}

- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)state
                                  objects:(id *)buffer
                                    count:(NSUInteger)length
{
    return __CFBasicHashFastEnumeration(
        TABLE(self), (struct __objcFastEnumerationStateEquivalent2 *)state, buffer, length);
}

- (NSEnumerator *)objectEnumerator
{
    return __CFEnumeratorOf(self);
}

- (void)getObjects:(id *)objects
{
    CFBasicHashGetElements(TABLE(self), CFBasicHashGetCount(TABLE(self)), (uintptr_t *)objects,
                           NULL);
}

- (void)enumerateObjectsWithOptions:(NSEnumerationOptions)options
                         usingBlock:(void (^)(id, BOOL *))block
{
    CFBasicHashRef const table = TABLE(self);

    if (block == NULL)
        __CFRaiseNil(self, _cmd, "block");
    __CFEnumerateIndexes(self, (NSUInteger)CFBasicHashGetNumBuckets(table), options,
                         CFBasicHashGetMutationsPtr(table), ^(NSUInteger index, BOOL *stop) {
                           CFBasicHashBucket const bucket =
                               CFBasicHashGetBucket(table, (CFIndex)index);

                           if (bucket.count > 0)
                               block((id)bucket.weak_value, stop);
                         });
}
