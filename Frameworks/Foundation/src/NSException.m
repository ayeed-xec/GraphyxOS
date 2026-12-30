/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"
#include <stdarg.h>

NSExceptionName const NSGenericException = @"NSGenericException";
NSExceptionName const NSRangeException = @"NSRangeException";
NSExceptionName const NSInvalidArgumentException = @"NSInvalidArgumentException";
NSExceptionName const NSInternalInconsistencyException = @"NSInternalInconsistencyException";
NSExceptionName const NSMallocException = @"NSMallocException";
NSExceptionName const NSObjectInaccessibleException = @"NSObjectInaccessibleException";
NSExceptionName const NSParseErrorException = @"NSParseErrorException";
NSExceptionName const NSFileHandleOperationException = @"NSFileHandleOperationException";

void _NSRaise(NSString *name, NSString *format, ...)
{
    va_list arguments;

    va_start(arguments, format);
    [NSException raise:name format:format arguments:arguments];
    va_end(arguments);
    __builtin_unreachable();
}

void _NSRaiseRange(NSString *receiver, SEL selector, NSRange range, NSUInteger length)
{
    [NSException
         raise:NSRangeException
        format:@"*** -[%s %s]: Range {%lu, %lu} out of bounds; string length %lu",
               object_getClassName(receiver), sel_getName(selector), (unsigned long)range.location,
               (unsigned long)range.length, (unsigned long)length];
    __builtin_unreachable();
}

id _NSCreateInstance(Class cls, SEL selector)
{
    id const object = class_createInstance(cls, 0);

    if (object == nil)
        _NSRaise(NSMallocException, @"*** +[%s %s]: no memory for the object", class_getName(cls),
                 sel_getName(selector));
    return object;
}

void _NSRaiseNotConcrete(id receiver, SEL selector)
{
    _NSRaise(NSInvalidArgumentException,
             @"*** initialization method -%s cannot be sent to an abstract object of class %s: "
             @"Create a concrete instance!",
             sel_getName(selector), object_getClassName(receiver));
}
