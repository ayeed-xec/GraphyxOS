/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSCountedSet: a dictionary from each object to how often it was added. A count is a tagged
 * number, so it needs no memory.
 */

#include "FoundationPrivate.h"

@interface NSCountedSet () {
    NSMutableDictionary *_counts;
}
@end

/* CoreFoundation's own methods of a dictionary: the key goes in without a copy, and the key that is
   there. */
@interface NSMutableDictionary (CoreFoundationKeys)
- (void)__setObject:(id)object forKey:(id)key;
- (BOOL)__getKey:(id *)actual forKey:(id)key;
@end

@implementation NSCountedSet

/* Without memory it raises, as the other collections do, where NSObject ends the program. */
+ (instancetype)allocWithZone:(NSZone *)zone
{
    (void)zone;
    return _NSCreateInstance(self, _cmd);
}

- (instancetype)init
{
    return [self initWithCapacity:0];
}

- (instancetype)initWithCapacity:(NSUInteger)numItems
{
    if ((self = [super initWithCapacity:numItems]) != nil)
        _counts = [[NSMutableDictionary alloc] initWithCapacity:numItems];
    return self;
}

- (instancetype)initWithArray:(NSArray *)array
{
    self = [self initWithCapacity:0];
    [self addObjectsFromArray:array];
    return self;
}

- (instancetype)initWithSet:(NSSet *)set
{
    self = [self initWithCapacity:[set count]];
    [self unionSet:set];
    return self;
}

- (void)dealloc
{
    [_counts release];
    [super dealloc];
}

/* A copy can change too, and has the same counts. */
- (id)copyWithZone:(NSZone *)zone
{
    NSCountedSet *const copy = [[[self class] allocWithZone:zone] initWithCapacity:0];

    /* With the same objects: only -setDictionary: would copy them. */
    [copy->_counts release];
    copy->_counts = [_counts mutableCopy];
    return copy;
}

- (id)mutableCopyWithZone:(NSZone *)zone
{
    return [self copyWithZone:zone];
}

#pragma mark Primitives

- (NSUInteger)count
{
    return [_counts count];
}

- (id)member:(id)object
{
    id member = nil;

    [_counts __getKey:&member forKey:object];
    return member;
}

- (NSEnumerator *)objectEnumerator
{
    return [_counts keyEnumerator];
}

- (NSUInteger)countByEnumeratingWithState:(NSFastEnumerationState *)state
                                  objects:(id __unsafe_unretained[])buffer
                                    count:(NSUInteger)len
{
    return [_counts countByEnumeratingWithState:state objects:buffer count:len];
}

- (NSUInteger)countForObject:(id)object
{
    return [[_counts objectForKey:object] unsignedIntegerValue];
}

- (void)addObject:(id)object
{
    NSUInteger const count = [self countForObject:object];

    if (object == nil)
        _NSRaise(NSInvalidArgumentException, @"*** -[%s %s]: object cannot be nil",
                 object_getClassName(self), sel_getName(_cmd));
    [_counts __setObject:[NSNumber numberWithUnsignedInteger:count + 1] forKey:object];
}

- (void)removeObject:(id)object
{
    NSUInteger const count = [self countForObject:object];

    if (count > 1)
        [_counts __setObject:[NSNumber numberWithUnsignedInteger:count - 1] forKey:object];
    else if (count == 1)
        [_counts removeObjectForKey:object];
}

#pragma mark Every one of an object

- (void)removeAllObjects
{
    [_counts removeAllObjects];
}

- (void)intersectSet:(NSSet *)otherSet
{
    if (otherSet == self)
        return;
    for (id object in [_counts allKeys]) {
        if (![otherSet containsObject:object])
            [_counts removeObjectForKey:object];
    }
}

- (BOOL)isEqualToSet:(NSSet *)otherSet
{
    if (otherSet != self && [otherSet isKindOfClass:[NSCountedSet class]])
        return [_counts isEqualToDictionary:((NSCountedSet *)otherSet)->_counts];
    return [super isEqualToSet:otherSet];
}

- (NSString *)description
{
    return [self descriptionWithLocale:nil];
}

- (NSString *)descriptionWithLocale:(id)locale
{
    NSMutableString *const text =
        [NSMutableString stringWithFormat:@"<%s: %p> (", object_getClassName(self), self];
    BOOL first = YES;

    (void)locale;
    for (id object in _counts) {
        [text appendFormat:first ? @"%@ [%lu]" : @", %@ [%lu]", object,
                           (unsigned long)[self countForObject:object]];
        first = NO;
    }
    [text appendString:@")"];
    return text;
}

@end
