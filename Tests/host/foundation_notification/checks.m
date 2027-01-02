/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The NSNotification cases of probe foundation/notifications (R66), printed one per line. */

#import <Foundation/Foundation.h>
#include <objc/runtime.h>

#ifdef OURS
#include "ours.h"
void _NSRaise(NSString *name, NSString *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    NSString *const reason = [[NSString alloc] initWithFormat:format arguments:arguments];
    va_end(arguments);
    [NSException raise:name format:@"%@", reason];
    abort();
}
#endif

@interface Listener : NSObject
@end
@implementation Listener
@end

static id nothing;

static NSString *shown(id object)
{
    if (object == nil)
        return @"(null)";
    return [NSString stringWithFormat:@"%@", object];
}

static NSString *text(NSString * (^body)(void))
{
    @try {
        return body();
    }
    @catch (NSException *exception) {
        return [NSString stringWithFormat:@"raised=%@ reason=%@ userinfo=%@", exception.name,
                                          exception.reason, shown(exception.userInfo)];
    }
}

static NSString *without_addresses(NSString *string)
{
    if (string == nil)
        return nil;
    NSString *const replaced =
        [string stringByReplacingOccurrencesOfString:@"0x[0-9a-f]+"
                                          withString:@"<address>"
                                             options:NSRegularExpressionSearch
                                               range:NSMakeRange(0, [string length])];
    NSString *const ours =
        [replaced stringByReplacingOccurrencesOfString:@"OurNSConcreteNotification"
                                            withString:@"NSConcreteNotification"];
    return [[ours stringByReplacingOccurrencesOfString:@"OurNSNotification"
                                            withString:@"NSNotification"]
        stringByReplacingOccurrencesOfString:@"OurMine"
                                  withString:@"Mine"];
}

static void out(const char *section, const char *name, NSString *value)
{
    printf("%s case=%s value=%s\n", section, name,
           [[without_addresses(value) description] UTF8String]);
}

@interface Mine : NSNotification
@end
@implementation Mine
- (NSString *)name
{
    return @"Mine";
}
- (id)object
{
    return @"mine-object";
}
- (NSDictionary *)userInfo
{
    return @{@"k" : @1};
}
@end

@interface Empty : NSNotification
@end
@implementation Empty
@end

static id note(NSString *name, id object, NSDictionary *userInfo)
{
    return [NSNotification notificationWithName:name object:object userInfo:userInfo];
}

int main(void)
{
    @autoreleasepool {
        out("notification", "class",
            [NSString stringWithFormat:@"name=%s superclass=%s",
                                       class_getName([NSNotification class]),
                                       class_getName(class_getSuperclass([NSNotification class]))]);
        out("notification", "init", text(^NSString * {
              return [[NSNotification alloc] init].name;
            }));
        out("notification", "subclass-init", text(^NSString * {
              return [[Mine alloc] init].name;
            }));
        out("notification", "subclass-designated-init", text(^NSString * {
              Empty *const empty = [[Empty alloc] initWithName:@"E" object:@"o" userInfo:nil];
              return [NSString stringWithFormat:@"%s", object_getClassName(empty)];
            }));
        out("notification", "subclass-class-method", text(^NSString * {
              id const empty = [Empty notificationWithName:@"E" object:nil];
              return empty == nil ? @"nil"
                                  : [NSString stringWithFormat:@"%s", object_getClassName(empty)];
            }));
        out("notification", "nil-name-class-method", text(^NSString * {
              id const n = [NSNotification notificationWithName:nil object:nil];
              return [NSString stringWithFormat:@"%@:(%@)", n == nil ? @"nil" : @"some", shown(n)];
            }));
        out("notification", "nil-name-init", text(^NSString * {
              id const n = [[NSNotification alloc] initWithName:nil object:nil userInfo:nil];
              return [NSString stringWithFormat:@"%@:(%@)", n == nil ? @"nil" : @"some", shown(n)];
            }));
        out("notification", "plain-name", text(^NSString * {
              id const n = note(@"N", @"o", nil);
              return [NSString stringWithFormat:@"name=%@ object=%@ info=%@", [n name],
                                                shown([n object]), shown([n userInfo])];
            }));
        out("notification", "name-not-copied", text(^NSString * {
              NSMutableString *const name = [NSMutableString stringWithString:@"N"];
              NSNotification *const n = note(name, nil, nil);
              [name appendString:@"X"];
              return [NSString stringWithFormat:@"name=%@ same=%d", [n name], [n name] == name];
            }));
        out("notification", "user-info", text(^NSString * {
              NSDictionary *const info = @{@"a" : @1};
              NSNotification *const n = note(@"N", nil, info);
              return [NSString stringWithFormat:@"same=%d count=%lu", [n userInfo] == info,
                                                (unsigned long)[[n userInfo] count]];
            }));
        out("notification", "userinfo-mutates", text(^NSString * {
              NSMutableDictionary *const info = [NSMutableDictionary dictionaryWithObject:@1
                                                                                   forKey:@"a"];
              NSNotification *const n = note(@"N", nil, info);
              [info setObject:@2 forKey:@"b"];
              return [NSString stringWithFormat:@"count=%lu", (unsigned long)[[n userInfo] count]];
            }));
        out("notification", "object-held", text(^NSString * {
              __weak id weak;
              NSNotification *n;
              @autoreleasepool {
                  id const object = [NSObject new];
                  weak = object;
                  n = note(@"N", object, nil);
              }
              return [NSString stringWithFormat:@"alive=%d object=%s", weak != nil,
                                                object_getClassName([n object])];
            }));
        out("notification", "equality", text(^NSString * {
              NSMutableString *const equal_object = [NSMutableString stringWithString:@"o"];
              NSNotification *const one = note(@"N", @"o", @{@"a" : @1});
              return [NSString
                  stringWithFormat:@"same-parts=%d other-name=%d equal-object=%d other-object=%d "
                                   @"other-info=%d nil-info=%d empty-against-nil=%d nil-objects=%d "
                                   @"string=%d nil=%d",
                                   [one isEqual:note(
                                                    @"N", @"o",
                                                    @{@"a" : @1})],
                                   [one isEqual:note(
                                                    @"M", @"o",
                                                    @{@"a" : @1})],
                                   [one isEqual:note(
                                                    @"N", equal_object,
                                                    @{@"a" : @1})],
                                   [one isEqual:note(
                                                    @"N", @"p",
                                                    @{@"a" : @1})],
                                   [one isEqual:note(
                                                    @"N", @"o",
                                                    @{@"a" : @2})],
                                   [one isEqual:note(@"N", @"o", nil)],
                                   [note(@"N", nil, @{}) isEqual:note(@"N", nil, nil)],
                                   [note(@"N", nil, nil) isEqual:note(@"N", nil, nil)],
                                   [one isEqual:@"N"], [one isEqual:nothing]];
            }));
        out("notification", "hash", text(^NSString * {
              NSNotification *const one = note(@"N", @"o", @{@"a" : @1});
              return [NSString
                  stringWithFormat:@"same-parts=%d other-info=%d other-object=%d name-hash=%d",
                                   [one hash] == [note(
                                                     @"N", @"o",
                                                     @{@"a" : @1}) hash],
                                   [one hash] == [note(@"N", @"o", nil) hash],
                                   [one hash] == [note(
                                                     @"N", @"p",
                                                     @{@"a" : @1}) hash],
                                   [one hash] == [@"N" hash]];
            }));
        out("notification", "copy", text(^NSString * {
              NSNotification *const one = note(@"N", @"o", nil);
              Mine *const mine = [Mine alloc];
              id const copy_of_mine = [mine copy];
              return [NSString
                  stringWithFormat:@"same=%d subclass=%s subclass-same=%d", [one copy] == one,
                                   object_getClassName(copy_of_mine), copy_of_mine == mine];
            }));
        out("notification", "description-name-only", [note(@"N", nil, nil) description]);
        out("notification", "description-object", [note(@"N", @"o", nil) description]);
        out("notification", "description-all", [note(@"N", @"o", @{@"a" : @1}) description]);
        out("notification", "description-empty-info", [note(@"N", nil, @{}) description]);
        out("notification", "description-subclass", [[Mine alloc] description]);
        out("notification", "debugDescription", [note(@"N", @"o", nil) debugDescription]);
        out("notification", "subclass-equal", text(^NSString * {
              Mine *const mine = [Mine alloc];
              NSNotification *const same = note(@"Mine", @"mine-object", @{@"k" : @1});
              return [NSString stringWithFormat:@"mine-first=%d concrete-first=%d hash=%d",
                                                [mine isEqual:same], [same isEqual:mine],
                                                [mine hash] == [same hash]];
            }));
        out("notification", "abstract-name", text(^NSString * {
              return [[Empty alloc] name];
            }));
        out("notification", "abstract-object", text(^NSString * {
              return shown([[Empty alloc] object]);
            }));
        out("notification", "abstract-userInfo", text(^NSString * {
              return shown([[Empty alloc] userInfo]);
            }));
    }
    return 0;
}
