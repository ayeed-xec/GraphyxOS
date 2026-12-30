// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef CFNETWORK_PROBE_H
#define CFNETWORK_PROBE_H

#import <CFNetwork/CFNetwork.h>
#import <Foundation/Foundation.h>
#import <objc/runtime.h>

#include "../probe.h"

__asm__(".linker_option \"-framework\", \"CFNetwork\"");

static inline NSString *show(id value)
{
    if (value == nil)
        return @"nil";
    if ([value isKindOfClass:[NSArray class]]) {
        NSMutableArray *parts = [NSMutableArray array];
        for (id item in value)
            [parts addObject:show(item)];
        return [NSString stringWithFormat:@"[%@]", [parts componentsJoinedByString:@", "]];
    }
    if ([value isKindOfClass:[NSDictionary class]]) {
        NSMutableArray *parts = [NSMutableArray array];
        for (id key in value)
            [parts addObject:[NSString stringWithFormat:@"%@: %@", show(key), show(value[key])]];
        [parts sortUsingSelector:@selector(compare:)];
        return [NSString stringWithFormat:@"{%@}", [parts componentsJoinedByString:@", "]];
    }
    if ([value isKindOfClass:[NSNumber class]])
        return [value stringValue];
    if ([value isKindOfClass:[NSDate class]])
        return [NSString stringWithFormat:@"date(%.0f)", [value timeIntervalSince1970]];
    if ([value isKindOfClass:[NSURL class]])
        return [NSString stringWithFormat:@"url(%@)", [value absoluteString]];
    if ([value isKindOfClass:[NSData class]])
        value = [[NSString alloc] initWithData:value encoding:NSISOLatin1StringEncoding];
    if (![value isKindOfClass:[NSString class]])
        return [NSString stringWithFormat:@"<%s>", object_getClassName(value)];
    NSMutableString *text = [NSMutableString stringWithString:@"\""];
    NSUInteger length = MIN([value length], 1500u);
    for (NSUInteger i = 0; i < length; i++) {
        unichar c = [value characterAtIndex:i];
        if (c == '\r')
            [text appendString:@"\\r"];
        else if (c == '\n')
            [text appendString:@"\\n"];
        else if (c == '"')
            [text appendString:@"\\\""];
        else if (c < 32 || c > 126)
            [text appendFormat:@"\\u%04x", c];
        else
            [text appendFormat:@"%C", c];
    }
    if (length < [value length])
        [text appendFormat:@"...(%lu)", (unsigned long)[value length]];
    [text appendString:@"\""];
    return text;
}

static inline void say(const char *check, NSString *format, ...) NS_FORMAT_FUNCTION(2, 3);
static inline void say(const char *check, NSString *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    NSString *text = [[NSString alloc] initWithFormat:format arguments:arguments];
    va_end(arguments);
    probe_note(check, "%s", text.UTF8String);
}

static inline NSString *replaced(NSString *text, NSString *pattern, NSString *with)
{
    return [text stringByReplacingOccurrencesOfString:pattern
                                           withString:with
                                              options:NSRegularExpressionSearch
                                                range:NSMakeRange(0, text.length)];
}

static inline NSString *scrubbed(NSString *text)
{
    text = replaced(text, @"0x[0-9a-fA-F]{5,}", @"PTR");
    text = replaced(text, @"[0-9A-F]{8}(-[0-9A-F]{4}){3}-[0-9A-F]{12}", @"UUID");
    return replaced(text, @"created:'[^']*'", @"created:'DATE'");
}

static inline void attempt(const char *check, NSString *name, NSString * (^body)(void))
{
    @autoreleasepool {
        @try {
            say(check, @"case=%@ value=%@", name, body());
        }
        @catch (NSException *exception) {
            say(check, @"case=%@ raised=%@ reason=%@", name, exception.name,
                show(scrubbed(exception.reason)));
        }
    }
}

#endif
