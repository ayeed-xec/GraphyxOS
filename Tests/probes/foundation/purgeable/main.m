// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R201: what NSPurgeableData and NSDiscardableContent are: classes, protocol,
// access counts, discarding, what the data methods do before and after a discard,
// and the proxy that NSDiscardableContent supplies.

#import <Foundation/Foundation.h>
#include <malloc/malloc.h>
#include <objc/runtime.h>

#include "../../probe.h"

static const char *class_of(id object)
{
    return object != nil ? class_getName(object_getClass(object)) : "(nil)";
}

static NSString *bytes_text(NSData *data)
{
    if (data == nil)
        return @"nil";
    const unsigned char *const bytes = [data bytes];
    NSUInteger const length = [data length];
    NSMutableString *text = [NSMutableString stringWithFormat:@"%lu:", (unsigned long)length];

    for (NSUInteger i = 0; i < length && i < 24; i++)
        [text appendFormat:@"%02x", bytes != NULL ? bytes[i] : 0];
    return text;
}

static void protocol_methods(Protocol *protocol, BOOL instance)
{
    unsigned int count = 0;
    struct objc_method_description *methods =
        protocol_copyMethodDescriptionList(protocol, YES, YES, &count);

    for (unsigned int i = 0; i < count; i++)
        probe_note("method", "protocol=%s instance=%d required=yes name=%s types=%s",
                   protocol_getName(protocol), (int)instance, sel_getName(methods[i].name),
                   methods[i].types != NULL ? methods[i].types : "-");
    free(methods);
    count = 0;
    methods = protocol_copyMethodDescriptionList(protocol, NO, YES, &count);
    for (unsigned int i = 0; i < count; i++)
        probe_note("method", "protocol=%s instance=%d required=no name=%s",
                   protocol_getName(protocol), (int)instance, sel_getName(methods[i].name));
    free(methods);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    Class const purgeable = NSClassFromString(@"NSPurgeableData");
    Protocol *const content = @protocol(NSDiscardableContent);

    probe_note("class", "found=%d super=%s size=%zu", (int)(purgeable != Nil),
               purgeable != Nil ? class_getName(class_getSuperclass(purgeable)) : "-",
               purgeable != Nil ? class_getInstanceSize(purgeable) : (size_t)0);
    probe_note("protocol", "name=%s conforms=%d", protocol_getName(content),
               (int)(purgeable != Nil && [purgeable conformsToProtocol:content]));
    protocol_methods(content, YES);
    {
        unsigned int count = 0;
        Protocol *__unsafe_unretained *const list =
            purgeable != Nil ? class_copyProtocolList(purgeable, &count) : NULL;
        for (unsigned int i = 0; i < count; i++)
            probe_note("protocol", "conformed=%s", protocol_getName(list[i]));
        free(list);
    }

    /* Creation and class. */
    @autoreleasepool {
        id const made = [purgeable dataWithLength:5];
        probe_note("create", "class-dataWithLength class=%s length=%lu", class_of(made),
                   (unsigned long)[made length]);
    }
    {
        NSPurgeableData *const a = [[NSPurgeableData alloc] initWithLength:4];
        NSPurgeableData *const b = [[NSPurgeableData alloc] initWithCapacity:4];
        NSPurgeableData *const c = [[NSPurgeableData alloc] init];
        NSPurgeableData *const d = [[NSPurgeableData alloc] initWithBytes:"abc" length:3];
        probe_note("create", "initWithLength class=%s length=%lu kind-mutable=%d", class_of(a),
                   (unsigned long)[a length], (int)[a isKindOfClass:[NSMutableData class]]);
        probe_note("create", "initWithCapacity class=%s length=%lu", class_of(b),
                   (unsigned long)[b length]);
        probe_note("create", "init class=%s length=%lu", class_of(c), (unsigned long)[c length]);
        probe_note("create", "initWithBytes class=%s length=%lu contents=%s", class_of(d),
                   (unsigned long)[d length], [bytes_text(d) UTF8String]);
    }

    /* Selectors. */
    {
        NSPurgeableData *const data = [[NSPurgeableData alloc] initWithLength:4];
        NSArray *const selectors = @[
            @"beginContentAccess", @"endContentAccess", @"discardContentIfPossible",
            @"isContentDiscarded", @"length", @"bytes", @"mutableBytes",
            @"setLength:", @"appendBytes:length:", @"appendData:", @"setData:",
            @"resetBytesInRange:", @"replaceBytesInRange:withBytes:", @"copy", @"mutableCopy",
            @"autoContentAccessingProxy", @"subdataWithRange:"
        ];
        for (NSString *name in selectors)
            probe_note("responds", "selector=%s=%d", [name UTF8String],
                       (int)[data respondsToSelector:NSSelectorFromString(name)]);
    }

    /* Access counts. */
    @autoreleasepool {
        NSPurgeableData *const data = [[NSPurgeableData alloc] initWithLength:4];
        NSMutableString *const log = [NSMutableString string];
        [log appendFormat:@"new(discarded=%d,len=%lu) ", (int)[data isContentDiscarded],
                          (unsigned long)[data length]];
        [log appendFormat:@"begin1=%d ", (int)[data beginContentAccess]];
        [log appendFormat:@"begin2=%d ", (int)[data beginContentAccess]];
        [data discardContentIfPossible];
        [log appendFormat:@"still(discarded=%d,len=%lu) ", (int)[data isContentDiscarded],
                          (unsigned long)[data length]];
        [data endContentAccess];
        [log appendFormat:@"after-end1(discarded=%d,len=%lu) ", (int)[data isContentDiscarded],
                          (unsigned long)[data length]];
        [data endContentAccess];
        [log appendFormat:@"after-end2(discarded=%d,len=%lu) ", (int)[data isContentDiscarded],
                          (unsigned long)[data length]];
        [data discardContentIfPossible];
        [log appendFormat:@"after-discard(discarded=%d,len=%lu) ", (int)[data isContentDiscarded],
                          (unsigned long)[data length]];
        [data discardContentIfPossible];
        probe_note("counts", "discard-again(discarded=%d,len=%lu) ", (int)[data isContentDiscarded],
                   (unsigned long)[data length]);
        [log appendFormat:@"begin-after-discard=%d ", (int)[data beginContentAccess]];
        [log appendFormat:@"is-after=%d ", (int)[data isContentDiscarded]];
        [data discardContentIfPossible];
        [log appendFormat:@"discard-after-begin(discarded=%d,len=%lu) ",
                          (int)[data isContentDiscarded], (unsigned long)[data length]];
        [data endContentAccess];
        [log appendFormat:@"end(discarded=%d,len=%lu)", (int)[data isContentDiscarded],
                          (unsigned long)[data length]];
        probe_note("counts", "sequence=%s", [log UTF8String]);
    }
    @autoreleasepool {
        NSPurgeableData *const data = [[NSPurgeableData alloc] initWithLength:4];
        [data beginContentAccess];
        [data discardContentIfPossible];
        probe_note("counts", "held-then-end(before-end discarded=%d,len=%lu)",
                   (int)[data isContentDiscarded], (unsigned long)[data length]);
        [data endContentAccess];
        probe_note("counts", "after-last-end(discarded=%d,len=%lu)", (int)[data isContentDiscarded],
                   (unsigned long)[data length]);
    }
    @autoreleasepool {
        NSPurgeableData *const data = [[NSPurgeableData alloc] initWithLength:4];
        probe_note("counts", "fresh-then-discard(begin=%d)", (int)[data beginContentAccess]);
        [data discardContentIfPossible];
        probe_note("counts", "held(discarded=%d,len=%lu)", (int)[data isContentDiscarded],
                   (unsigned long)[data length]);
        [data endContentAccess];
        probe_note("counts", "released(discarded=%d,len=%lu)", (int)[data isContentDiscarded],
                   (unsigned long)[data length]);
    }
    @autoreleasepool {
        NSPurgeableData *const data = [[NSPurgeableData alloc] initWithLength:4];
        [data discardContentIfPossible];
        probe_note("discard", "fresh(discarded=%d len=%lu bytes-null=%d)",
                   (int)[data isContentDiscarded], (unsigned long)[data length],
                   (int)([data bytes] == NULL));
        NSData *const copy = [data copy];
        NSMutableData *const mutable = [data mutableCopy];
        probe_note("discard", "copy class=%s len=%lu mutableCopy class=%s len=%lu", class_of(copy),
                   (unsigned long)[copy length], class_of(mutable),
                   (unsigned long)[mutable length]);
        probe_note("discard", "begin-after-discard=%d discarded=%d", (int)[data beginContentAccess],
                   (int)[data isContentDiscarded]);
        probe_note("discard", "bytes-after-discard=%s", [[bytes_text(data) copy] UTF8String]);
        const char *const appended = "xyz";
        [(NSMutableData *)data appendBytes:appended length:3];
        probe_note("discard", "append-after-discard len=%lu contents=%s",
                   (unsigned long)[data length], [[bytes_text(data) copy] UTF8String]);
        [data endContentAccess];
        probe_note("discard", "after-append-and-end discarded=%d len=%lu",
                   (int)[data isContentDiscarded], (unsigned long)[data length]);
    }
    @autoreleasepool {
        NSPurgeableData *const data = [[NSPurgeableData alloc] initWithLength:4];
        [data beginContentAccess];
        unsigned char *const bytes = [data mutableBytes];
        bytes[0] = 'A';
        [data setLength:8];
        bytes[4] = 'B';
        probe_note("mutate", "len=%lu contents=%s discarded=%d", (unsigned long)[data length],
                   [[bytes_text(data) copy] UTF8String], (int)[data isContentDiscarded]);
        [data endContentAccess];
        probe_note("mutate", "after-end len=%lu discarded=%d contents=%s",
                   (unsigned long)[data length], (int)[data isContentDiscarded],
                   [[bytes_text(data) copy] UTF8String]);
    }
    @autoreleasepool {
        NSPurgeableData *const data = [[NSPurgeableData alloc] initWithLength:3];
        [(NSMutableData *)data replaceBytesInRange:NSMakeRange(1, 1) withBytes:"ZZ"];
        probe_note("mutate", "without-begin replace=%s", [[bytes_text(data) copy] UTF8String]);
        probe_note("mutate", "discarded=%d", (int)[data isContentDiscarded]);
    }
    @autoreleasepool {
        NSPurgeableData *const data = [[NSPurgeableData alloc] initWithLength:2];
        probe_note("proxy", "class=%s", class_of(data));
        id proxy = [data autoContentAccessingProxy];
        probe_note("proxy", "class=%s isProxy=%d isKind=%d", class_of(proxy), (int)[proxy isProxy],
                   (int)[proxy isKindOfClass:[NSData class]]);
        probe_note("proxy", "length=%lu", (unsigned long)[proxy length]);
        [data discardContentIfPossible];
        probe_note("proxy", "after-discard data-len=%lu", (unsigned long)[data length]);
        [proxy beginContentAccess];
        probe_note("proxy", "proxy-begin data-len=%lu discarded=%d", (unsigned long)[data length],
                   (int)[data isContentDiscarded]);
        [proxy endContentAccess];
        probe_note("proxy", "proxy-end data-len=%lu", (unsigned long)[data length]);
    }
    @autoreleasepool {
        NSMutableData *const plain = [NSMutableData dataWithLength:2];
        id proxy = [plain autoContentAccessingProxy];
        probe_note("proxy", "plain class=%s is-self=%d", class_of(proxy), (int)(proxy == plain));
    }
    @autoreleasepool {
        NSUInteger const sizes[] = {4096, 16384, 65536, 1048576, 16 * 1048576};
        for (unsigned int i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
            NSPurgeableData *const data = [[NSPurgeableData alloc] initWithLength:sizes[i]];
            memset([data mutableBytes], 0x5a, sizes[i]);
            [data discardContentIfPossible];
            BOOL const discarded = [data isContentDiscarded];
            NSUInteger const length = [data length];
            [data beginContentAccess];
            const unsigned char *const bytes = [data bytes];
            int const zeroed = bytes != NULL && bytes[0] == 0 && bytes[sizes[i] - 1] == 0;
            [data endContentAccess];
            probe_note("big", "size=%lu after-discard discarded=%d len=%lu zeroed=%d",
                       (unsigned long)sizes[i], (int)discarded, (unsigned long)length, zeroed);
        }
    }
    @autoreleasepool {
        NSPurgeableData *const data = [[NSPurgeableData alloc] initWithLength:1048576];
        memset([data mutableBytes], 0x5a, 1048576);
        [data beginContentAccess];
        [data discardContentIfPossible];
        probe_note("big", "held-then-relief before discarded=%d len=%lu",
                   (int)[data isContentDiscarded], (unsigned long)[data length]);
        [data endContentAccess];
        malloc_zone_pressure_relief(NULL, 0);
        probe_note("big", "after-relief discarded=%d len=%lu", (int)[data isContentDiscarded],
                   (unsigned long)[data length]);
        [data beginContentAccess];
        const unsigned char *const bytes = [data bytes];
        probe_note("big", "after-relief bytes-null=%d first=%d last=%d", (int)(bytes == NULL),
                   bytes != NULL ? bytes[0] : -1, bytes != NULL ? bytes[1048575] : -1);
        [data endContentAccess];
    }
    @autoreleasepool {
        NSPurgeableData *const data = [[NSPurgeableData alloc] initWithLength:1048576];
        memset([data mutableBytes], 0x5a, 1048576);
        [data discardContentIfPossible];
        malloc_zone_pressure_relief(NULL, 0);
        probe_note("big", "idle-then-discard-then-relief discarded=%d len=%lu",
                   (int)[data isContentDiscarded], (unsigned long)[data length]);
    }
    return 0;
}
