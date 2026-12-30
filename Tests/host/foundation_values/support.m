/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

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

CFHashCode _CFNumberContentsHash(const _CFNumberContents *contents)
{
    CFNumberRef const number =
        CFNumberCreate(kCFAllocatorDefault, kCFNumberFloat64Type, &contents->real);
    CFHashCode const hash = CFHash(number);

    CFRelease(number);
    return hash;
}

@implementation NSObject (NoCoding)

+ (BOOL)supportsSecureCoding
{
    return NO;
}

@end
