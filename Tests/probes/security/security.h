// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef PROBE_SECURITY_H
#define PROBE_SECURITY_H

#include <CommonCrypto/CommonDigest.h>
#import <Foundation/Foundation.h>
#import <Security/Security.h>
#include <crt_externs.h>
#include <mach-o/dyld.h>
#include <spawn.h>
#include <sys/wait.h>

#include "../probe.h"

__asm__(".linker_option \"-framework\", \"Security\"");

static inline const char *text(NSString *string)
{
    return string != nil ? string.UTF8String : "(null)";
}

static inline NSString *without_addresses(NSString *string)
{
    if (string == nil)
        return nil;
    NSRegularExpression *address =
        [NSRegularExpression regularExpressionWithPattern:@"0x[0-9a-fA-F]{9,12}\\b"
                                                  options:0
                                                    error:nil];
    return [address stringByReplacingMatchesInString:string
                                             options:0
                                               range:NSMakeRange(0, string.length)
                                        withTemplate:@"<address>"];
}

static inline NSString *hex(NSData *data)
{
    NSMutableString *result = [NSMutableString string];
    const unsigned char *bytes = data.bytes;
    for (NSUInteger i = 0; i < data.length; i++)
        [result appendFormat:@"%02x", bytes[i]];
    return result;
}

static inline NSString *bytes_text(NSData *data)
{
    if (data == nil)
        return @"null";
    if (data.length <= 64)
        return [NSString stringWithFormat:@"%lu:%@", (unsigned long)data.length, hex(data)];
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(data.bytes, (CC_LONG)data.length, digest);
    return [NSString stringWithFormat:@"%lu:sha256:%@", (unsigned long)data.length,
                                      hex([NSData dataWithBytes:digest length:sizeof(digest)])];
}

static inline NSArray *sorted_keys(NSDictionary *dictionary)
{
    return [dictionary.allKeys sortedArrayUsingComparator:^(id a, id b) {
      return [[a description] compare:[b description]];
    }];
}

static inline NSString *value_text(id value)
{
    if (value == nil)
        return @"null";
    CFTypeRef cf = (__bridge CFTypeRef)value;
    if (CFGetTypeID(cf) == CFBooleanGetTypeID())
        return [value boolValue] ? @"true" : @"false";
    if ([value isKindOfClass:[NSNumber class]])
        return [NSString stringWithFormat:@"number:%@", value];
    if ([value isKindOfClass:[NSString class]])
        return [NSString stringWithFormat:@"\"%@\"", value];
    if ([value isKindOfClass:[NSData class]])
        return [NSString stringWithFormat:@"data:%@", bytes_text(value)];
    if ([value isKindOfClass:[NSDate class]])
        return [NSString stringWithFormat:@"date:%.0f", [value timeIntervalSinceReferenceDate]];
    if ([value isKindOfClass:[NSURL class]])
        return [NSString stringWithFormat:@"url:%@", [value absoluteString]];
    if ([value isKindOfClass:[NSArray class]]) {
        NSMutableArray *parts = [NSMutableArray array];
        for (id item in value)
            [parts addObject:value_text(item)];
        return [NSString stringWithFormat:@"[%@]", [parts componentsJoinedByString:@", "]];
    }
    if ([value isKindOfClass:[NSDictionary class]]) {
        NSMutableArray *parts = [NSMutableArray array];
        for (id key in sorted_keys(value))
            [parts addObject:[NSString stringWithFormat:@"%@=%@", key,
                                                        value_text([value objectForKey:key])]];
        return [NSString stringWithFormat:@"{%@}", [parts componentsJoinedByString:@", "]];
    }
    return without_addresses(CFBridgingRelease(CFCopyDescription(cf)));
}

static inline NSString *error_text(NSError *error)
{
    if (error == nil)
        return @"error=none";
    NSMutableString *result = [NSMutableString
        stringWithFormat:@"domain=%@ code=%ld text=\"%@\"", error.domain, (long)error.code,
                         without_addresses(error.localizedDescription)];
    [result
        appendFormat:@" info-keys=%@", [sorted_keys(error.userInfo) componentsJoinedByString:@","]];
    NSError *under = error.userInfo[NSUnderlyingErrorKey];
    if (under != nil)
        [result appendFormat:@" underlying=(%@)", error_text(under)];
    return result;
}

static inline NSData *take_data(CFDataRef data)
{
    return CFBridgingRelease(data);
}

static inline NSError *take_error(CFErrorRef error)
{
    return CFBridgingRelease(error);
}

#define VECTOR(name) [NSData dataWithBytes:name length:sizeof(name)]

static inline const char *child_name(void)
{
    return getenv("PROBE_CHILD");
}

static inline void in_child(const char *check, const char *name, NSString * (^body)(void))
{
    const char *const wanted = child_name();
    if (wanted != NULL) {
        if (strcmp(wanted, name) != 0)
            return;
        quiet_signals();
        @autoreleasepool {
            @try {
                probe_note(check, "case=%s %s", name, text(body()));
            }
            @catch (NSException *exception) {
                probe_note(check, "case=%s raised=%s reason=\"%s\"", name, text(exception.name),
                           text(without_addresses(exception.reason)));
            }
        }
        _exit(0);
    }
    char path[4096];
    char directory[4096];
    uint32_t size = sizeof(path);
    must(_NSGetExecutablePath(path, &size) == 0, "executable path");
    must(getcwd(directory, sizeof(directory)) != NULL, "getcwd");
    char *const arguments[] = {path, directory, NULL};
    pid_t process = 0;
    int status = 0;
    must(setenv("PROBE_CHILD", name, 1) == 0, "setenv");
    must(posix_spawn(&process, path, NULL, NULL, arguments, *_NSGetEnviron()) == 0, "spawn");
    must(unsetenv("PROBE_CHILD") == 0, "unsetenv");
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (signal_of(status) != 0)
        probe_note(check, "case=%s signal=%d", name, signal_of(status));
}

#endif
