/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>

void _NSRaise(NSString *name, NSString *format, ...)
{
    va_list arguments;

    va_start(arguments, format);
    [NSException raise:name format:format arguments:arguments];
    va_end(arguments);
    abort();
}

void _CFNumberGetContents(CFTypeRef number, _CFNumberContents *contents)
{
    NSNumber *const object = (NSNumber *)number;
    char const code = [object objCType][0];

    *contents = (_CFNumberContents){.type = kCFNumberSInt64Type};
    if (code == 'f' || code == 'd') {
        contents->type = code == 'f' ? kCFNumberFloat32Type : kCFNumberFloat64Type;
        contents->real = [object doubleValue];
    }
    else if (code == 'Q')
        contents->integer = [object unsignedLongLongValue];
    else
        contents->integer = [object longLongValue];
}

Boolean _CFNumberContentsAreReal(const _CFNumberContents *contents)
{
    return contents->type == kCFNumberFloat32Type || contents->type == kCFNumberFloat64Type;
}

__attribute__((no_sanitize("float-cast-overflow"))) CFHashCode
_CFNumberContentsHash(const _CFNumberContents *contents)
{
    double const size = fabs(contents->real), whole = floor(size + 0.5);
    double const rest = (size - whole) * 0x1p64;
    CFHashCode const hash = (CFHashCode)2654435761 * (CFHashCode)fmod(whole, 0x1p64);

    if (rest < 0)
        return hash - (CFHashCode)-rest;
    return rest > 0 ? hash + (CFHashCode)rest : hash;
}

long allocationsLeft = -1;
BOOL allocationFailed;

static BOOL Fails(void)
{
    if (allocationsLeft < 0 || allocationsLeft-- > 0)
        return NO;
    allocationFailed = YES;
    return YES;
}

void *TestCalloc(size_t count, size_t size)
{
    return Fails() ? NULL : calloc(count, size);
}

id TestCreateInstance(Class name, size_t extra)
{
    return Fails() ? nil : class_createInstance(name, extra);
}

int TestSetSpecific(pthread_key_t key, const void *value)
{
    return Fails() ? ENOMEM : pthread_setspecific(key, value);
}

CFStringRef TestCreateWithBytes(CFAllocatorRef allocator, const UInt8 *bytes, CFIndex length,
                                CFStringEncoding encoding, Boolean external)
{
    return Fails() ? NULL : CFStringCreateWithBytes(allocator, bytes, length, encoding, external);
}

CFStringRef TestCreateWithCharacters(CFAllocatorRef allocator, const UniChar *units, CFIndex length)
{
    return Fails() ? NULL : CFStringCreateWithCharacters(allocator, units, length);
}

@implementation NSObject (NoCoding)

+ (BOOL)supportsSecureCoding
{
    return NO;
}

@end
