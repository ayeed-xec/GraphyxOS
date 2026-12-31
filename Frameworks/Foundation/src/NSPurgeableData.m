/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSPurgeableData (ADR-496) and the proxy of NSDiscardableContent. The access count makes the
 * bytes usable; the object starts with one access, like Apple's. When the last access ends,
 * discardContentIfPossible releases the bytes for good.
 */

#include "FoundationPrivate.h"

#include <objc/runtime.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#pragma clang diagnostic ignored "-Wobjc-designated-initializers"
#pragma clang diagnostic ignored "-Wobjc-protocol-method-implementation"

static void purgeableCheckLength(id self, SEL selector, NSUInteger length)
{
    if (length > LONG_MAX)
        _NSRaise(NSMallocException, @"*** -[%s %s]: length %lu is too large",
                 object_getClassName(self), sel_getName(selector), (unsigned long)length);
}

static void purgeableRaiseNoMemory(id self, SEL selector, NSUInteger length)
{
    _NSRaise(NSMallocException, @"*** -[%s %s]: no memory for %lu bytes", object_getClassName(self),
             sel_getName(selector), (unsigned long)length);
}

#pragma mark Proxy

@interface NSAutoContentAccessingProxy : NSObject {
    id _target;
    BOOL _holdsAccess;
}
- (instancetype)initWithTarget:(id)target;
@end

#define PROXY_ACCESS_BEGIN                                                                         \
    id target = _target;                                                                           \
    BOOL held = _holdsAccess && [target beginContentAccess];                                       \
    @try {

#define PROXY_ACCESS_END                                                                           \
    }                                                                                              \
    @finally                                                                                       \
    {                                                                                              \
        if (held)                                                                                  \
            [target endContentAccess];                                                             \
    }

@implementation NSAutoContentAccessingProxy

- (instancetype)initWithTarget:(id)target
{
    self = [super init];
    if (self != nil) {
        _target = [target retain];
        _holdsAccess = target != nil && [target beginContentAccess];
    }
    return self;
}

- (void)dealloc
{
    if (_holdsAccess)
        [_target endContentAccess];
    [_target release];
    [super dealloc];
}

/* The proxy owns itself; the methods it forwards that return the receiver return the proxy,
   as NSProxy does. */

- (BOOL)beginContentAccess
{
    return [_target beginContentAccess];
}

- (void)endContentAccess
{
    [_target endContentAccess];
}

- (void)discardContentIfPossible
{
    [_target discardContentIfPossible];
}

- (BOOL)isContentDiscarded
{
    return [_target isContentDiscarded];
}

- (NSUInteger)length
{
    PROXY_ACCESS_BEGIN
    return [_target length];
    PROXY_ACCESS_END
}

- (const void *)bytes
{
    PROXY_ACCESS_BEGIN
    return [_target bytes];
    PROXY_ACCESS_END
}

- (void *)mutableBytes
{
    PROXY_ACCESS_BEGIN
    return [_target mutableBytes];
    PROXY_ACCESS_END
}

- (void)setLength:(NSUInteger)length
{
    PROXY_ACCESS_BEGIN
    [_target setLength:length];
    PROXY_ACCESS_END
}

- (NSString *)description
{
    PROXY_ACCESS_BEGIN
    return [_target description];
    PROXY_ACCESS_END
}

- (void)getBytes:(void *)buffer
{
    PROXY_ACCESS_BEGIN
    [_target getBytes:buffer];
    PROXY_ACCESS_END
}

- (void)getBytes:(void *)buffer length:(NSUInteger)length
{
    PROXY_ACCESS_BEGIN
    [_target getBytes:buffer length:length];
    PROXY_ACCESS_END
}

- (void)getBytes:(void *)buffer range:(NSRange)range
{
    PROXY_ACCESS_BEGIN
    [_target getBytes:buffer range:range];
    PROXY_ACCESS_END
}

- (BOOL)isEqual:(id)other
{
    PROXY_ACCESS_BEGIN
    return [_target isEqual:other];
    PROXY_ACCESS_END
}

- (BOOL)isEqualToData:(NSData *)other
{
    PROXY_ACCESS_BEGIN
    return [_target isEqualToData:other];
    PROXY_ACCESS_END
}

- (NSUInteger)hash
{
    PROXY_ACCESS_BEGIN
    return [_target hash];
    PROXY_ACCESS_END
}

- (NSData *)subdataWithRange:(NSRange)range
{
    PROXY_ACCESS_BEGIN
    return [_target subdataWithRange:range];
    PROXY_ACCESS_END
}

- (NSRange)rangeOfData:(NSData *)dataToFind
               options:(NSDataSearchOptions)mask
                 range:(NSRange)searchRange
{
    PROXY_ACCESS_BEGIN
    return [_target rangeOfData:dataToFind options:mask range:searchRange];
    PROXY_ACCESS_END
}

- (void)enumerateByteRangesUsingBlock:(void (^)(const void *bytes, NSRange byteRange,
                                                BOOL *stop))block
{
    PROXY_ACCESS_BEGIN
    [_target enumerateByteRangesUsingBlock:block];
    PROXY_ACCESS_END
}

- (NSString *)base64EncodedStringWithOptions:(NSDataBase64EncodingOptions)options
{
    PROXY_ACCESS_BEGIN
    return [_target base64EncodedStringWithOptions:options];
    PROXY_ACCESS_END
}

- (NSData *)base64EncodedDataWithOptions:(NSDataBase64EncodingOptions)options
{
    PROXY_ACCESS_BEGIN
    return [_target base64EncodedDataWithOptions:options];
    PROXY_ACCESS_END
}

- (NSString *)base64Encoding
{
    PROXY_ACCESS_BEGIN
    return [_target base64Encoding];
    PROXY_ACCESS_END
}

- (id)copy
{
    PROXY_ACCESS_BEGIN
    return [_target copy];
    PROXY_ACCESS_END
}

- (id)copyWithZone:(NSZone *)zone
{
    PROXY_ACCESS_BEGIN
    return [_target copyWithZone:zone];
    PROXY_ACCESS_END
}

- (id)mutableCopy
{
    PROXY_ACCESS_BEGIN
    return [_target mutableCopy];
    PROXY_ACCESS_END
}

- (id)mutableCopyWithZone:(NSZone *)zone
{
    PROXY_ACCESS_BEGIN
    return [_target mutableCopyWithZone:zone];
    PROXY_ACCESS_END
}

- (void)appendBytes:(const void *)bytes length:(NSUInteger)length
{
    PROXY_ACCESS_BEGIN
    [_target appendBytes:bytes length:length];
    PROXY_ACCESS_END
}

- (void)appendData:(NSData *)other
{
    PROXY_ACCESS_BEGIN
    [_target appendData:other];
    PROXY_ACCESS_END
}

- (void)increaseLengthBy:(NSUInteger)extraLength
{
    PROXY_ACCESS_BEGIN
    [_target increaseLengthBy:extraLength];
    PROXY_ACCESS_END
}

- (void)replaceBytesInRange:(NSRange)range withBytes:(const void *)bytes
{
    PROXY_ACCESS_BEGIN
    [_target replaceBytesInRange:range withBytes:bytes];
    PROXY_ACCESS_END
}

- (void)replaceBytesInRange:(NSRange)range withBytes:(const void *)bytes length:(NSUInteger)length
{
    PROXY_ACCESS_BEGIN
    [_target replaceBytesInRange:range withBytes:bytes length:length];
    PROXY_ACCESS_END
}

- (void)resetBytesInRange:(NSRange)range
{
    PROXY_ACCESS_BEGIN
    [_target resetBytesInRange:range];
    PROXY_ACCESS_END
}

- (void)setData:(NSData *)data
{
    PROXY_ACCESS_BEGIN
    [_target setData:data];
    PROXY_ACCESS_END
}

@end

#pragma mark Purgeable data

@implementation NSObject (NSDiscardableContentSupport)

- (id)autoContentAccessingProxy
{
    return nil;
}

@end

@implementation NSPurgeableData {
    uint8_t *_bytes;
    NSUInteger _length;
    NSUInteger _capacity;
    NSInteger _accessCount;
    BOOL _discarded;
}

- (void)purgeableCheckAccess:(SEL)selector
{
    if (_accessCount <= 0)
        _NSRaise(NSGenericException,
                 @"*** -[%s %s]: <%s: %p> accessed outside successful -beginContentAccess and "
                 @"-endContentAccess calls.",
                 object_getClassName(self), sel_getName(selector), object_getClassName(self), self);
}

- (instancetype)init
{
    self = [super init];
    if (self != nil)
        _accessCount = 1;
    return self;
}

- (instancetype)initWithCapacity:(NSUInteger)capacity
{
    purgeableCheckLength(self, _cmd, capacity);
    self = [self init];
    if (self != nil)
        [self purgeableReserve:capacity];
    return self;
}

- (instancetype)initWithLength:(NSUInteger)length
{
    self = [self initWithCapacity:length];
    if (self != nil)
        _length = length;
    return self;
}

- (instancetype)initWithBytes:(const void *)bytes length:(NSUInteger)length
{
    self = [self initWithLength:length];
    if (self != nil && bytes != NULL && length > 0)
        memcpy(_bytes, bytes, length);
    return self;
}

- (void)dealloc
{
    free(_bytes);
    [super dealloc];
}

- (NSUInteger)length
{
    [self purgeableCheckAccess:_cmd];
    return _length;
}

- (const void *)bytes
{
    [self purgeableCheckAccess:_cmd];
    return _bytes;
}

- (void *)mutableBytes
{
    [self purgeableCheckAccess:_cmd];
    return _bytes;
}

/* Makes room for `needed` bytes; new bytes are not initialized. */
- (void)purgeableReserve:(NSUInteger)needed
{
    if (needed <= _capacity)
        return;
    purgeableCheckLength(self, _cmd, needed);
    NSUInteger capacity = _capacity + _capacity / 2;
    if (capacity < needed || capacity < _capacity)
        capacity = needed;
    uint8_t *const bytes = _bytes == NULL ? calloc(1, capacity) : realloc(_bytes, capacity);
    if (bytes == NULL)
        purgeableRaiseNoMemory(self, _cmd, needed);
    _bytes = bytes;
    _capacity = capacity;
}

- (void)setLength:(NSUInteger)length
{
    [self purgeableCheckAccess:_cmd];
    if (length > _capacity)
        [self purgeableReserve:length];
    if (length > _length)
        memset(_bytes + _length, 0, length - _length);
    _length = length;
}

- (void)replaceBytesInRange:(NSRange)range withBytes:(const void *)bytes length:(NSUInteger)length
{
    [self purgeableCheckAccess:_cmd];
    /* The removal of the old bytes is bounded by the current length. */
    NSUInteger const current = _length;
    if (range.location > current || NSMaxRange(range) > current ||
        NSMaxRange(range) < range.location)
        _NSRaise(NSRangeException, @"*** -[%s %s]: range {%lu, %lu} out of bounds [0, %lu]",
                 object_getClassName(self), sel_getName(_cmd), (unsigned long)range.location,
                 (unsigned long)range.length, (unsigned long)current);
    NSUInteger const tail = current - NSMaxRange(range);
    /* The new bytes can be some of the old ones, which are about to move. */
    void *own = NULL;
    if (length > 0 && bytes != NULL && _bytes != NULL && (const uint8_t *)bytes >= _bytes &&
        (const uint8_t *)bytes < _bytes + current) {
        own = malloc(length);
        if (own == NULL)
            purgeableRaiseNoMemory(self, _cmd, length);
        memcpy(own, bytes, length);
        bytes = own;
    }
    @try {
        NSUInteger const after = current - range.length + length;
        [self purgeableReserve:after];
        uint8_t *const place = _bytes + range.location;
        if (length != range.length && tail > 0)
            memmove(place + length, place + range.length, tail);
        if (length > 0) {
            if (bytes != NULL)
                memcpy(place, bytes, length);
            else
                memset(place, 0, length);
        }
        _length = after;
    }
    @finally {
        free(own);
    }
}

- (id)copyWithZone:(NSZone *)zone
{
    [self purgeableCheckAccess:_cmd];
    return [[NSData alloc] initWithBytes:_bytes length:_length];
}

- (id)mutableCopyWithZone:(NSZone *)zone
{
    [self purgeableCheckAccess:_cmd];
    return [[NSMutableData alloc] initWithBytes:_bytes length:_length];
}

- (BOOL)beginContentAccess
{
    if (_discarded)
        return NO;
    _accessCount++;
    return YES;
}

- (void)endContentAccess
{
    if (_accessCount <= 0)
        _NSRaise(NSGenericException,
                 @"*** -[%s endContentAccess]: called without successful matching "
                 @"-beginContentAccess",
                 object_getClassName(self));
    _accessCount--;
}

- (void)discardContentIfPossible
{
    if (_accessCount > 0 || _discarded)
        return;
    free(_bytes);
    _bytes = NULL;
    _length = 0;
    _capacity = 0;
    _discarded = YES;
}

- (BOOL)isContentDiscarded
{
    return _discarded;
}

- (id)autoContentAccessingProxy
{
    return [[[NSAutoContentAccessingProxy alloc] initWithTarget:self] autorelease];
}

@end
