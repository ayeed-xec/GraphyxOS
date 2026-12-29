// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#include <stdio.h>

#include "../../probe.h"

// Records exception names and reasons and NSError domains, codes and user info
// for fixed mistakes. Paths are relative to the empty work directory the runner
// creates, so no result line carries a home path.

static void report_exception(const char *check, NSException *exception)
{
    probe_note(check, "name=%s class=%s reason=%s userinfo=%lu", [[exception name] UTF8String],
               object_getClassName(exception), [[exception reason] UTF8String],
               (unsigned long)[[exception userInfo] count]);
}

static void report_error(const char *check, NSError *error)
{
    if (!error) {
        probe_note(check, "error=nil");
        return;
    }
    NSArray *keys = [[error userInfo] allKeys];
    keys = [keys sortedArrayUsingSelector:@selector(compare:)];
    NSMutableString *info = [NSMutableString string];
    for (NSUInteger i = 0; i < [keys count]; i++) {
        NSString *key = [keys objectAtIndex:i];
        id value = [[error userInfo] objectForKey:key];
        if (i > 0)
            [info appendString:@","];
        [info appendFormat:@"%@:<%s>", key, object_getClassName(value)];
    }
    probe_note(check, "domain=%s code=%ld keys=%s", [[error domain] UTF8String], (long)[error code],
               [info length] ? [info UTF8String] : "-");
    probe_note(check, "description=%s", [[error description] UTF8String]);
    probe_note(check, "localized-description=%s", [[error localizedDescription] UTF8String]);
    probe_note(check, "failure-reason=%s",
               [[[error localizedFailureReason] description] UTF8String]);
    probe_note(check, "recovery-suggestion=%s",
               [[[error localizedRecoverySuggestion] description] UTF8String]);
}

static void probe_exceptions(void)
{
    @try {
        NSMutableArray *array = [NSMutableArray array];
        id nil_object = nil;
        [array addObject:nil_object];
        probe_note("exception", "case=add-nil outcome=no-exception");
    }
    @catch (NSException *exception) {
        probe_note("exception", "case=add-nil outcome=raised");
        report_exception("exception", exception);
    }

    @try {
        NSArray *array = [NSArray array];
        (void)[array objectAtIndex:0];
        probe_note("exception", "case=array-empty-object-at-index outcome=no-exception");
    }
    @catch (NSException *exception) {
        probe_note("exception", "case=array-empty-object-at-index outcome=raised");
        report_exception("exception", exception);
    }

    @try {
        NSMutableArray *array = [NSMutableArray arrayWithObjects:@1, @2, nil];
        [array replaceObjectAtIndex:5 withObject:@3];
        probe_note("exception", "case=replace-out-of-range outcome=no-exception");
    }
    @catch (NSException *exception) {
        probe_note("exception", "case=replace-out-of-range outcome=raised");
        report_exception("exception", exception);
    }

    @try {
        NSDictionary *dictionary = [NSDictionary dictionary];
        NSString *nil_key = nil;
        (void)[dictionary objectForKey:nil_key];
        probe_note("exception", "case=dict-key-nil outcome=no-exception");
    }
    @catch (NSException *exception) {
        probe_note("exception", "case=dict-key-nil outcome=raised");
        report_exception("exception", exception);
    }

    @try {
        NSString *nil_string = nil;
        [@"abc" rangeOfString:nil_string];
        probe_note("exception", "case=string-range-of-nil outcome=no-exception");
    }
    @catch (NSException *exception) {
        probe_note("exception", "case=string-range-of-nil outcome=raised");
        report_exception("exception", exception);
    }

    @try {
        NSMutableString *string = [NSMutableString stringWithString:@"abc"];
        [string deleteCharactersInRange:NSMakeRange(2, 5)];
        probe_note("exception", "case=string-delete-out-of-range outcome=no-exception");
    }
    @catch (NSException *exception) {
        probe_note("exception", "case=string-delete-out-of-range outcome=raised");
        report_exception("exception", exception);
    }

    @try {
        [NSException raise:NSInvalidArgumentException format:@"probe %d", 1];
    }
    @catch (NSException *exception) {
        report_exception("exception", exception);
    }

    @try {
        NSException *thrown = [NSException exceptionWithName:NSGenericException
                                                      reason:@"probe reason"
                                                    userInfo:@{
                                                        @"k" : @1
                                                    }];
        [thrown raise];
    }
    @catch (NSException *exception) {
        report_exception("exception", exception);
    }

    @try {
        [NSException raise:NSInternalInconsistencyException format:@"probe inconsistency"];
    }
    @catch (NSException *exception) {
        report_exception("exception", exception);
    }

    @try {
        [NSException raise:NSMallocException format:@"probe malloc"];
    }
    @catch (NSException *exception) {
        report_exception("exception", exception);
    }

    NSException *copy = [[NSException exceptionWithName:NSRangeException
                                                 reason:@"probe"
                                               userInfo:@{
                                                   @"a" : @1
                                               }] copy];
    probe_note("exception", "case=copy name=%s reason=%s userinfo=%lu", [[copy name] UTF8String],
               [[copy reason] UTF8String], (unsigned long)[[copy userInfo] count]);
}

static void probe_nserror(void)
{
    NSError *simple = [NSError errorWithDomain:NSCocoaErrorDomain
                                          code:NSFileNoSuchFileError
                                      userInfo:@{
                                          NSLocalizedDescriptionKey : @"probe description",
                                          NSLocalizedFailureReasonErrorKey : @"probe reason",
                                          NSLocalizedRecoverySuggestionErrorKey : @"probe recovery"
                                      }];
    report_error("nserror", simple);

    NSError *underlying = [NSError errorWithDomain:NSPOSIXErrorDomain code:ENOENT userInfo:nil];
    NSError *wrapped = [NSError errorWithDomain:NSCocoaErrorDomain
                                           code:NSFileReadNoSuchFileError
                                       userInfo:@{
                                           NSLocalizedDescriptionKey : @"probe wrapped",
                                           NSUnderlyingErrorKey : underlying
                                       }];
    report_error("nserror", wrapped);

    NSError *another = [NSError errorWithDomain:NSCocoaErrorDomain
                                           code:NSFileNoSuchFileError
                                       userInfo:@{
                                           NSLocalizedDescriptionKey : @"probe description",
                                           NSLocalizedFailureReasonErrorKey : @"probe reason",
                                           NSLocalizedRecoverySuggestionErrorKey : @"probe recovery"
                                       }];
    probe_note("nserror", "equal=%d hash-equal=%d copy-same=%d", [simple isEqual:another] ? 1 : 0,
               [simple hash] == [another hash] ? 1 : 0, [simple copy] == simple ? 1 : 0);
    probe_note("nserror", "description-equal=%d",
               [[simple description] isEqualToString:[another description]] ? 1 : 0);
}

static void probe_file_missing(void)
{
    NSError *error = nil;
    NSString *contents = [NSString stringWithContentsOfFile:@"missing.txt"
                                                   encoding:NSUTF8StringEncoding
                                                      error:&error];
    probe_note("file-missing", "contents=%s", contents ? "found" : "nil");
    report_error("file-missing", error);

    error = nil;
    BOOL wrote = [@"x" writeToFile:@"no-such-dir/out.txt"
                        atomically:YES
                          encoding:NSUTF8StringEncoding
                             error:&error];
    probe_note("file-missing", "write=%d", wrote ? 1 : 0);
    report_error("file-missing", error);

    error = nil;
    NSData *data = [NSData dataWithContentsOfFile:@"missing.bin" options:0 error:&error];
    probe_note("file-missing", "data=%s", data ? "found" : "nil");
    report_error("file-missing", error);

    error = nil;
    BOOL removed = [[NSFileManager defaultManager] removeItemAtPath:@"missing-remove.txt"
                                                              error:&error];
    probe_note("file-missing", "remove=%d", removed ? 1 : 0);
    report_error("file-missing", error);
}

static void probe_json(void)
{
    NSData *truncated = [@"{" dataUsingEncoding:NSUTF8StringEncoding];
    NSError *error = nil;
    id parsed = [NSJSONSerialization JSONObjectWithData:truncated options:0 error:&error];
    probe_note("json", "case=truncated result=%s", parsed ? "parsed" : "nil");
    report_error("json", error);

    NSData *fragment = [@"1" dataUsingEncoding:NSUTF8StringEncoding];
    error = nil;
    parsed = [NSJSONSerialization JSONObjectWithData:fragment options:0 error:&error];
    probe_note("json", "case=fragment result=%s", parsed ? "parsed" : "nil");
    report_error("json", error);

    error = nil;
    parsed = [NSJSONSerialization JSONObjectWithData:fragment
                                             options:NSJSONReadingFragmentsAllowed
                                               error:&error];
    probe_note("json", "case=fragment-allowed result=%s", parsed ? "parsed" : "nil");
    report_error("json", error);

    NSData *valid = [@"{\"a\":1}" dataUsingEncoding:NSUTF8StringEncoding];
    error = nil;
    parsed = [NSJSONSerialization JSONObjectWithData:valid options:0 error:&error];
    probe_note("json", "case=valid result=%s error=%s", parsed ? "parsed" : "nil",
               error ? "yes" : "no");

    error = nil;
    NSData *written = [NSJSONSerialization dataWithJSONObject:@[ @1, @2 ] options:0 error:&error];
    probe_note("json", "case=write data=%s text=%s", written ? "yes" : "no",
               written ? [[[NSString alloc] initWithData:written
                                                encoding:NSUTF8StringEncoding] UTF8String]
                       : "-");
    report_error("json", error);
}

static void probe_plist(void)
{
    NSData *garbage = [@"not a plist" dataUsingEncoding:NSUTF8StringEncoding];
    NSError *error = nil;
    id plist = [NSPropertyListSerialization propertyListWithData:garbage
                                                         options:0
                                                          format:NULL
                                                           error:&error];
    probe_note("plist", "case=garbage result=%s", plist ? "parsed" : "nil");
    report_error("plist", error);

    NSData *truncated =
        [@"<?xml version=\"1.0\"?><plist><dict><key>a" dataUsingEncoding:NSUTF8StringEncoding];
    error = nil;
    plist = [NSPropertyListSerialization propertyListWithData:truncated
                                                      options:0
                                                       format:NULL
                                                        error:&error];
    probe_note("plist", "case=truncated result=%s", plist ? "parsed" : "nil");
    report_error("plist", error);

    NSDictionary *value = @{@"a" : @[ @1, @"two" ]};
    error = nil;
    NSData *xml = [NSPropertyListSerialization dataWithPropertyList:value
                                                             format:NSPropertyListXMLFormat_v1_0
                                                            options:0
                                                              error:&error];
    probe_note("plist", "case=write-xml data=%s error=%s", xml ? "yes" : "no",
               error ? "yes" : "no");
    if (xml) {
        NSString *text = [[NSString alloc] initWithData:xml encoding:NSUTF8StringEncoding];
        probe_note("plist", "case=write-xml-text=%s", [text UTF8String]);
    }
    NSData *binary =
        [NSPropertyListSerialization dataWithPropertyList:value
                                                   format:NSPropertyListBinaryFormat_v1_0
                                                  options:0
                                                    error:&error];
    probe_note("plist", "case=write-binary first-bytes=%02x%02x%02x%02x%02x%02x%02x%02x",
               binary && [binary length] >= 8 ? ((unsigned char *)[binary bytes])[0] : 0,
               binary && [binary length] >= 8 ? ((unsigned char *)[binary bytes])[1] : 0,
               binary && [binary length] >= 8 ? ((unsigned char *)[binary bytes])[2] : 0,
               binary && [binary length] >= 8 ? ((unsigned char *)[binary bytes])[3] : 0,
               binary && [binary length] >= 8 ? ((unsigned char *)[binary bytes])[4] : 0,
               binary && [binary length] >= 8 ? ((unsigned char *)[binary bytes])[5] : 0,
               binary && [binary length] >= 8 ? ((unsigned char *)[binary bytes])[6] : 0,
               binary && [binary length] >= 8 ? ((unsigned char *)[binary bytes])[7] : 0);
}

static void probe_unarchive(void)
{
    NSData *garbage = [@"garbage" dataUsingEncoding:NSUTF8StringEncoding];
    NSError *error = nil;
    id object = [NSKeyedUnarchiver unarchivedObjectOfClasses:[NSSet setWithObject:[NSString class]]
                                                    fromData:garbage
                                                       error:&error];
    probe_note("unarchive", "case=garbage object=%s", object ? "decoded" : "nil");
    report_error("unarchive", error);

    NSData *empty = [NSData data];
    error = nil;
    object = [NSKeyedUnarchiver unarchivedObjectOfClasses:[NSSet setWithObject:[NSString class]]
                                                 fromData:empty
                                                    error:&error];
    probe_note("unarchive", "case=empty object=%s", object ? "decoded" : "nil");
    report_error("unarchive", error);

    error = nil;
    id root = nil;
    NSKeyedUnarchiver *unarchiver = [[NSKeyedUnarchiver alloc] initForReadingFromData:empty
                                                                                error:&error];
    probe_note("unarchive", "case=init-empty unarchiver=%s", unarchiver ? "yes" : "nil");
    report_error("unarchive", error);
    if (unarchiver) {
        @try {
            root = [unarchiver decodeObjectOfClass:[NSString class]
                                            forKey:NSKeyedArchiveRootObjectKey];
            probe_note("unarchive", "case=decode-empty root=%s", root ? "decoded" : "nil");
        }
        @catch (NSException *exception) {
            probe_note("unarchive", "case=decode-empty outcome=raised");
            report_exception("unarchive", exception);
        }
        [unarchiver finishDecoding];
    }
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    @autoreleasepool {
        probe_exceptions();
        probe_nserror();
        probe_file_missing();
        probe_json();
        probe_plist();
        probe_unarchive();
    }
    return 0;
}
