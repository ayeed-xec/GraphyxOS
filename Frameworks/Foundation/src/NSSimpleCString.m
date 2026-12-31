/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSSimpleCString (ADR-497): an immutable string held in a block of 8-bit characters. macOS never
 * hands one out from its creation methods; it exists for code that names the class directly.
 */

#include "FoundationPrivate.h"

#include <stdlib.h>
#include <string.h>

#pragma clang diagnostic ignored "-Wobjc-designated-initializers"

@implementation NSSimpleCString {
    char *_text;
    NSUInteger _count;
}

- (instancetype)init
{
    self = [super init];
    if (self != nil) {
        _text = NULL;
        _count = 0;
    }
    return self;
}

/* Takes the characters over: they must come from malloc() and are freed in -dealloc. */
- (instancetype)initWithCStringNoCopy:(char *)characters length:(NSUInteger)length
{
    if (characters == NULL && length > 0) {
        [self release];
        return nil;
    }
    self = [self init];
    if (self != nil) {
        _text = characters;
        _count = length;
    }
    return self;
}

- (instancetype)initWithCharacters:(const unichar *)characters length:(NSUInteger)length
{
    if (characters == NULL && length > 0) {
        [self release];
        return nil;
    }
    char *owned = NULL;
    if (length > 0) {
        owned = malloc(length);
        if (owned == NULL)
            _NSRaise(NSMallocException,
                     @"*** -[NSSimpleCString initWithCharacters:length:]: "
                     @"no memory for %lu characters",
                     (unsigned long)length);
        for (NSUInteger i = 0; i < length; i++)
            owned[i] = characters[i] < 0x100 ? (char)(unsigned char)characters[i] : '?';
    }
    return [self initWithCStringNoCopy:owned length:length];
}

- (instancetype)initWithCString:(const char *)nullTerminatedCString
                       encoding:(NSStringEncoding)encoding
{
    if (nullTerminatedCString == NULL)
        return nil;
    return [self initWithBytes:nullTerminatedCString
                        length:strlen(nullTerminatedCString)
                      encoding:encoding];
}

- (instancetype)initWithBytes:(const void *)rawBytes
                       length:(NSUInteger)len
                     encoding:(NSStringEncoding)encoding
{
    if (rawBytes == NULL && len > 0)
        return nil;
    if (encoding != NSASCIIStringEncoding && encoding != NSUTF8StringEncoding &&
        encoding != NSISOLatin1StringEncoding)
        return nil;
    char *copy = NULL;
    if (len > 0) {
        copy = malloc(len);
        if (copy == NULL)
            _NSRaise(NSMallocException,
                     @"*** -[NSSimpleCString initWithBytes:length:encoding:]: "
                     @"no memory for %lu bytes",
                     (unsigned long)len);
        memcpy(copy, rawBytes, len);
    }
    return [self initWithCStringNoCopy:copy length:len];
}

- (void)dealloc
{
    free(_text);
    [super dealloc];
}

- (NSUInteger)length
{
    return _count;
}

- (unichar)characterAtIndex:(NSUInteger)index
{
    if (index >= _count)
        _NSRaise(NSRangeException, @"*** -[%s characterAtIndex:]: Range or index out of bounds",
                 object_getClassName(self));
    return (unichar)(unsigned char)_text[index];
}

- (void)getCharacters:(unichar *)buffer range:(NSRange)range
{
    if (range.location > _count || range.length > _count - range.location)
        _NSRaiseRange(self, _cmd, range, _count);
    for (NSUInteger i = 0; i < range.length; i++)
        buffer[i] = (unichar)(unsigned char)_text[range.location + i];
}

- (id)copyWithZone:(NSZone *)zone
{
    return [self retain];
}

@end
