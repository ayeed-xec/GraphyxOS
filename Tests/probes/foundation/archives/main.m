// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#include <stdio.h>

#include "../../probe.h"

// ProbeBox is a minimal NSSecureCoding class defined only by the probe, so the
// archive format for an application class is recorded without depending on any
// Foundation type beyond NSString and NSNumber.

@interface ProbeBox : NSObject <NSSecureCoding>
@property(nonatomic, copy) NSString *name;
@property(nonatomic, assign) NSInteger count;
@end

@implementation ProbeBox
+ (BOOL)supportsSecureCoding
{
    return YES;
}
- (void)encodeWithCoder:(NSCoder *)coder
{
    [coder encodeObject:self.name forKey:@"name"];
    [coder encodeInteger:self.count forKey:@"count"];
}
- (instancetype)initWithCoder:(NSCoder *)coder
{
    self = [super init];
    if (self) {
        _name = [[coder decodeObjectOfClass:[NSString class] forKey:@"name"] copy];
        _count = [coder decodeIntegerForKey:@"count"];
    }
    return self;
}
- (BOOL)isEqual:(id)other
{
    if (![other isKindOfClass:[ProbeBox class]])
        return NO;
    ProbeBox *box = other;
    return self.count == box.count && [self.name isEqualToString:box.name];
}
@end

static void report_error(const char *check, NSError *error)
{
    if (!error) {
        probe_note(check, "error=nil");
        return;
    }
    probe_note(check, "domain=%s code=%ld", [[error domain] UTF8String], (long)[error code]);
    probe_note(check, "localized-description=%s", [[error localizedDescription] UTF8String]);
}

static NSSet *allowed_classes(void)
{
    return [NSSet setWithObjects:[NSString class], [NSNumber class], [NSArray class],
                                 [NSDictionary class], [NSData class], [NSDate class],
                                 [NSNull class], nil];
}

static void probe_conforms(void)
{
    Class classes[] = {
        [NSString class],        [NSMutableString class],   [NSArray class],
        [NSMutableArray class],  [NSDictionary class],      [NSMutableDictionary class],
        [NSSet class],           [NSMutableSet class],      [NSData class],
        [NSMutableData class],   [NSNumber class],          [NSDate class],
        [NSNull class],          [NSError class],           [NSException class],
        [NSIndexPath class],     [NSIndexSet class],        [NSCoder class],
        [NSKeyedArchiver class], [NSKeyedUnarchiver class], [ProbeBox class]};
    for (size_t i = 0; i < sizeof(classes) / sizeof(classes[0]); i++) {
        Class cls = classes[i];
        probe_note("conforms", "class=%s secure=%d coding=%d", class_getName(cls),
                   [cls conformsToProtocol:@protocol(NSSecureCoding)] ? 1 : 0,
                   [cls conformsToProtocol:@protocol(NSCoding)] ? 1 : 0);
    }
    probe_note("conforms", "box-supports-secure=%d", [ProbeBox supportsSecureCoding] ? 1 : 0);
}

static void probe_archive(void)
{
    NSError *error = nil;
    NSArray *small = @[ @"a", @1 ];
    NSData *small_data = [NSKeyedArchiver archivedDataWithRootObject:small
                                               requiringSecureCoding:YES
                                                               error:&error];
    if (small_data) {
        probe_note("archive", "case=array length=%lu base64=%s", (unsigned long)[small_data length],
                   [[small_data base64EncodedStringWithOptions:0] UTF8String]);
    }
    else {
        probe_note("archive", "case=array data=nil");
    }
    report_error("archive", error);

    error = nil;
    NSDictionary *dict = @{
        @"string" : @"hello",
        @"int" : @42,
        @"double" : [NSNumber numberWithDouble:2.5],
        @"bool" : @YES,
        @"array" : @[ @1, @2 ],
        @"data" : [@"xyz" dataUsingEncoding:NSUTF8StringEncoding],
        @"date" : [NSDate dateWithTimeIntervalSinceReferenceDate:0],
        @"null" : [NSNull null]
    };
    NSData *dict_data = [NSKeyedArchiver archivedDataWithRootObject:dict
                                              requiringSecureCoding:YES
                                                              error:&error];
    if (dict_data) {
        probe_note("archive", "case=dictionary length=%lu base64=%s",
                   (unsigned long)[dict_data length],
                   [[dict_data base64EncodedStringWithOptions:0] UTF8String]);
    }
    else {
        probe_note("archive", "case=dictionary data=nil");
    }
    report_error("archive", error);

    error = nil;
    ProbeBox *box = [[ProbeBox alloc] init];
    box.name = @"probe";
    box.count = 7;
    NSData *box_data = [NSKeyedArchiver archivedDataWithRootObject:box
                                             requiringSecureCoding:YES
                                                             error:&error];
    if (box_data) {
        probe_note("archive", "case=box length=%lu base64=%s", (unsigned long)[box_data length],
                   [[box_data base64EncodedStringWithOptions:0] UTF8String]);
    }
    else {
        probe_note("archive", "case=box data=nil");
    }
    report_error("archive", error);

    error = nil;
    NSData *unsecure = [NSKeyedArchiver archivedDataWithRootObject:dict
                                             requiringSecureCoding:NO
                                                             error:&error];
    probe_note("archive", "case=insecure secure=%d length=%lu",
               [unsecure isEqual:dict_data] ? 1 : 0, (unsigned long)[unsecure length]);
    report_error("archive", error);
}

static void probe_unarchive(void)
{
    NSError *error = nil;
    NSDictionary *dict = @{
        @"string" : @"hello",
        @"int" : @42,
        @"double" : [NSNumber numberWithDouble:2.5],
        @"bool" : @YES,
        @"array" : @[ @1, @2 ],
        @"data" : [@"xyz" dataUsingEncoding:NSUTF8StringEncoding],
        @"date" : [NSDate dateWithTimeIntervalSinceReferenceDate:0],
        @"null" : [NSNull null]
    };
    NSData *archive = [NSKeyedArchiver archivedDataWithRootObject:dict
                                            requiringSecureCoding:YES
                                                            error:&error];
    probe_note("unarchive", "case=setup archive=%s", archive ? "yes" : "nil");
    report_error("unarchive", error);
    if (!archive)
        return;

    error = nil;
    id decoded = [NSKeyedUnarchiver unarchivedObjectOfClasses:allowed_classes()
                                                     fromData:archive
                                                        error:&error];
    probe_note("unarchive", "case=dict class=%s equal=%d",
               decoded ? object_getClassName(decoded) : "nil", [decoded isEqual:dict] ? 1 : 0);
    report_error("unarchive", error);
    if ([decoded isKindOfClass:[NSDictionary class]]) {
        NSDictionary *restored = decoded;
        NSArray *keys = [[restored allKeys] sortedArrayUsingSelector:@selector(compare:)];
        for (NSString *key in keys) {
            id value = [restored objectForKey:key];
            if ([value isKindOfClass:[NSNumber class]]) {
                NSNumber *number = value;
                probe_note("unarchive", "key=%s class=%s type=%s description=%s", [key UTF8String],
                           object_getClassName(value), [number objCType],
                           [[number description] UTF8String]);
            }
            else if ([value isKindOfClass:[NSDate class]]) {
                NSDate *date = value;
                probe_note("unarchive", "key=%s class=%s since1970=%.0f", [key UTF8String],
                           object_getClassName(value), [date timeIntervalSince1970]);
            }
            else {
                probe_note("unarchive", "key=%s class=%s description=%s", [key UTF8String],
                           object_getClassName(value), [[value description] UTF8String]);
            }
        }
    }

    error = nil;
    NSArray *small = @[ @"a", @1 ];
    NSData *small_archive = [NSKeyedArchiver archivedDataWithRootObject:small
                                                  requiringSecureCoding:YES
                                                                  error:&error];
    id small_decoded = [NSKeyedUnarchiver unarchivedObjectOfClasses:allowed_classes()
                                                           fromData:small_archive
                                                              error:&error];
    probe_note("unarchive", "case=array class=%s equal=%d",
               small_decoded ? object_getClassName(small_decoded) : "nil",
               [small_decoded isEqual:small] ? 1 : 0);
    report_error("unarchive", error);
}

static void probe_custom(void)
{
    NSError *error = nil;
    ProbeBox *box = [[ProbeBox alloc] init];
    box.name = @"probe";
    box.count = 7;
    NSData *archive = [NSKeyedArchiver archivedDataWithRootObject:box
                                            requiringSecureCoding:YES
                                                            error:&error];
    probe_note("custom-archive", "archive=%s", archive ? "yes" : "nil");
    report_error("custom-archive", error);
    if (!archive)
        return;

    NSSet *allowed = [allowed_classes() setByAddingObject:[ProbeBox class]];
    error = nil;
    id decoded = [NSKeyedUnarchiver unarchivedObjectOfClasses:allowed
                                                     fromData:archive
                                                        error:&error];
    ProbeBox *restored = [decoded isKindOfClass:[ProbeBox class]] ? decoded : nil;
    probe_note("custom-archive", "case=allowed class=%s name=%s count=%ld equal=%d",
               decoded ? object_getClassName(decoded) : "nil",
               restored ? [restored.name UTF8String] : "-", restored ? (long)restored.count : -1,
               [decoded isEqual:box] ? 1 : 0);
    report_error("custom-archive", error);
}

static void probe_allow_list(void)
{
    NSError *error = nil;
    ProbeBox *box = [[ProbeBox alloc] init];
    box.name = @"probe";
    box.count = 7;
    NSData *archive = [NSKeyedArchiver archivedDataWithRootObject:box
                                            requiringSecureCoding:YES
                                                            error:&error];
    if (!archive) {
        probe_note("allow-list", "case=setup archive=nil");
        report_error("allow-list", error);
        return;
    }

    // ProbeBox is not in the allow list, so decoding must fail.
    NSSet *only_string = [NSSet setWithObject:[NSString class]];
    error = nil;
    id rejected = [NSKeyedUnarchiver unarchivedObjectOfClasses:only_string
                                                      fromData:archive
                                                         error:&error];
    probe_note("allow-list", "case=box-not-allowed object=%s", rejected ? "decoded" : "nil");
    report_error("allow-list", error);

    // The class is allowed, but the root archive names an unknown class.
    NSData *unknown = nil;
    {
        NSMutableData *data = [NSMutableData dataWithData:archive];
        NSMutableString *text = [[NSMutableString alloc] initWithData:data
                                                             encoding:NSASCIIStringEncoding];
        if (text) {
            [text replaceOccurrencesOfString:@"ProbeBox"
                                  withString:@"NoSuchBox"
                                     options:0
                                       range:NSMakeRange(0, [text length])];
            NSData *replaced = [text dataUsingEncoding:NSASCIIStringEncoding];
            if (replaced && [replaced isEqualToData:archive]) {
                unknown = nil;
            }
            else {
                unknown = replaced;
            }
        }
        if (!unknown) {
            unknown = [@"bplist00" dataUsingEncoding:NSASCIIStringEncoding];
        }
    }
    error = nil;
    id unknown_result = [NSKeyedUnarchiver unarchivedObjectOfClasses:allowed_classes()
                                                            fromData:unknown
                                                               error:&error];
    probe_note("allow-list", "case=unknown-class object=%s", unknown_result ? "decoded" : "nil");
    report_error("allow-list", error);
}

static void probe_malformed(void)
{
    NSError *error = nil;
    NSArray *small = @[ @"a", @1 ];
    NSData *valid = [NSKeyedArchiver archivedDataWithRootObject:small
                                          requiringSecureCoding:YES
                                                          error:&error];
    probe_note("malformed", "case=setup archive=%s", valid ? "yes" : "nil");
    report_error("malformed", error);
    if (!valid)
        return;

    NSData *truncated = [valid subdataWithRange:NSMakeRange(0, [valid length] / 2)];
    error = nil;
    id result = [NSKeyedUnarchiver unarchivedObjectOfClasses:allowed_classes()
                                                    fromData:truncated
                                                       error:&error];
    probe_note("malformed", "case=truncated object=%s", result ? "decoded" : "nil");
    report_error("malformed", error);

    NSData *header_only = [valid subdataWithRange:NSMakeRange(0, 8)];
    error = nil;
    result = [NSKeyedUnarchiver unarchivedObjectOfClasses:allowed_classes()
                                                 fromData:header_only
                                                    error:&error];
    probe_note("malformed", "case=header-only object=%s", result ? "decoded" : "nil");
    report_error("malformed", error);

    NSData *empty = [NSData data];
    error = nil;
    result = [NSKeyedUnarchiver unarchivedObjectOfClasses:allowed_classes()
                                                 fromData:empty
                                                    error:&error];
    probe_note("malformed", "case=empty object=%s", result ? "decoded" : "nil");
    report_error("malformed", error);

    NSData *text = [@"not an archive" dataUsingEncoding:NSUTF8StringEncoding];
    error = nil;
    result = [NSKeyedUnarchiver unarchivedObjectOfClasses:allowed_classes()
                                                 fromData:text
                                                    error:&error];
    probe_note("malformed", "case=text object=%s", result ? "decoded" : "nil");
    report_error("malformed", error);

    // A keyed archive whose root is a string, decoded with an empty allow list.
    NSData *string_archive = [NSKeyedArchiver archivedDataWithRootObject:@"hello"
                                                   requiringSecureCoding:YES
                                                                   error:&error];
    error = nil;
    result = [NSKeyedUnarchiver unarchivedObjectOfClasses:[NSSet set]
                                                 fromData:string_archive
                                                    error:&error];
    probe_note("malformed", "case=empty-allow-list object=%s", result ? "decoded" : "nil");
    report_error("malformed", error);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    @autoreleasepool {
        probe_conforms();
        probe_archive();
        probe_unarchive();
        probe_custom();
        probe_allow_list();
        probe_malformed();
    }
    return 0;
}
