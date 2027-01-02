// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R202: NSSimpleCString: whether it exists on macOS, which operations make one,
// and what such a string answers.

#import <Foundation/Foundation.h>
#include <objc/runtime.h>

#include "../../probe.h"

static const char *class_of(id object)
{
    return object != nil ? class_getName(object_getClass(object)) : "(nil)";
}

static void line(const char *name, id string)
{
    NSString *const text = [string isKindOfClass:[NSString class]] ? string : @"";
    probe_note("make", "case=%s class=%s len=%lu value=<%s>", name, class_of(string),
               (unsigned long)[text length], [text UTF8String]);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    Class const simple = NSClassFromString(@"NSSimpleCString");
    probe_note(
        "class", "NSSimpleCString found=%d super=%s size=%zu meta-super=%s", (int)(simple != Nil),
        simple != Nil ? class_getName(class_getSuperclass(simple)) : "-",
        simple != Nil ? class_getInstanceSize(simple) : (size_t)0,
        simple != Nil ? class_getName(class_getSuperclass(object_getClass((id)simple))) : "-");
    if (simple != Nil) {
        unsigned int count = 0;
        Method *const methods = class_copyMethodList(simple, &count);
        for (unsigned int i = 0; i < count; i++)
            probe_note("method", "instance=%s", sel_getName(method_getName(methods[i])));
        free(methods);
        Protocol *__unsafe_unretained *const protocols = class_copyProtocolList(simple, &count);
        for (unsigned int i = 0; i < count; i++)
            probe_note("protocol", "name=%s", protocol_getName(protocols[i]));
        free(protocols);
    }

    @autoreleasepool {
        const char *const c = "simple text";
        NSString *const literal = @"simple text";
        NSString *const empty = @"";
        line("literal", literal);
        line("stringWithUTF8String", [NSString stringWithUTF8String:c]);
        line("initWithUTF8String", [[NSString alloc] initWithUTF8String:c]);
        line("initWithCString-encoding", [[NSString alloc] initWithCString:c
                                                                  encoding:NSUTF8StringEncoding]);
        line("stringWithCString-encoding", [NSString stringWithCString:c
                                                              encoding:NSUTF8StringEncoding]);
        line("initWithBytes-encoding", [[NSString alloc] initWithBytes:c
                                                                length:strlen(c)
                                                              encoding:NSUTF8StringEncoding]);
        char *const owned = strdup(c);
        line("initWithBytesNoCopy-free", [[NSString alloc] initWithBytesNoCopy:owned
                                                                        length:strlen(c)
                                                                      encoding:NSUTF8StringEncoding
                                                                  freeWhenDone:YES]);
        char *const kept = strdup(c);
        line("initWithBytesNoCopy-keep", [[NSString alloc] initWithBytesNoCopy:kept
                                                                        length:strlen(c)
                                                                      encoding:NSUTF8StringEncoding
                                                                  freeWhenDone:NO]);
        unichar chars[11];
        for (NSUInteger i = 0; i < 11; i++)
            chars[i] = (unichar)c[i];
        line("initWithCharacters", [[NSString alloc] initWithCharacters:chars length:11]);
        line("stringWithCharacters", [NSString stringWithCharacters:chars length:11]);
        line("initWithString", [[NSString alloc] initWithString:literal]);
        line("stringWithString", [NSString stringWithString:literal]);
        line("literal-copy", [literal copy]);
        line("literal-mutableCopy", [literal mutableCopy]);
        NSMutableString *const mutable = [NSMutableString stringWithString:literal];
        line("mutable-copy", [mutable copy]);
        line("mutable-copy-twice", [[mutable copy] copy]);
        line("mutable-stringWithCapacity", [NSMutableString stringWithCapacity:32]);
        line("stringWithFormat", [NSString stringWithFormat:@"%d", 42]);
        line("substring", [@"a simple text here" substringWithRange:NSMakeRange(2, 11)]);
        line("append-empty", [literal stringByAppendingString:empty]);
        line("append-char", [literal stringByAppendingString:@"!"]);
        line("components", [@"a simple text here" componentsSeparatedByString:@" "][1]);
        line("initWithData",
             [[NSString alloc] initWithData:[literal dataUsingEncoding:NSUTF8StringEncoding]
                                   encoding:NSUTF8StringEncoding]);
        line("empty-string", empty);
        line("empty-init", [[NSString alloc] init]);
        line("stringWithString-empty", [NSString stringWithString:empty]);
        line("short-utf8", [NSString stringWithUTF8String:"ab"]);
        line("long-utf8",
             [NSString stringWithUTF8String:"0123456789012345678901234567890123456789"]);
        line("uppercaseString", [literal uppercaseString]);
        line("lowercaseString", [@"SIMPLE" lowercaseString]);
        line("stringByReplacing", [literal stringByReplacingOccurrencesOfString:@"e"
                                                                     withString:@"E"]);
        line("stringByTrimming",
             [@" simple " stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]]);
        line("capitalized", [literal capitalizedString]);
        line("copy-substring", [[@"a simple text" substringWithRange:NSMakeRange(2, 11)] copy]);
        line("initWithFormat", [[NSString alloc] initWithFormat:@"%@", literal]);
        line("stringByAppendingFormat", [@"simple" stringByAppendingFormat:@" %@", @"text"]);
        line("pathExtension", [@"file.txt" pathExtension]);
        line("lastPathComponent", [@"/a/b/simple text" lastPathComponent]);
        line("deletingPathExtension", [@"simple.txt" stringByDeletingPathExtension]);
        line("description", [literal description]);
    }
    if (simple != Nil) {
        id const made = [[simple alloc] init];
        probe_note("alloc", "init class=%s len=%lu", class_of(made),
                   (unsigned long)[(NSString *)made length]);
        NSMutableString *const nobody = (NSMutableString *)made;
        (void)nobody;
    }
    return 0;
}
