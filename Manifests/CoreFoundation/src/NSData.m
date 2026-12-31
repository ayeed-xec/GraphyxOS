/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSData and NSMutableData: the primitives, comparison, copies and what CoreFoundation sends.
 * Foundation has the classes with the storage and every way to make one (ADR-493); here is only
 * the class of the data that a CF function made.
 */

#include "CFCollections.h"

CF_PRIVATE Boolean _CFDataIsMutable(CFDataRef data);

@interface NSData (CFCollections)
- (id)initWithBytes:(const void *)bytes length:(NSUInteger)length;
- (BOOL)isEqualToData:(NSData *)other;
@end

static void checkRange(NSData *self, SEL selector, NSRange range, NSUInteger length)
{
    if (range.location > length || range.length > length - range.location)
        __CFRaise(CFSTR("NSRangeException"),
                  CFSTR("*** -[%s %s]: range {%lu, %lu} exceeds data length %lu"),
                  object_getClassName(self), sel_getName(selector), (unsigned long)range.location,
                  (unsigned long)range.length, (unsigned long)length);
}

/* The length with `extra` more bytes. No object is larger than LONG_MAX. */
static NSUInteger longerBy(NSData *self, SEL selector, NSUInteger length, NSUInteger extra)
{
    if (extra > (NSUInteger)LONG_MAX - length)
        __CFRaise(CFSTR("NSInvalidArgumentException"),
                  CFSTR("*** -[%s %s]: absurd length: %lu, maximum size: %lu bytes"),
                  object_getClassName(self), sel_getName(selector), (unsigned long)extra,
                  (unsigned long)LONG_MAX);
    return length + extra;
}

/* Foundation's cluster, or CoreFoundation's own data in a process without Foundation. */
static id create(Class class, NSData *data)
{
    NSUInteger const length = [data length];

    if ([class instancesRespondToSelector:@selector(initWithBytes:length:)])
        return [[class alloc] initWithBytes:[data bytes] length:length];
    if (class == [NSMutableData class])
        return __CFCheckNew(CFDataCreateMutableCopy(kCFAllocatorSystemDefault, 0, (CFDataRef)data),
                            data, @selector(mutableCopyWithZone:));
    return __CFCheckNew(CFDataCreate(kCFAllocatorSystemDefault, [data bytes], (CFIndex)length),
                        data, @selector(copyWithZone:));
}

#pragma mark NSData

@implementation NSData

- (NSUInteger)length
{
    __CFRaiseAbstract(self, _cmd, "NSData");
}

- (const void *)bytes
{
    __CFRaiseAbstract(self, _cmd, "NSData");
}

- (void)getBytes:(void *)buffer
{
    [self getBytes:buffer length:[self length]];
}

- (void)getBytes:(void *)buffer length:(NSUInteger)length
{
    NSUInteger const all = [self length];
    NSUInteger const count = length < all ? length : all;

    if (count > 0)
        memmove(buffer, [self bytes], count);
}

- (void)getBytes:(void *)buffer range:(NSRange)range
{
    checkRange(self, _cmd, range, [self length]);
    if (range.length > 0)
        memmove(buffer, (const char *)[self bytes] + range.location, range.length);
}

- (BOOL)isEqual:(id)other
{
    return other == self ||
           ([other isKindOfClass:[NSData class]] && [self isEqualToData:(NSData *)other]);
}

- (BOOL)isEqualToData:(NSData *)other
{
    NSUInteger const length = [self length];

    if (other == self)
        return YES;
    if (other == nil || [other length] != length)
        return NO;
    return length == 0 || memcmp([self bytes], [other bytes], length) == 0;
}

/* The hash of the type CFData, because the two can be equal. */
- (NSUInteger)hash
{
    NSUInteger const length = [self length];

    return CFHashBytes((uint8_t *)[self bytes], (CFIndex)(length < 80 ? length : 80));
}

- (CFTypeID)_cfTypeID
{
    return _kCFRuntimeIDCFData;
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return create([NSData class], self);
}

- (id)mutableCopyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return create([NSMutableData class], self);
}

/* Groups of four bytes; of long data only the first sixteen and the last eight. */
- (NSString *)description
{
    NSUInteger const length = [self length];
    uint8_t const *const bytes = [self bytes];
    CFMutableStringRef const text = (CFMutableStringRef)__CFAutoreleaseNew(
        CFStringCreateMutable(kCFAllocatorSystemDefault, 0), self, _cmd);

    CFStringAppendFormat(text, NULL, CFSTR("{length = %lu, bytes = 0x"), (unsigned long)length);
    if (length <= 24) {
        for (NSUInteger i = 0; i < length; i++)
            CFStringAppendFormat(text, NULL, CFSTR("%02x"), bytes[i]);
    }
    else {
        for (NSUInteger i = 0; i < 16; i++)
            CFStringAppendFormat(text, NULL, i % 4 == 3 ? CFSTR("%02x ") : CFSTR("%02x"), bytes[i]);
        CFStringAppend(text, CFSTR("... "));
        for (NSUInteger i = 0; i < 8; i++)
            CFStringAppendFormat(text, NULL, i % 4 == 3 ? CFSTR("%02x ") : CFSTR("%02x"),
                                 bytes[length - 8 + i]);
    }
    CFStringAppend(text, CFSTR("}"));
    return (NSString *)text;
}

@end

#pragma mark NSMutableData

@implementation NSMutableData

- (void *)mutableBytes
{
    __CFRaiseAbstract(self, _cmd, "NSMutableData");
}

- (void)setLength:(NSUInteger)length
{
    (void)length;
    __CFRaiseAbstract(self, _cmd, "NSMutableData");
}

- (void)increaseLengthBy:(NSUInteger)extra
{
    [self setLength:longerBy(self, _cmd, [self length], extra)];
}

- (void)appendBytes:(const void *)bytes length:(NSUInteger)length
{
    [self replaceBytesInRange:NSMakeRange([self length], 0) withBytes:bytes length:length];
}

- (void)appendData:(NSData *)other
{
    [self appendBytes:[other bytes] length:[other length]];
}

/* A range that goes past the end makes the data longer, which is documented. */
- (void)replaceBytesInRange:(NSRange)range withBytes:(const void *)bytes
{
    NSUInteger const length = [self length];

    if (range.location > length)
        checkRange(self, _cmd, range, length);
    longerBy(self, _cmd, range.location, range.length);
    if (range.length > length - range.location) {
        [self replaceBytesInRange:NSMakeRange(range.location, length - range.location)
                        withBytes:bytes
                           length:range.length];
        return;
    }
    if (range.length > 0)
        memmove((char *)[self mutableBytes] + range.location, bytes, range.length);
}

- (void)replaceBytesInRange:(NSRange)range withBytes:(const void *)bytes length:(NSUInteger)length
{
    NSUInteger const before = [self length];
    NSUInteger const tail = before - NSMaxRange(range);
    char const *const old = [self bytes];
    void *own = NULL;
    char *place;

    checkRange(self, _cmd, range, before);
    NSUInteger const after = longerBy(self, _cmd, before - range.length, length);
    /* The new bytes can be some of the old ones, which are about to move. */
    if (length > 0 && bytes != NULL && (const char *)bytes < old + before &&
        (const char *)bytes + length > old) {
        own = malloc(length);
        if (own == NULL)
            __CFRaiseNoMemory(self, _cmd, length);
        memcpy(own, bytes, length);
        bytes = own;
    }
    @try {
        if (length > range.length)
            [self setLength:after];
        place = (char *)[self mutableBytes] + range.location;
        if (length != range.length && tail > 0)
            memmove(place + length, place + range.length, tail);
        if (length > 0) {
            if (bytes != NULL)
                memcpy(place, bytes, length);
            else
                memset(place, 0, length);
        }
        if (length < range.length)
            [self setLength:after];
    }
    @finally {
        free(own);
    }
}

- (void)resetBytesInRange:(NSRange)range
{
    NSUInteger const length = [self length];

    if (range.location > length)
        checkRange(self, _cmd, range, length);
    longerBy(self, _cmd, range.location, range.length);
    if (range.length > length - range.location)
        [self setLength:NSMaxRange(range)];
    if (range.length > 0)
        memset((char *)[self mutableBytes] + range.location, 0, range.length);
}

- (void)setData:(NSData *)other
{
    if (other != self)
        [self replaceBytesInRange:NSMakeRange(0, [self length])
                        withBytes:[other bytes]
                           length:[other length]];
}

@end

#pragma mark Data that a CF function made

static void checkMutable(id self, SEL selector)
{
    if (!_CFDataIsMutable((CFDataRef)self))
        __CFRaiseImmutable(self, selector);
}

@implementation __NSCFData

CF_STORAGE_LIFECYCLE(_kCFRuntimeIDCFData)

/* A program's [[object class] alloc] gets what NSMutableData gives. */
+ (id)allocWithZone:(struct _NSZone *)zone
{
    return (id)[NSMutableData allocWithZone:zone];
}

- (NSUInteger)length
{
    return (NSUInteger)CFDataGetLength((CFDataRef)self);
}

- (const void *)bytes
{
    return CFDataGetBytePtr((CFDataRef)self);
}

- (void *)mutableBytes
{
    checkMutable(self, _cmd);
    return CFDataGetMutableBytePtr((CFMutableDataRef)self);
}

- (void)setLength:(NSUInteger)length
{
    checkMutable(self, _cmd);
    longerBy(self, _cmd, 0, length);
    CFDataSetLength((CFMutableDataRef)self, (CFIndex)length);
}

- (void)replaceBytesInRange:(NSRange)range withBytes:(const void *)bytes length:(NSUInteger)length
{
    checkMutable(self, _cmd);
    [super replaceBytesInRange:range withBytes:bytes length:length];
}

- (id)copyWithZone:(struct _NSZone *)zone
{
    (void)zone;
    return __CFCheckNew(CFDataCreateCopy(kCFAllocatorSystemDefault, (CFDataRef)self), self, _cmd);
}

@end
