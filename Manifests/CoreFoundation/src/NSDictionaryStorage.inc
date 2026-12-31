/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The methods that read a dictionary whose storage is a CFBasicHash, for the implementations of
 * __NSDictionaryI, __NSDictionaryM and __NSCFDictionary in NSDictionary.m. No function called
 * here sends a message to the dictionary.
 */

CF_STORAGE_LIFECYCLE(_kCFRuntimeIDCFDictionary)

- (NSUInteger)count
{
    return (NSUInteger)CFBasicHashGetCount(TABLE(self));
}

- (id)objectForKey:(id)key
{
    CFBasicHashBucket bucket;

    if (key == nil)
        return nil;
    bucket = CFBasicHashFindBucket(TABLE(self), (uintptr_t)key);
    return bucket.count > 0 ? (id)bucket.weak_value : nil;
}

- (BOOL)__getKey:(id *)actual forKey:(id)key
{
    CFBasicHashBucket bucket;

    if (key == nil)
        return NO;
    bucket = CFBasicHashFindBucket(TABLE(self), (uintptr_t)key);
    if (bucket.count > 0 && actual != NULL)
        *actual = (id)bucket.weak_key;
    return bucket.count > 0;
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

- (NSEnumerator *)keyEnumerator
{
    return __CFEnumeratorOf(self);
}

- (void)getObjects:(id *)objects andKeys:(id *)keys count:(NSUInteger)count
{
    CFBasicHashGetElements(TABLE(self), (CFIndex)(count < CF_COUNT_MAX ? count : CF_COUNT_MAX),
                           (uintptr_t *)objects, (uintptr_t *)keys);
}

- (void)enumerateKeysAndObjectsWithOptions:(NSEnumerationOptions)options
                                usingBlock:(void (^)(id, id, BOOL *))block
{
    CFBasicHashRef const table = TABLE(self);

    if (block == NULL)
        __CFRaiseNil(self, _cmd, "block");
    __CFEnumerateIndexes(self, (NSUInteger)CFBasicHashGetNumBuckets(table), options,
                         CFBasicHashGetMutationsPtr(table), ^(NSUInteger index, BOOL *stop) {
                           CFBasicHashBucket const bucket =
                               CFBasicHashGetBucket(table, (CFIndex)index);

                           if (bucket.count > 0)
                               block((id)bucket.weak_key, (id)bucket.weak_value, stop);
                         });
}
