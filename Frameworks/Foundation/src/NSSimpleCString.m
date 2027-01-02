/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSSimpleCString and NSConstantString: the objects a compiler writes for a string literal when
 * it is told -fconstant-string-class=NSConstantString, which are a class pointer, the bytes and
 * their count. Foundation makes none itself; it gives them the two methods every NSString has
 * to have, and the rest is NSString's. A byte is one character with that value.
 */

#include "FoundationPrivate.h"

@implementation NSSimpleCString

- (NSUInteger)length
{
    return numBytes > 0 ? (NSUInteger)numBytes : 0;
}

- (unichar)characterAtIndex:(NSUInteger)index
{
    if (index >= [self length])
        _NSRaiseRange(self, _cmd, NSMakeRange(index, 1), [self length]);
    return (unsigned char)bytes[index];
}

- (void)getCharacters:(unichar *)buffer range:(NSRange)range
{
    NSUInteger const length = [self length];

    if (range.location > length || range.length > length - range.location)
        _NSRaiseRange(self, _cmd, range, length);
    for (NSUInteger i = 0; i < range.length; i++)
        buffer[i] = (unsigned char)bytes[range.location + i];
}

@end

/* A literal is part of the program, so it is neither counted nor freed. */
@implementation NSConstantString

- (instancetype)retain
{
    return self;
}

- (oneway void)release
{
}

- (instancetype)autorelease
{
    return self;
}

- (NSUInteger)retainCount
{
    return NSUIntegerMax;
}

- (id)copyWithZone:(NSZone *)zone
{
    (void)zone;
    return self;
}

@end
