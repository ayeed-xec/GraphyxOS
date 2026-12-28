/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * The part of Foundation's public interface that libdispatch's object.m and
 * data.m name, from Apple's documentation of NSString, NSRange and NSZone.
 * libdispatch links nothing from Foundation: it asks the runtime for the class
 * NSString when it describes an object, and describes nothing without it.
 */
#ifndef DISPATCH_FOUNDATION_NSSTRING_H
#define DISPATCH_FOUNDATION_NSSTRING_H

#include <objc/NSObject.h>

#ifndef NS_RETURNS_INNER_POINTER
#define NS_RETURNS_INNER_POINTER __attribute__((objc_returns_inner_pointer))
#endif

typedef struct _NSZone NSZone;

typedef struct _NSRange {
    NSUInteger location;
    NSUInteger length;
} NSRange;
typedef NSRange *NSRangePointer;

static inline NSRange NSMakeRange(NSUInteger location, NSUInteger length)
{
    return (NSRange){location, length};
}

typedef NSUInteger NSStringEncoding;
enum { NSUTF8StringEncoding = 4 };
typedef NSUInteger NSStringEncodingConversionOptions;

@interface NSString : NSObject
@property(readonly) NSUInteger length;
+ (instancetype)stringWithUTF8String:(const char *)nullTerminatedCString;
+ (instancetype)stringWithFormat:(NSString *)format, ...;
- (BOOL)getBytes:(void *)buffer
         maxLength:(NSUInteger)maxBufferCount
        usedLength:(NSUInteger *)usedBufferCount
          encoding:(NSStringEncoding)encoding
           options:(NSStringEncodingConversionOptions)options
             range:(NSRange)range
    remainingRange:(NSRangePointer)leftover;
@end

#endif
