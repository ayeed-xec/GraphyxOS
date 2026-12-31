/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"

#include <stdlib.h>
#include <string.h>

#pragma clang diagnostic ignored "-Wobjc-designated-initializers"

enum { UUID_TEXT_LENGTH = 36 };

__attribute__((visibility("hidden")))
@interface __NSConcreteUUID : NSUUID {
    uuid_t _bytes;
}
@end

static BOOL HasHyphenAt(NSUInteger place)
{
    return place == 8 || place == 13 || place == 18 || place == 23;
}

static int HexadecimalDigit(unichar unit)
{
    if (unit >= '0' && unit <= '9')
        return unit - '0';
    unit |= 0x20;
    return unit >= 'a' && unit <= 'f' ? unit - 'a' + 10 : -1;
}

static BOOL ParseUUID(NSString *string, uuid_t bytes)
{
    unichar units[UUID_TEXT_LENGTH + 1] = {0};
    NSUInteger const length = [string length];
    NSUInteger digits = 0;

    if (length < UUID_TEXT_LENGTH)
        return NO;
    [string
        getCharacters:units
                range:NSMakeRange(0, length > UUID_TEXT_LENGTH ? UUID_TEXT_LENGTH + 1 : length)];
    if (units[UUID_TEXT_LENGTH] != 0)
        return NO;
    for (NSUInteger i = 0; i < UUID_TEXT_LENGTH; i++) {
        int digit;

        if (HasHyphenAt(i)) {
            if (units[i] != '-')
                return NO;
            continue;
        }
        digit = HexadecimalDigit(units[i]);
        if (digit < 0)
            return NO;
        bytes[digits / 2] = (unsigned char)(bytes[digits / 2] << 4 | digit);
        digits++;
    }
    return YES;
}

@implementation NSUUID

+ (id)allocWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return _NSCreateInstance(self == [NSUUID class] ? [__NSConcreteUUID class] : self, _cmd);
}

+ (instancetype)UUID
{
    return [[[self alloc] init] autorelease];
}

- (instancetype)init
{
    return [super init];
}

- (nullable instancetype)initWithUUIDString:(NSString *)string
{
    (void)string;
    [self release];
    return nil;
}

- (instancetype)initWithUUIDBytes:(const uuid_t _Nullable)bytes
{
    (void)bytes;
    [self release];
    return nil;
}

- (void)getUUIDBytes:(uuid_t _Nonnull)uuid
{
    memset(uuid, 0, sizeof(uuid_t));
}

- (NSString *)UUIDString
{
    return @"";
}

- (NSComparisonResult)compare:(NSUUID *)otherUUID
{
    uuid_t mine, theirs = {0};
    int order;

    [self getUUIDBytes:mine];
    [otherUUID getUUIDBytes:theirs];
    order = memcmp(mine, theirs, sizeof(mine));
    return (NSComparisonResult)((order > 0) - (order < 0));
}

- (BOOL)isEqual:(nullable id)object
{
    uuid_t mine, theirs;

    if (object == self)
        return YES;
    if (![object isKindOfClass:[NSUUID class]])
        return NO;
    [self getUUIDBytes:mine];
    [(NSUUID *)object getUUIDBytes:theirs];
    return memcmp(mine, theirs, sizeof(mine)) == 0;
}

- (NSUInteger)hash
{
    uuid_t bytes;

    [self getUUIDBytes:bytes];
    return CFHashBytes(bytes, sizeof(bytes));
}

- (id)copyWithZone:(nullable NSZone *)zone
{
    uuid_t bytes;

    [self getUUIDBytes:bytes];
    return [[[self class] allocWithZone:zone] initWithUUIDBytes:bytes];
}

@end

@implementation __NSConcreteUUID

- (instancetype)init
{
    self = [super init];
    arc4random_buf(_bytes, sizeof(_bytes));
    _bytes[6] = (_bytes[6] & 0x0f) | 0x40;
    _bytes[8] = (_bytes[8] & 0x3f) | 0x80;
    return self;
}

- (nullable instancetype)initWithUUIDString:(NSString *)string
{
    if (ParseUUID(string, _bytes))
        return self;
    [self release];
    return nil;
}

- (instancetype)initWithUUIDBytes:(const uuid_t _Nullable)bytes
{
    if (bytes != NULL)
        memcpy(_bytes, bytes, sizeof(_bytes));
    return self;
}

- (void)getUUIDBytes:(uuid_t _Nonnull)uuid
{
    memcpy(uuid, _bytes, sizeof(_bytes));
}

- (NSString *)UUIDString
{
    static const UInt8 digits[] = "0123456789ABCDEF";
    static const UInt8 places[] = {0, 2, 4, 6, 9, 11, 14, 16, 19, 21, 24, 26, 28, 30, 32, 34};
    UInt8 text[UUID_TEXT_LENGTH];
    CFStringRef string;

    for (size_t i = 0; i < sizeof(_bytes); i++) {
        text[places[i]] = digits[_bytes[i] >> 4];
        text[places[i] + 1] = digits[_bytes[i] & 15];
    }
    text[8] = text[13] = text[18] = text[23] = '-';
    string = CFStringCreateWithBytes(kCFAllocatorDefault, text, UUID_TEXT_LENGTH,
                                     kCFStringEncodingASCII, false);
    if (string == NULL)
        _NSRaise(NSMallocException, @"*** Out of memory for the text of a UUID");
    return [(NSString *)string autorelease];
}

- (NSString *)description
{
    return [self UUIDString];
}

- (NSString *)debugDescription
{
    return [NSString
        stringWithFormat:@"<%s %p> %@", object_getClassName(self), (void *)self, [self UUIDString]];
}

- (id)copyWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return [self retain];
}

@end
