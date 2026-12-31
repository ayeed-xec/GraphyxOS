// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#include <malloc/malloc.h>
#include <math.h>
#import <objc/runtime.h>
#include <stdint.h>
#include <sys/wait.h>

#include "../../probe.h"

// What F1b had to assume about collections, data, index sets, index paths and CFError (ADR-329,
// ADR-490 to ADR-501). Fixed values only: no clock, no user locale, no home path. A call that may
// crash runs in a child, whose line says how it ended. It reads and writes no file.

// Nothing where the headers ask for something, which a literal nil may not be.
static id nothing;

static const char *text_of(NSString *string)
{
    const char *const text = [string UTF8String];

    return text != NULL ? text : "(null)";
}

// without_addresses writes ADDRESS for each 0x..., which differs from run to run.
static NSString *without_addresses(NSString *text)
{
    NSMutableString *const out = [NSMutableString string];
    NSUInteger const length = [text length];
    NSCharacterSet *const digits =
        [NSCharacterSet characterSetWithCharactersInString:@"0123456789abcdefABCDEF"];
    NSUInteger at = 0;

    while (at < length) {
        NSUInteger end = at + 2;

        if (end <= length && [[text substringWithRange:NSMakeRange(at, 2)] isEqualToString:@"0x"]) {
            while (end < length && [digits characterIsMember:[text characterAtIndex:end]])
                end++;
            if (end - at >= 10) {
                [out appendString:@"ADDRESS"];
                at = end;
                continue;
            }
        }
        [out appendString:[text substringWithRange:NSMakeRange(at, 1)]];
        at++;
    }
    return out;
}

// attempt prints what a block gives, or the exception that it raises.
static void attempt(const char *check, const char *name, NSString * (^body)(void))
{
    @autoreleasepool {
        @try {
            probe_note(check, "case=%s value=%s", name, text_of(body()));
        }
        @catch (NSException *exception) {
            probe_note(check, "case=%s raised=%s reason=%s", name, text_of([exception name]),
                       text_of(without_addresses([exception reason])));
        }
    }
}

// child does the same in a process of its own, for a call that may crash.
static void child(const char *check, const char *name, NSString * (^body)(void))
{
    int status = 0;
    pid_t process;

    fflush(stdout);
    process = fork();
    must(process >= 0, "fork");
    if (process == 0) {
        alarm(10);
        attempt(check, name, body);
        fflush(stdout);
        _exit(0);
    }
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (WIFSIGNALED(status))
        probe_note(check, "case=%s signal=%d", name, WTERMSIG(status));
}

#define ATTEMPT(Check, Name, ...)                                                                  \
    child(Check, Name, ^NSString * {                                                               \
      __VA_ARGS__;                                                                                 \
      return @"no exception";                                                                      \
    })

static NSString *yes_or_no(BOOL answer)
{
    return answer ? @"yes" : @"no";
}

static NSArray *numbers(NSUInteger count)
{
    NSMutableArray *const list = [NSMutableArray array];

    for (NSUInteger i = 0; i < count; i++)
        [list addObject:@(i)];
    return [list copy];
}

// ---- Classes ----------------------------------------------------------------------------------

// The class of an object, those above it, the library of the first, and what malloc() gave for it.
static void kind(const char *name, id object)
{
    NSMutableString *const chain = [NSMutableString string];
    const char *const library = class_getImageName(object_getClass(object));
    const char *const slash = library != NULL ? strrchr(library, '/') : NULL;

    for (Class cls = object_getClass(object); cls != Nil; cls = class_getSuperclass(cls))
        [chain appendFormat:@"%s%s", [chain length] > 0 ? "<" : "", class_getName(cls)];
    probe_note("class", "case=%s chain=%s library=%s malloc=%zu", name, text_of(chain),
               slash != NULL ? slash + 1 : "(none)", malloc_size((__bridge const void *)object));
}

static void probe_classes(void)
{
    NSUInteger const counts[] = {0, 1, 2, 8, 9, 100};
    NSDate *const date = [NSDate dateWithTimeIntervalSinceReferenceDate:0];
    NSUInteger const path[] = {1, 2, 3, 4, 5, 6, 7, 8};

    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); i++) {
        NSUInteger const n = counts[i];
        NSArray *const list = numbers(n);
        char name[64];

#define KIND(What, Object)                                                                         \
    snprintf(name, sizeof(name), "%s-%lu", What, (unsigned long)n);                                \
    kind(name, Object)
        KIND("array", [NSArray arrayWithArray:list]);
        KIND("array-of-mutable", [[list mutableCopy] copy]);
        KIND("mutable-array", [list mutableCopy]);
        KIND("dictionary", [NSDictionary dictionaryWithObjects:list forKeys:list]);
        KIND("dictionary-of-mutable", [[NSMutableDictionary dictionaryWithObjects:list
                                                                          forKeys:list] copy]);
        KIND("mutable-dictionary", [NSMutableDictionary dictionaryWithObjects:list forKeys:list]);
        KIND("set", [NSSet setWithArray:list]);
        KIND("set-of-mutable", [[NSMutableSet setWithArray:list] copy]);
        KIND("mutable-set", [NSMutableSet setWithArray:list]);
        KIND("ordered-set", [NSOrderedSet orderedSetWithArray:list]);
        KIND("ordered-set-of-mutable", [[NSMutableOrderedSet orderedSetWithArray:list] copy]);
        KIND("mutable-ordered-set", [NSMutableOrderedSet orderedSetWithArray:list]);
        KIND("array-of-ordered-set", [[NSOrderedSet orderedSetWithArray:list] array]);
        KIND("set-of-ordered-set", [[NSOrderedSet orderedSetWithArray:list] set]);
        KIND("reversed-ordered-set", [[NSOrderedSet orderedSetWithArray:list] reversedOrderedSet]);
        KIND("array-enumerator", [list objectEnumerator]);
        KIND("array-reverse-enumerator", [list reverseObjectEnumerator]);
        KIND("dictionary-keys", [[NSDictionary dictionaryWithObjects:list
                                                             forKeys:list] keyEnumerator]);
        KIND("dictionary-objects", [[NSDictionary dictionaryWithObjects:list
                                                                forKeys:list] objectEnumerator]);
        KIND("set-enumerator", [[NSSet setWithArray:list] objectEnumerator]);
        KIND("counted-set", [NSCountedSet setWithArray:list]);
        KIND("counted-set-copy", [[NSCountedSet setWithArray:list] copy]);
        KIND("index-set", [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(3, n)]);
        KIND("mutable-index-set", [NSMutableIndexSet indexSetWithIndexesInRange:NSMakeRange(3, n)]);
        if (n <= 8)
            KIND("index-path", [NSIndexPath indexPathWithIndexes:path length:n]);
#undef KIND
    }
    kind("cf-array", (__bridge_transfer id)CFArrayCreate(NULL, NULL, 0, &kCFTypeArrayCallBacks));
    kind("cf-mutable-array",
         (__bridge_transfer id)CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks));
    kind("cf-array-copy", (__bridge_transfer id)CFArrayCreateCopy(
                              NULL, (__bridge CFArrayRef)[numbers(3) mutableCopy]));
    kind("cf-dictionary",
         (__bridge_transfer id)CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                                         &kCFTypeDictionaryValueCallBacks));
    kind("cf-set", (__bridge_transfer id)CFSetCreateMutable(NULL, 0, &kCFTypeSetCallBacks));
    kind("cf-data", (__bridge_transfer id)CFDataCreate(NULL, (const UInt8 *)"abc", 3));
    kind("cf-mutable-data", (__bridge_transfer id)CFDataCreateMutable(NULL, 0));
    kind("cf-error", (__bridge_transfer id)CFErrorCreate(NULL, kCFErrorDomainPOSIX, 2, NULL));
    kind("error", [NSError errorWithDomain:@"d" code:1 userInfo:nil]);
    kind("alloc-array", [NSArray alloc]);
    kind("alloc-mutable-array", [NSMutableArray alloc]);
    kind("alloc-dictionary", [NSDictionary alloc]);
    kind("alloc-set", [NSSet alloc]);
    kind("alloc-ordered-set", [NSOrderedSet alloc]);
    kind("alloc-data", [NSData alloc]);
    kind("alloc-mutable-data", [NSMutableData alloc]);
    kind("alloc-index-set", [NSIndexSet alloc]);
    kind("alloc-index-path", [NSIndexPath alloc]);
    kind("literal-array", @[ @"a", @"b" ]);
    kind("literal-array-of-date", @[ date ]);
    kind("literal-dictionary", @{@"a" : @"b", @"c" : @"d"});

    static NSUInteger const lengths[] = {0, 1, 16, 64, 1000, 65535, 65536, 65537, 1 << 20};
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        void *const bytes = calloc(1, lengths[i] + 1);
        char name[64];

        snprintf(name, sizeof(name), "data-%lu", (unsigned long)lengths[i]);
        kind(name, [NSData dataWithBytes:bytes length:lengths[i]]);
        snprintf(name, sizeof(name), "mutable-data-%lu", (unsigned long)lengths[i]);
        kind(name, [NSMutableData dataWithBytes:bytes length:lengths[i]]);
        snprintf(name, sizeof(name), "data-of-mutable-%lu", (unsigned long)lengths[i]);
        kind(name, [[NSMutableData dataWithBytes:bytes length:lengths[i]] copy]);
        snprintf(name, sizeof(name), "data-not-copied-%lu", (unsigned long)lengths[i]);
        kind(name, [NSData dataWithBytesNoCopy:bytes length:lengths[i] freeWhenDone:NO]);
        snprintf(name, sizeof(name), "data-part-%lu", (unsigned long)lengths[i]);
        kind(name, [[NSData dataWithBytes:bytes length:lengths[i]]
                       subdataWithRange:NSMakeRange(lengths[i] / 4, lengths[i] / 2)]);
        free(bytes);
    }

    probe_note("shared", "array=%d dictionary=%d set=%d ordered-set=%d data=%d index-set=%d",
               [NSArray array] == [[NSArray alloc] init],
               [NSDictionary dictionary] == [[NSDictionary alloc] init],
               [NSSet set] == [[NSSet alloc] init],
               [NSOrderedSet orderedSet] == [[NSOrderedSet alloc] init],
               [NSData data] == [[NSData alloc] init],
               [NSIndexSet indexSet] == [[NSIndexSet alloc] init]);
}

// The first words of literals that the compiler makes constant objects of, relative to their own
// address where they point near it, so that no address of this run is printed.
static void words(const char *name, id object, size_t count)
{
    const uintptr_t *const word = (__bridge const void *)object;
    NSMutableString *const text = [NSMutableString string];

    for (size_t i = 1; i < count; i++) {
        intptr_t const off = (intptr_t)(word[i] - (uintptr_t)word);

        if (off > -(1 << 24) && off < 1 << 24)
            [text appendFormat:@" word%zu=self%+ld", i, (long)off];
        else if (word[i] < 1 << 20)
            [text appendFormat:@" word%zu=%lu", i, (unsigned long)word[i]];
        else
            [text appendFormat:@" word%zu=pointer", i];
    }
    probe_note("literal", "case=%s class=%s malloc=%zu%s", name, object_getClassName(object),
               malloc_size(word), text_of(text));
}

static void probe_literals(void)
{
    words("array-0", @[], 4);
    words("array-1", @[ @"one" ], 5);
    words("array-3", @[ @"one", @"two", @3 ], 6);
    words("dictionary-0", @{}, 5);
    words("dictionary-1", @{@"one" : @1}, 6);
    words("dictionary-3", @{@"b" : @1, @"a" : @2, @"c" : @3}, 8);
}

// ---- Rules ------------------------------------------------------------------------------------

static void probe_rules(void)
{
    NSString *const first = [NSMutableString stringWithString:@"equal keys, two objects"];
    NSString *const second = [NSMutableString stringWithString:@"equal keys, two objects"];
    id const keyList[] = {first, second};
    id const valueList[] = {@"first", @"second"};
    // A block cannot use an array of the function around it.
    id const *const keys = keyList;
    id const *const values = valueList;

    attempt("rule", "dictionary-equal-keys", ^{
      return [NSString
          stringWithFormat:@"%@", [[NSDictionary dictionaryWithObjects:values forKeys:keys
                                                                 count:2] objectForKey:first]];
    });
    attempt("rule", "mutable-dictionary-equal-keys", ^{
      return [NSString stringWithFormat:@"%@", [[NSMutableDictionary dictionaryWithObjects:values
                                                                                   forKeys:keys
                                                                                     count:2]
                                                   objectForKey:first]];
    });
    attempt("rule", "dictionaryWithObjectsAndKeys-equal-keys", ^{
      return [NSString
          stringWithFormat:@"%@",
                           [[NSDictionary
                               dictionaryWithObjectsAndKeys:@"first", first, @"second", second, nil]
                               objectForKey:first]];
    });
    attempt("rule", "literal-equal-keys", ^{
      return [NSString stringWithFormat:@"%@", @{first : @"first", second : @"second"}[first]];
    });
    attempt("rule", "set-key-kept", ^{
      NSString *const one = [first copy], *const two = [second copy];
      NSMutableDictionary *const made = [NSMutableDictionary dictionaryWithObject:@1 forKey:one];

      made[two] = @2;
      return yes_or_no([[made allKeys] objectAtIndex:0] == one);
    });
    attempt("rule", "set-object-kept", ^{
      NSString *const one = [first copy], *const two = [second copy];
      NSMutableSet *const made = [NSMutableSet setWithObject:one];

      [made addObject:two];
      return yes_or_no([made anyObject] == one);
    });
    attempt("rule", "ordered-set-replace-with-one-elsewhere", ^{
      NSMutableOrderedSet *const made =
          [NSMutableOrderedSet orderedSetWithObjects:@"a", @"b", @"c", nil];

      [made replaceObjectAtIndex:0 withObject:@"c"];
      return [[made array] componentsJoinedByString:@","];
    });
    attempt("rule", "ordered-set-insert-one-elsewhere", ^{
      NSMutableOrderedSet *const made =
          [NSMutableOrderedSet orderedSetWithObjects:@"a", @"b", @"c", nil];

      [made insertObject:@"c" atIndex:0];
      return [[made array] componentsJoinedByString:@","];
    });
    attempt("rule", "ordered-set-setObject-elsewhere", ^{
      NSMutableOrderedSet *const made =
          [NSMutableOrderedSet orderedSetWithObjects:@"a", @"b", @"c", nil];

      [made setObject:@"a" atIndex:3];
      return [[made array] componentsJoinedByString:@","];
    });
    attempt("rule", "ordered-set-array-follows", ^{
      NSMutableOrderedSet *const made = [NSMutableOrderedSet orderedSetWithObject:@"a"];
      NSArray *const array = [made array];
      NSSet *const set = [made set];

      [made addObject:@"b"];
      return [NSString stringWithFormat:@"array=%lu set=%lu", (unsigned long)[array count],
                                        (unsigned long)[set count]];
    });
    attempt("rule", "ordered-set-reversed-follows", ^{
      NSMutableOrderedSet *const made = [NSMutableOrderedSet orderedSetWithObject:@"a"];
      NSOrderedSet *const reversed = [made reversedOrderedSet];

      [made addObject:@"b"];
      return [NSString stringWithFormat:@"%lu", (unsigned long)[reversed count]];
    });
    attempt("rule", "copy-of-subset", ^{
      NSSet *const small = [NSSet setWithObjects:@1, @2, nil];
      NSSet *const ordered = (id)[NSOrderedSet orderedSetWithObjects:@1, @2, nil];

      return [NSString stringWithFormat:@"%@ %@", yes_or_no([small isEqual:ordered]),
                                        yes_or_no([ordered isEqual:small])];
    });
    attempt("rule", "array-equal-to-ordered-set-array", ^{
      return yes_or_no(
          [@[ @1, @2 ] isEqual:[[NSOrderedSet orderedSetWithObjects:@1, @2, nil] array]]);
    });
    attempt("rule", "sorted-array-hint", ^{
      return
          [NSString stringWithFormat:@"%lu", (unsigned long)[[numbers(5) sortedArrayHint] length]];
    });
    attempt("rule", "set-value-nil", ^{
      NSMutableDictionary *const made = [NSMutableDictionary dictionaryWithObject:@1 forKey:@"a"];

      [made setValue:nil forKey:@"a"];
      return [NSString stringWithFormat:@"%lu", (unsigned long)[made count]];
    });
    attempt("rule", "value-for-key-of-array", ^{
      return [NSString stringWithFormat:@"%@", [@[ @"a", @"bcd" ] valueForKey:@"length"]];
    });
    attempt("rule", "value-for-key-at-sign", ^{
      return [NSString stringWithFormat:@"%@ %@", [@{@"count" : @"mine"} valueForKey:@"@count"],
                                        [@{@"count" : @"mine"} valueForKey:@"count"]];
    });
    attempt("rule", "array-value-for-key-nil", ^{
      return without_addresses([[@[ @{@"a" : @1}, @{} ] valueForKey:@"a"] description]);
    });
    attempt("rule", "set-value-for-key-nil", ^{
      return [[[NSSet setWithObjects:@{@"a" : @1}, @{}, nil] valueForKey:@"a"] description];
    });
}

static void probe_hashes(void)
{
    uint8_t bytes[200];

    for (size_t i = 0; i < sizeof(bytes); i++)
        bytes[i] = (uint8_t)(i * 7 + 1);
    for (NSUInteger n = 0; n <= 4; n++) {
        NSArray *const list = numbers(n);

        probe_note("hash",
                   "count=%lu array=%lu dictionary=%lu set=%lu ordered-set=%lu counted-set=%lu "
                   "index-set=%lu",
                   (unsigned long)n, (unsigned long)[list hash],
                   (unsigned long)[[NSDictionary dictionaryWithObjects:list forKeys:list] hash],
                   (unsigned long)[[NSSet setWithArray:list] hash],
                   (unsigned long)[[NSOrderedSet orderedSetWithArray:list] hash],
                   (unsigned long)[[NSCountedSet setWithArray:list] hash],
                   (unsigned long)[[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(5, n)] hash]);
    }
    for (NSUInteger n = 0; n <= 200; n += n < 4 ? 1 : 28)
        probe_note("data-hash", "length=%lu hash=%lu mutable=%lu", (unsigned long)n,
                   (unsigned long)[[NSData dataWithBytes:bytes length:n] hash],
                   (unsigned long)[[NSMutableData dataWithBytes:bytes length:n] hash]);
}

// ---- Changes while enumerating ------------------------------------------------------------------

static void probe_enumeration(void)
{
    NSMutableArray * (^const list)(void) = ^{
      return [numbers(40) mutableCopy];
    };
    NSMutableDictionary * (^const table)(void) = ^{
      return [NSMutableDictionary dictionaryWithObjects:numbers(40) forKeys:numbers(40)];
    };

    ATTEMPT("mutation", "array-for", {
        NSMutableArray *const all = list();
        for (id each in all)
            [all addObject:each];
    });
    ATTEMPT("mutation", "array-for-replace", {
        NSMutableArray *const all = list();
        for (id each in all)
            [all replaceObjectAtIndex:0 withObject:each];
    });
    ATTEMPT("mutation", "array-block", {
        NSMutableArray *const all = list();
        [all enumerateObjectsUsingBlock:^(id each, NSUInteger index, BOOL *stop) {
          (void)stop;
          if (index == 3)
              [all addObject:each];
        }];
    });
    ATTEMPT("mutation", "array-block-remove-and-stop", {
        NSMutableArray *const all = list();
        [all enumerateObjectsUsingBlock:^(id each, NSUInteger index, BOOL *stop) {
          (void)each;
          (void)index;
          [all removeObjectAtIndex:0];
          *stop = YES;
        }];
    });
    ATTEMPT("mutation", "array-block-reverse-remove", {
        NSMutableArray *const all = list();
        [all enumerateObjectsWithOptions:NSEnumerationReverse
                              usingBlock:^(id each, NSUInteger index, BOOL *stop) {
                                (void)each;
                                (void)stop;
                                [all removeObjectAtIndex:index];
                              }];
    });
    ATTEMPT("mutation", "array-enumerator", {
        NSMutableArray *const all = list();
        NSEnumerator *const next = [all objectEnumerator];
        [next nextObject];
        [all removeLastObject];
        [next nextObject];
    });
    ATTEMPT("mutation", "array-reverse-enumerator-remove", {
        NSMutableArray *const all = list();
        for (id each in [all reverseObjectEnumerator])
            [all removeObject:each];
        return [NSString stringWithFormat:@"%lu left", (unsigned long)[all count]];
    });
    ATTEMPT("mutation", "array-reverse-nextObject-remove", {
        NSMutableArray *const all = list();
        NSEnumerator *const next = [all reverseObjectEnumerator];
        id each;
        while ((each = [next nextObject]) != nil)
            [all removeObject:each];
        return [NSString stringWithFormat:@"%lu left", (unsigned long)[all count]];
    });
    ATTEMPT("mutation", "dictionary-for-set-existing", {
        NSMutableDictionary *const all = table();
        for (id key in all)
            all[key] = @"new";
    });
    ATTEMPT("mutation", "dictionary-for-set-same", {
        NSMutableDictionary *const all = table();
        for (id key in all)
            all[key] = all[key];
    });
    ATTEMPT("mutation", "dictionary-for-add", {
        NSMutableDictionary *const all = table();
        for (id key in all)
            all[@(1000 + [key intValue])] = key;
    });
    ATTEMPT("mutation", "dictionary-block-set-existing", {
        NSMutableDictionary *const all = table();
        [all enumerateKeysAndObjectsUsingBlock:^(id key, id object, BOOL *stop) {
          (void)object;
          (void)stop;
          all[key] = @"new";
        }];
    });
    ATTEMPT("mutation", "dictionary-enumerator-remove", {
        NSMutableDictionary *const all = table();
        NSEnumerator *const next = [all keyEnumerator];
        [all removeObjectForKey:[next nextObject]];
        [next nextObject];
    });
    ATTEMPT("mutation", "set-for-add-existing", {
        NSMutableSet *const all = [NSMutableSet setWithArray:numbers(40)];
        for (id each in all)
            [all addObject:each];
    });
    ATTEMPT("mutation", "ordered-set-for", {
        NSMutableOrderedSet *const all = [NSMutableOrderedSet orderedSetWithArray:numbers(40)];
        for (id each in all)
            [all removeObject:each];
    });
}

// ---- Text ---------------------------------------------------------------------------------------

static void description(const char *name, id object)
{
    probe_note("description", "case=%s value=%s", name,
               text_of(without_addresses([object description])));
}

static void probe_text(void)
{
    NSMutableDictionary *const mixed = [NSMutableDictionary dictionary];
    uint8_t bytes[64];

    for (int c = 0; c < 256; c++) {
        unichar const character = (unichar)c;
        char name[32];

        snprintf(name, sizeof(name), "character-%02x", c);
        description(name, @[ [NSString stringWithCharacters:&character length:1] ]);
    }
    for (int c = '!'; c <= '~'; c++) {
        char name[32];

        snprintf(name, sizeof(name), "inside-%02x", c);
        description(name, @[ [NSString stringWithFormat:@"a%cb", c] ]);
    }
    description("empty-string", @[ @"" ]);
    description("digit-first", @[ @"1a", @"12" ]);
    description("unicode", @[ @"\u00e9", @"\u20ac", @"\U0001F600" ]);
    description("empty-array", @[]);
    description("empty-dictionary", @{});
    description("empty-set", [NSSet set]);
    description("empty-ordered-set", [NSOrderedSet orderedSet]);
    description("nested", @[
        @[ @1, @[] ],
        @{@"k" : @[ @2 ]}, [NSSet setWithObject:@3], [NSOrderedSet orderedSetWithObject:@4],
        [NSSet set]
    ]);
    description(
        "in-dictionary", @{
            @"array" : @[ @1 ],
            @"set" : [NSSet setWithObject:@"x"],
            @"dictionary" : @{@"a b" : @"c d"}
        });
    description("in-set", [NSSet setWithObject:@[ @1 ]]);
    description("set-in-set", [NSSet setWithObject:[NSSet setWithObject:@1]]);
    description("null", @[ [NSNull null] ]);
    description("sorted-keys", @{@"b" : @1, @"a" : @2, @"C" : @3, @"10" : @4, @"9" : @5});
    [mixed setObject:@1 forKey:@"text"];
    [mixed setObject:@2 forKey:@7];
    description("mixed-keys", mixed);
    description("counted-set", [NSCountedSet setWithObjects:@"a", @"a", nil]);
    probe_note("description", "case=indent-1 value=%s",
               text_of([@[ @1,
                           @{@"a" : @2} ] descriptionWithLocale:nil
                                                         indent:1]));
    probe_note("description", "case=dictionary-indent-2 value=%s",
               text_of(
                   [@{@"a" : @[ @2 ]} descriptionWithLocale:nil indent:2]));

    for (size_t i = 0; i < sizeof(bytes); i++)
        bytes[i] = (uint8_t)i;
    for (NSUInteger n = 0; n <= sizeof(bytes); n++) {
        char name[32];

        snprintf(name, sizeof(name), "data-%lu", (unsigned long)n);
        description(name, [NSData dataWithBytes:bytes length:n]);
    }
    probe_note("description", "case=data-debug value=%s",
               text_of(without_addresses([[NSData dataWithBytes:bytes
                                                         length:40] debugDescription])));
    description("index-set-empty", [NSIndexSet indexSet]);
    description("index-set-1", [NSIndexSet indexSetWithIndex:4]);
    {
        NSMutableIndexSet *const set =
            [NSMutableIndexSet indexSetWithIndexesInRange:NSMakeRange(1, 3)];

        [set addIndex:9];
        [set addIndexesInRange:NSMakeRange(20, 2)];
        description("index-set-3", set);
    }
    description("index-path-0", [[NSIndexPath alloc] init]);
    description("index-path-1", [NSIndexPath indexPathWithIndex:7]);
}

// ---- Mistakes -----------------------------------------------------------------------------------

@interface BareArray : NSArray
@end
@implementation BareArray
@end
@interface BareMutableArray : NSMutableArray
@end
@implementation BareMutableArray
@end
@interface BareDictionary : NSDictionary
@end
@implementation BareDictionary
@end
@interface BareSet : NSSet
@end
@implementation BareSet
@end
@interface BareOrderedSet : NSOrderedSet
@end
@implementation BareOrderedSet
@end
@interface BareData : NSData
@end
@implementation BareData
@end

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wnonnull"

static void probe_mistakes(void)
{
    id const hole_list[] = { @1, nil, @3 };
    id const three_list[] = { @1, @2, @3 };
    id const *const holes = hole_list;
    id const *const three = three_list;
    NSArray *const pair = @[ @"a", @"b" ];
    NSUInteger const large = NSIntegerMax;

    ATTEMPT("mistake", "array-nil-in-list", [NSArray arrayWithObjects:holes count:3]);
    ATTEMPT("mistake", "mutable-array-nil-in-list",
            [NSMutableArray arrayWithObjects:holes count:3]);
    ATTEMPT("mistake", "array-with-object-nil", [NSArray arrayWithObject:nothing]);
    ATTEMPT("mistake", "array-objects-null", [NSArray arrayWithObjects:NULL count:2]);
    ATTEMPT("mistake", "array-count-large", [NSArray arrayWithObjects:three count:large]);
    ATTEMPT("mistake", "array-literal-nil", (void)@[ @1, nothing ]);
    ATTEMPT("mistake", "array-objectAtIndex", [pair objectAtIndex:2]);
    ATTEMPT("mistake", "array-subscript", (void)pair[2]);
    ATTEMPT("mistake", "array-one-subscript", (void)@[ @1 ][1]);
    ATTEMPT("mistake", "array-objectsAtIndexes",
            [pair objectsAtIndexes:[NSIndexSet indexSetWithIndex:5]]);
    ATTEMPT("mistake", "array-objectsAtIndexes-nil", [pair objectsAtIndexes:nothing]);
    ATTEMPT("mistake", "array-subarray", [pair subarrayWithRange:NSMakeRange(1, 2)]);
    ATTEMPT("mistake", "array-subarray-overflow",
            [pair subarrayWithRange:NSMakeRange(1, NSUIntegerMax)]);
    ATTEMPT("mistake", "array-indexOfObject-range",
            [pair indexOfObject:@"a" inRange:NSMakeRange(0, 3)]);
    ATTEMPT("mistake", "array-adding-nil", [pair arrayByAddingObject:nothing]);
    ATTEMPT("mistake", "array-block-nil", [pair enumerateObjectsUsingBlock:(id)nothing]);
    ATTEMPT("mistake", "array-passing-nil", [pair indexOfObjectPassingTest:(id)nothing]);
    ATTEMPT("mistake", "array-comparator-nil", [pair sortedArrayUsingComparator:(id)nothing]);
    ATTEMPT("mistake", "array-selector-null", [pair sortedArrayUsingSelector:(SEL)0]);
    ATTEMPT("mistake", "array-perform-null", [pair makeObjectsPerformSelector:(SEL)0]);
    ATTEMPT("mistake", "array-search-options",
            [pair indexOfObject:@"a"
                  inSortedRange:NSMakeRange(0, 2)
                        options:NSBinarySearchingFirstEqual | NSBinarySearchingLastEqual
                usingComparator:^(id a, id b) {
                  return [a compare:b];
                }]);
    ATTEMPT("mistake", "array-search-object-nil",
            [pair indexOfObject:nothing
                  inSortedRange:NSMakeRange(0, 2)
                        options:0
                usingComparator:^(id a, id b) {
                  return [a compare:b];
                }]);
    ATTEMPT("mistake", "array-join-nil", { return [pair componentsJoinedByString:nothing]; });
    ATTEMPT("mistake", "array-index-of-nil", {
        return [NSString stringWithFormat:@"%lu", (unsigned long)[pair indexOfObject:nothing]];
    });

    ATTEMPT("mistake", "mutable-add-nil", [[pair mutableCopy] addObject:nothing]);
    ATTEMPT("mistake", "mutable-insert-far", [[pair mutableCopy] insertObject:@1 atIndex:4]);
    ATTEMPT("mistake", "mutable-remove-far", [[pair mutableCopy] removeObjectAtIndex:2]);
    ATTEMPT("mistake", "mutable-remove-empty", [[NSMutableArray array] removeLastObject]);
    ATTEMPT("mistake", "mutable-replace-nil",
            [[pair mutableCopy] replaceObjectAtIndex:0 withObject:nothing]);
    ATTEMPT("mistake", "mutable-subscript-far", [pair mutableCopy][4] = @1);
    ATTEMPT("mistake", "mutable-subscript-nil", [pair mutableCopy][0] = nothing);
    ATTEMPT("mistake", "mutable-exchange",
            [[pair mutableCopy] exchangeObjectAtIndex:0 withObjectAtIndex:2]);
    ATTEMPT("mistake", "mutable-remove-range",
            [[pair mutableCopy] removeObjectsInRange:NSMakeRange(1, 5)]);
    ATTEMPT("mistake", "mutable-insert-indexes-count",
            [[pair mutableCopy] insertObjects:pair atIndexes:[NSIndexSet indexSetWithIndex:0]]);
    ATTEMPT("mistake", "mutable-insert-indexes-far",
            [[pair mutableCopy] insertObjects:@[ @1 ] atIndexes:[NSIndexSet indexSetWithIndex:9]]);
    ATTEMPT("mistake", "mutable-replace-indexes-count",
            [[pair mutableCopy] replaceObjectsAtIndexes:[NSIndexSet indexSetWithIndex:0]
                                            withObjects:pair]);
    ATTEMPT("mistake", "mutable-remove-indexes-far",
            [[pair mutableCopy] removeObjectsAtIndexes:[NSIndexSet indexSetWithIndex:9]]);
    ATTEMPT("mistake", "mutable-capacity-large", [NSMutableArray arrayWithCapacity:NSUIntegerMax]);
    for (int bits = 32; bits <= 63; bits++) {
        char name[48];

        snprintf(name, sizeof(name), "mutable-capacity-2^%d", bits);
        ATTEMPT("mistake", name, [NSMutableArray arrayWithCapacity:(NSUInteger)1 << bits]);
        snprintf(name, sizeof(name), "dictionary-capacity-2^%d", bits);
        ATTEMPT("mistake", name,
                [NSMutableDictionary dictionaryWithCapacity:(NSUInteger)1 << bits]);
        snprintf(name, sizeof(name), "data-capacity-2^%d", bits);
        ATTEMPT("mistake", name, [NSMutableData dataWithCapacity:(NSUInteger)1 << bits]);
    }

    ATTEMPT("mistake", "dictionary-count-differs",
            [NSDictionary dictionaryWithObjects:pair forKeys:@[ @1 ]]);
    ATTEMPT("mistake", "dictionary-nil-object",
            [NSDictionary dictionaryWithObjects:holes forKeys:three count:3]);
    ATTEMPT("mistake", "dictionary-nil-key",
            [NSDictionary dictionaryWithObjects:three forKeys:holes count:3]);
    ATTEMPT("mistake", "dictionary-objectForKey-nil", {
        return [NSString stringWithFormat:@"%@", [@{@1 : @2} objectForKey:nothing]];
    });
    ATTEMPT("mistake", "dictionary-set-nil-object",
            [[NSMutableDictionary dictionary] setObject:nothing forKey:@"k"]);
    ATTEMPT("mistake", "dictionary-set-nil-key",
            [[NSMutableDictionary dictionary] setObject:@1 forKey:nothing]);
    ATTEMPT("mistake", "dictionary-subscript-nil-key",
            (void)([NSMutableDictionary dictionary][nothing] = @1));
    ATTEMPT("mistake", "dictionary-subscript-nil-both",
            (void)([NSMutableDictionary dictionary][nothing] = nil));
    ATTEMPT("mistake", "dictionary-subscript-nil-object",
            (void)([NSMutableDictionary dictionary][@"k"] = nil));
    ATTEMPT("mistake", "dictionary-remove-nil",
            [[NSMutableDictionary dictionary] removeObjectForKey:nothing]);
    ATTEMPT("mistake", "dictionary-key-no-copy",
            [[NSMutableDictionary dictionary] setObject:@1 forKey:(id)[[NSObject alloc] init]]);
    ATTEMPT("mistake", "dictionary-block-nil",
            [@{@1 : @2,
               @3 : @4} enumerateKeysAndObjectsUsingBlock:(id)nothing]);

    ATTEMPT("mistake", "set-nil-in-list", [NSSet setWithObjects:holes count:3]);
    ATTEMPT("mistake", "set-add-nil", [[NSMutableSet set] addObject:nothing]);
    ATTEMPT("mistake", "set-remove-nil", [[NSMutableSet set] removeObject:nothing]);
    ATTEMPT("mistake", "set-block-nil",
            [[NSSet setWithObjects:@1, @2, nil] enumerateObjectsUsingBlock:(id)nothing]);
    ATTEMPT("mistake", "ordered-set-add-nil", [[NSMutableOrderedSet orderedSet] addObject:nothing]);
    ATTEMPT("mistake", "ordered-set-index",
            [[NSOrderedSet orderedSetWithArray:pair] objectAtIndex:2]);
    ATTEMPT("mistake", "ordered-set-insert-far",
            [[NSMutableOrderedSet orderedSetWithArray:pair] insertObject:@1 atIndex:4]);
    ATTEMPT("mistake", "ordered-set-setObject-far",
            [[NSMutableOrderedSet orderedSetWithArray:pair] setObject:@1 atIndex:4]);
    ATTEMPT("mistake", "ordered-set-remove-far",
            [[NSMutableOrderedSet orderedSetWithArray:pair] removeObjectAtIndex:4]);

    ATTEMPT("mistake", "cf-immutable-add",
            [(__bridge_transfer NSMutableArray *)CFArrayCreate(
                NULL, NULL, 0, &kCFTypeArrayCallBacks) addObject:@1]);
    ATTEMPT("mistake", "cf-immutable-dictionary-set",
            [(__bridge_transfer NSMutableDictionary *)CFDictionaryCreate(
                NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                &kCFTypeDictionaryValueCallBacks) setObject:@1
                                                     forKey:@1]);
    ATTEMPT("mistake", "cf-immutable-data-append",
            [(__bridge_transfer NSMutableData *)CFDataCreate(NULL, (const UInt8 *)"a", 1)
                appendBytes:"b"
                     length:1]);
    ATTEMPT("mistake", "cf-append-to-immutable-array",
            CFArrayAppendValue((__bridge CFMutableArrayRef)pair, @"c"));

    ATTEMPT("mistake", "bare-array", [[[BareArray alloc] init] count]);
    ATTEMPT("mistake", "bare-array-object", [[[BareArray alloc] init] objectAtIndex:0]);
    ATTEMPT("mistake", "bare-array-with-objects",
            (void)[[BareArray alloc] initWithObjects:three count:3]);
    ATTEMPT("mistake", "bare-mutable-array", [[[BareMutableArray alloc] init] addObject:@1]);
    ATTEMPT("mistake", "bare-mutable-array-capacity",
            (void)[[BareMutableArray alloc] initWithCapacity:1]);
    ATTEMPT("mistake", "bare-dictionary", [[[BareDictionary alloc] init] objectForKey:@1]);
    ATTEMPT("mistake", "bare-dictionary-with-objects",
            (void)[[BareDictionary alloc] initWithObjects:three forKeys:three count:3]);
    ATTEMPT("mistake", "bare-set", [[[BareSet alloc] init] member:@1]);
    ATTEMPT("mistake", "bare-set-with-objects",
            (void)[[BareSet alloc] initWithObjects:three count:3]);
    ATTEMPT("mistake", "bare-ordered-set", [[[BareOrderedSet alloc] init] count]);
    ATTEMPT("mistake", "bare-data", [[[BareData alloc] init] length]);
    ATTEMPT("mistake", "bare-data-with-bytes", (void)[[BareData alloc] initWithBytes:"a" length:1]);
}

static void probe_data(void)
{
    NSData *const four = [NSData dataWithBytes:"abcd" length:4];
    uint8_t bytes[8] = {0};
    uint8_t *const buffer = bytes;
    struct {
        const char *name;
        NSString *text;
        NSDataBase64DecodingOptions options;
    } const rows[] = {
        {"plain", @"YWJjZA==", 0},
        {"empty", @"", 0},
        {"no-padding", @"YWJjZA", 0},
        {"one-pad", @"YWJjZA=", 0},
        {"three-pads", @"YWJjZA===", 0},
        {"four-pads", @"YWJj====", 0},
        {"newline", @"YWJj\nZA==", 0},
        {"newline-ignored", @"YWJj\nZA==", NSDataBase64DecodingIgnoreUnknownCharacters},
        {"space-end-ignored", @"YWJjZA== \n", NSDataBase64DecodingIgnoreUnknownCharacters},
        {"after-padding", @"YQ==YQ==", 0},
        {"after-padding-ignored", @"YQ==YQ==", NSDataBase64DecodingIgnoreUnknownCharacters},
        {"pad-inside", @"YQ=Q", 0},
        {"pad-inside-ignored", @"YQ=Q", NSDataBase64DecodingIgnoreUnknownCharacters},
        {"pad-apart", @"YQ=\n=", NSDataBase64DecodingIgnoreUnknownCharacters},
        {"bits-left", @"YWJjZH==", 0},
        {"one-character", @"Y", 0},
        {"one-character-ignored", @"Y", NSDataBase64DecodingIgnoreUnknownCharacters},
        {"url-alphabet", @"-_-_", 0},
        {"url-alphabet-ignored", @"-_-_", NSDataBase64DecodingIgnoreUnknownCharacters},
        {"only-pads", @"====", 0},
        {"unicode", @"YWJjZA\u00e9=", NSDataBase64DecodingIgnoreUnknownCharacters},
    };
    NSUInteger const options[] = {
        0,
        NSDataBase64Encoding64CharacterLineLength,
        NSDataBase64Encoding76CharacterLineLength,
        NSDataBase64Encoding64CharacterLineLength | NSDataBase64Encoding76CharacterLineLength,
        NSDataBase64Encoding64CharacterLineLength | NSDataBase64EncodingEndLineWithLineFeed,
        NSDataBase64Encoding64CharacterLineLength | NSDataBase64EncodingEndLineWithCarriageReturn,
        NSDataBase64Encoding64CharacterLineLength | NSDataBase64EncodingEndLineWithLineFeed |
            NSDataBase64EncodingEndLineWithCarriageReturn,
        NSDataBase64EncodingEndLineWithLineFeed,
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        NSData *const made = [[NSData alloc] initWithBase64EncodedString:rows[i].text
                                                                 options:rows[i].options];

        probe_note("base64", "case=%s value=%s", rows[i].name,
                   text_of(made == nil ? nil : [made description]));
    }
    for (size_t i = 0; i < sizeof(options) / sizeof(options[0]); i++) {
        NSUInteger const lengths[] = {0, 47, 48, 49, 57, 58, 96};

        for (size_t j = 0; j < sizeof(lengths) / sizeof(lengths[0]); j++)
            probe_note("base64-lines", "options=%lu length=%lu value=%s", (unsigned long)options[i],
                       (unsigned long)lengths[j],
                       text_of([[NSMutableData dataWithLength:lengths[j]]
                           base64EncodedStringWithOptions:options[i]]));
    }
    ATTEMPT("data", "base64-nil",
            (void)[[NSData alloc] initWithBase64EncodedString:nothing options:0]);
    ATTEMPT("data", "base64-data-nil",
            (void)[[NSData alloc] initWithBase64EncodedData:nothing options:0]);
    ATTEMPT("data", "getBytes-far", [four getBytes:buffer range:NSMakeRange(3, 2)]);
    ATTEMPT("data", "getBytes-overflow",
            [four getBytes:buffer range:NSMakeRange(1, NSUIntegerMax)]);
    ATTEMPT("data", "getBytes-length-long", {
        uint8_t eight[8] = "zzzzzzz";
        [four getBytes:eight length:8];
        return [[NSData dataWithBytes:eight length:8] description];
    });
    ATTEMPT("data", "subdata-far", [four subdataWithRange:NSMakeRange(0, 5)]);
    ATTEMPT("data", "bytes-null", [NSData dataWithBytes:NULL length:4]);
    ATTEMPT("data", "length-large", [NSData dataWithBytes:"a" length:NSIntegerMax]);
    ATTEMPT("data", "mutable-length-large", [NSMutableData dataWithLength:NSIntegerMax]);
    ATTEMPT("data", "mutable-setLength-large", [[NSMutableData data] setLength:NSIntegerMax]);
    ATTEMPT("data", "mutable-increase-large", {
        NSMutableData *const made = [NSMutableData dataWithLength:4];
        [made increaseLengthBy:NSUIntegerMax];
    });
    ATTEMPT("data", "mutable-append-null", [[NSMutableData data] appendBytes:NULL length:3]);
    ATTEMPT("data", "mutable-append-nil", [[NSMutableData data] appendData:nothing]);
    ATTEMPT("data", "mutable-reset-far", {
        NSMutableData *const made = [four mutableCopy];
        [made resetBytesInRange:NSMakeRange(2, 5)];
        return [made description];
    });
    ATTEMPT("data", "mutable-replace-far", {
        NSMutableData *const made = [four mutableCopy];
        [made replaceBytesInRange:NSMakeRange(6, 1) withBytes:"zz" length:2];
        return [made description];
    });
    ATTEMPT("data", "mutable-replace-past-the-end", {
        NSMutableData *const made = [four mutableCopy];
        [made replaceBytesInRange:NSMakeRange(2, 5) withBytes:"zz"];
        return [made description];
    });
    ATTEMPT("data", "search-empty", {
        return NSStringFromRange([four rangeOfData:[NSData data]
                                           options:0
                                             range:NSMakeRange(0, 4)]);
    });
    ATTEMPT("data", "search-nil", {
        return NSStringFromRange([four rangeOfData:nothing options:0 range:NSMakeRange(0, 4)]);
    });
    ATTEMPT("data", "search-far", {
        return NSStringFromRange([four rangeOfData:four options:0 range:NSMakeRange(1, 4)]);
    });
    ATTEMPT("data", "deallocator-of-nothing", {
        __block int calls = 0;
        @autoreleasepool {
            (void)[[NSData alloc] initWithBytesNoCopy:buffer
                                               length:0
                                          deallocator:^(void *bytes, NSUInteger length) {
                                            (void)bytes;
                                            (void)length;
                                            calls++;
                                          }];
        }
        return [NSString stringWithFormat:@"%d calls", calls];
    });
}

// ---- Index sets and index paths
// -------------------------------------------------------------------

static void probe_indexes(void)
{
    ATTEMPT("index-set", "not-found", [NSIndexSet indexSetWithIndex:NSNotFound]);
    ATTEMPT("index-set", "last",
            { return [[NSIndexSet indexSetWithIndex:NSNotFound - 1] description]; });
    ATTEMPT("index-set", "range-far",
            [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(NSNotFound - 1, 2)]);
    ATTEMPT("index-set", "range-overflow",
            [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(5, NSUIntegerMax)]);
    ATTEMPT("index-set", "nil", (void)[[NSIndexSet alloc] initWithIndexSet:nothing]);
    ATTEMPT("index-set", "add-not-found", [[NSMutableIndexSet indexSet] addIndex:NSNotFound]);
    ATTEMPT("index-set", "add-range-far",
            [[NSMutableIndexSet indexSet] addIndexesInRange:NSMakeRange(NSNotFound - 1, 2)]);
    ATTEMPT("index-set", "add-nil", [[NSMutableIndexSet indexSet] addIndexes:nothing]);
    ATTEMPT("index-set", "remove-not-found", [[NSMutableIndexSet indexSet] removeIndex:NSNotFound]);
    ATTEMPT("index-set", "block-nil",
            [[NSIndexSet indexSetWithIndex:1] enumerateIndexesUsingBlock:(id)nothing]);
    ATTEMPT("index-set", "count-in-range-far", {
        return [NSString
            stringWithFormat:@"%lu", (unsigned long)[[NSIndexSet indexSetWithIndex:4]
                                         countOfIndexesInRange:NSMakeRange(2, NSUIntegerMax)]];
    });
    ATTEMPT("index-set", "contains-empty-range", {
        return yes_or_no(
            [[NSIndexSet indexSetWithIndex:4] containsIndexesInRange:NSMakeRange(4, 0)]);
    });
    ATTEMPT("index-set", "contains-nil",
            { return yes_or_no([[NSIndexSet indexSetWithIndex:4] containsIndexes:nothing]); });
    ATTEMPT("index-set", "change-while-enumerating", {
        NSMutableIndexSet *const set =
            [NSMutableIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 10)];
        __block NSUInteger seen = 0;
        [set enumerateIndexesUsingBlock:^(NSUInteger index, BOOL *stop) {
          (void)stop;
          seen++;
          [set removeIndex:index];
        }];
        return [NSString stringWithFormat:@"%lu seen, %lu left", (unsigned long)seen,
                                          (unsigned long)[set count]];
    });
    {
        struct {
            NSUInteger start;
            NSInteger delta;
        } const shifts[] = {{0, 5},  {3, 2},  {5, 1},  {5, -1}, {10, -5}, {12, -4},
                            {2, -4}, {1, -1}, {0, -1}, {30, 5}, {30, -40}};

        for (size_t i = 0; i < sizeof(shifts) / sizeof(shifts[0]); i++) {
            char name[48];

            snprintf(name, sizeof(name), "shift-%lu-by-%ld", (unsigned long)shifts[i].start,
                     (long)shifts[i].delta);
            NSUInteger const start = shifts[i].start;
            NSInteger const delta = shifts[i].delta;
            ATTEMPT("index-set", name, {
                NSMutableIndexSet *const set =
                    [NSMutableIndexSet indexSetWithIndexesInRange:NSMakeRange(2, 6)];
                [set addIndexesInRange:NSMakeRange(10, 4)];
                [set addIndex:20];
                [set shiftIndexesStartingAtIndex:start by:delta];
                return without_addresses([set description]);
            });
        }
    }
    ATTEMPT("index-set", "shift-past-the-end", {
        NSMutableIndexSet *const set = [NSMutableIndexSet indexSetWithIndex:NSNotFound - 1];
        [set shiftIndexesStartingAtIndex:0 by:1];
        return without_addresses([set description]);
    });

    // A pointer that is no address of memory is tagged: malloc_size gives 0 and the top or the
    // bottom bit is set.
    for (NSUInteger length = 0; length <= 6; length++) {
        for (int bits = 0; bits <= 40; bits++) {
            NSUInteger indexes[6];
            NSIndexPath *path;

            for (NSUInteger i = 0; i < 6; i++)
                indexes[i] = ((NSUInteger)1 << bits) - 1;
            path = [NSIndexPath indexPathWithIndexes:indexes length:length];
            probe_note("index-path", "length=%lu bits=%d malloc=%zu hash=%lu",
                       (unsigned long)length, bits, malloc_size((__bridge const void *)path),
                       (unsigned long)[path hash]);
        }
    }
    {
        NSUInteger const lists[][5] = {
            {0},    {1},       {2},      {0, 0},       {0, 1},         {1, 0},
            {1, 4}, {1, 2, 3}, {300, 5}, {1, 2, 3, 4}, {1, 2, 3, 4, 5}};
        NSUInteger const lengths[] = {1, 1, 1, 2, 2, 2, 2, 3, 2, 4, 5};

        for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
            NSIndexPath *const path = [NSIndexPath indexPathWithIndexes:lists[i] length:lengths[i]];

            probe_note("index-path-hash", "path=%s hash=%lu",
                       text_of(without_addresses([path description])), (unsigned long)[path hash]);
        }
    }
    ATTEMPT("index-path", "index-far", {
        return [NSString stringWithFormat:@"%lu", (unsigned long)[[NSIndexPath indexPathWithIndex:3]
                                                      indexAtPosition:1]];
    });
    ATTEMPT("index-path", "removing-last-of-one", {
        return without_addresses(
            [[[NSIndexPath indexPathWithIndex:3] indexPathByRemovingLastIndex] description]);
    });
    ATTEMPT("index-path", "removing-last-of-none", {
        return without_addresses(
            [[[[NSIndexPath alloc] init] indexPathByRemovingLastIndex] description]);
    });
    ATTEMPT("index-path", "indexes-null", [NSIndexPath indexPathWithIndexes:NULL length:2]);
    ATTEMPT("index-path", "not-found", {
        return without_addresses([[NSIndexPath indexPathWithIndex:NSNotFound] description]);
    });
    ATTEMPT("index-path", "largest", {
        return without_addresses([[NSIndexPath indexPathWithIndex:NSUIntegerMax] description]);
    });
    ATTEMPT("index-path", "getIndexes-far", {
        NSUInteger one = 0;
        [[NSIndexPath indexPathWithIndex:3] getIndexes:&one range:NSMakeRange(0, 2)];
    });
    ATTEMPT("index-path", "compare-nil", {
        return [NSString
            stringWithFormat:@"%ld", (long)[[NSIndexPath indexPathWithIndex:3] compare:nothing]];
    });
    ATTEMPT("index-path", "compare-shorter", {
        NSIndexPath *const one = [NSIndexPath indexPathWithIndex:3];
        return
            [NSString stringWithFormat:@"%ld", (long)[one compare:[one indexPathByAddingIndex:0]]];
    });
}

static void probe_counted_sets(void)
{
    ATTEMPT("counted-set", "equal", {
        NSCountedSet *const two = [NSCountedSet setWithObjects:@"a", @"a", nil];
        NSCountedSet *const one = [NSCountedSet setWithObject:@"a"];
        NSSet *const plain = [NSSet setWithObject:@"a"];
        return [NSString
            stringWithFormat:@"counted=%@ set=%@ of-set=%@ isEqualToSet=%@",
                             yes_or_no([two isEqual:one]), yes_or_no([one isEqual:plain]),
                             yes_or_no([plain isEqual:one]), yes_or_no([two isEqualToSet:plain])];
    });
    ATTEMPT("counted-set", "enumerates-once", {
        NSCountedSet *const set = [NSCountedSet setWithObjects:@"a", @"a", @"b", nil];
        NSUInteger seen = 0;
        for (id each in set)
            seen += each != nil;
        return [NSString
            stringWithFormat:@"%lu of %lu", (unsigned long)seen, (unsigned long)[set count]];
    });
    ATTEMPT("counted-set", "union-intersect-minus", {
        NSCountedSet *const a = [NSCountedSet setWithObjects:@"x", @"x", @"y", nil];
        NSCountedSet *const b = [NSCountedSet setWithObjects:@"x", @"x", @"x", @"z", nil];
        NSCountedSet *const u = [a mutableCopy], *const i = [a mutableCopy],
                            *const m = [a mutableCopy];
        [u unionSet:b];
        [i intersectSet:b];
        [m minusSet:b];
        return [NSString
            stringWithFormat:@"union x=%lu y=%lu z=%lu intersect x=%lu y=%lu minus x=%lu y=%lu",
                             (unsigned long)[u countForObject:@"x"],
                             (unsigned long)[u countForObject:@"y"],
                             (unsigned long)[u countForObject:@"z"],
                             (unsigned long)[i countForObject:@"x"],
                             (unsigned long)[i countForObject:@"y"],
                             (unsigned long)[m countForObject:@"x"],
                             (unsigned long)[m countForObject:@"y"]];
    });
    ATTEMPT("counted-set", "add-nil", [[NSCountedSet set] addObject:nothing]);
    ATTEMPT("counted-set", "count-of-nil", {
        return [NSString
            stringWithFormat:@"%lu", (unsigned long)[[NSCountedSet set] countForObject:nothing]];
    });
}

static void probe_errors(void)
{
    const void *const keys[] = {kCFErrorLocalizedDescriptionKey};
    const void *const values[] = {CFSTR("text")};
    NSError *const cf = (__bridge_transfer NSError *)CFErrorCreateWithUserInfoKeysAndValues(
        NULL, CFSTR("domain"), 7, keys, values, 1);
    NSError *const ns = [NSError errorWithDomain:@"domain"
                                            code:7
                                        userInfo:@{NSLocalizedDescriptionKey : @"text"}];

    probe_note("error", "domain=%s code=%ld description=%s user-info-class=%s",
               text_of([cf domain]), (long)[cf code], text_of([cf localizedDescription]),
               object_getClassName([cf userInfo]));
    probe_note("error", "cf-text=%s", text_of(without_addresses([cf description])));
    probe_note("error", "ns-text=%s", text_of(without_addresses([ns description])));
    probe_note("error", "equal=%d reverse=%d cf-equal=%d hash=%d copy-is-self=%d,%d",
               [cf isEqual:ns], [ns isEqual:cf],
               CFEqual((__bridge CFTypeRef)cf, (__bridge CFTypeRef)ns), [cf hash] == [ns hash],
               [cf copy] == cf, [ns copy] == ns);
    probe_note("error", "empty-user-info=%s class=%s",
               text_of([[[NSError errorWithDomain:@"d" code:1 userInfo:nil] userInfo] description]),
               object_getClassName([[NSError errorWithDomain:@"d" code:1 userInfo:nil] userInfo]));
}

// ---- Geometry ---------------------------------------------------------------------------------

static void probe_geometry(void)
{
    CGFloat const values[] = {0,    -0.0, 0.1,  1.0 / 3,  100000, 1234567.5,
                              1e17, 1e20, 1e-7, INFINITY, NAN};
    NSString *const texts[] = {
        @"{1, 2}",      @"{{1, 2}, {3, 4}}", @"1 2 3 4", @"{1.5e2, -2}",
        @"{+1, .5}",    @"{a, 2}",           @"{1}",     @"",
        @"{1,2},{3,4}", @"x=1 y=2",          @"{1 2}",   @"{0x10, 2}",
        @"{inf, nan}",
    };
    NSRect const rects[] = {
        {{0.5, 0.5}, {1.5, 1.5}},
        {{-0.5, -0.5}, {1.25, 1.25}},
        {{0.25, 0.75}, {0.5, 0.5}},
        {{1.5, 1.5}, {0, -1}},
    };
    NSAlignmentOptions const options[] = {
        NSAlignAllEdgesInward,
        NSAlignAllEdgesOutward,
        NSAlignAllEdgesNearest,
        NSAlignAllEdgesNearest | NSAlignRectFlipped,
        NSAlignMinXInward | NSAlignMinYInward | NSAlignWidthNearest | NSAlignHeightNearest,
        NSAlignMaxXOutward | NSAlignMaxYOutward | NSAlignWidthInward | NSAlignHeightOutward,
        NSAlignMinXInward | NSAlignMinYInward,
        NSAlignAllEdgesInward | NSAlignWidthInward,
        0,
    };

    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++)
        probe_note("geometry", "value=%zu text=%s", i,
                   text_of(NSStringFromPoint(NSMakePoint(values[i], 1))));
    probe_note("geometry", "size=%s rect=%s", text_of(NSStringFromSize(NSMakeSize(1.5, 2))),
               text_of(NSStringFromRect(NSMakeRect(1, 2, 3.25, 4))));
    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++)
        probe_note("geometry-text", "text=%s point=%s size=%s rect=%s", text_of(texts[i]),
                   text_of(NSStringFromPoint(NSPointFromString(texts[i]))),
                   text_of(NSStringFromSize(NSSizeFromString(texts[i]))),
                   text_of(NSStringFromRect(NSRectFromString(texts[i]))));
    ATTEMPT("geometry", "from-nil", { return NSStringFromRect(NSRectFromString(nothing)); });
    for (size_t i = 0; i < sizeof(rects) / sizeof(rects[0]); i++) {
        for (size_t j = 0; j < sizeof(options) / sizeof(options[0]); j++) {
            char name[48];
            NSRect const rect = rects[i];
            NSAlignmentOptions const way = options[j];

            snprintf(name, sizeof(name), "rect=%zu options=%zu", i, j);
            ATTEMPT("geometry-align", name,
                    { return NSStringFromRect(NSIntegralRectWithOptions(rect, way)); });
        }
    }
    for (NSUInteger edge = 0; edge < 4; edge++) {
        CGFloat const amounts[] = {-1, 1, 20};

        for (size_t i = 0; i < 3; i++) {
            NSRect slice, rest;

            NSDivideRect(NSMakeRect(1, 2, 10, 8), &slice, &rest, amounts[i], (NSRectEdge)edge);
            probe_note("geometry-divide", "edge=%lu amount=%g slice=%s rest=%s",
                       (unsigned long)edge, amounts[i], text_of(NSStringFromRect(slice)),
                       text_of(NSStringFromRect(rest)));
        }
    }
    probe_note("geometry", "contains-empty=%d empty-contains=%d intersects-empty=%d touching=%s",
               NSContainsRect(NSMakeRect(0, 0, 4, 4), NSMakeRect(1, 1, 0, 0)),
               NSContainsRect(NSZeroRect, NSZeroRect),
               NSIntersectsRect(NSMakeRect(0, 0, 4, 4), NSMakeRect(1, 1, 0, 0)),
               text_of(NSStringFromRect(
                   NSIntersectionRect(NSMakeRect(0, 0, 4, 4), NSMakeRect(4, 0, 4, 4)))));
    for (int flipped = 0; flipped < 2; flipped++)
        probe_note("geometry", "mouse flipped=%d low=%d high=%d left=%d right=%d", flipped,
                   NSMouseInRect(NSMakePoint(1, 0), NSMakeRect(0, 0, 4, 4), (BOOL)flipped),
                   NSMouseInRect(NSMakePoint(1, 4), NSMakeRect(0, 0, 4, 4), (BOOL)flipped),
                   NSMouseInRect(NSMakePoint(0, 1), NSMakeRect(0, 0, 4, 4), (BOOL)flipped),
                   NSMouseInRect(NSMakePoint(4, 1), NSMakeRect(0, 0, 4, 4), (BOOL)flipped));
}

#pragma clang diagnostic pop

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    @autoreleasepool {
        probe_classes();
        probe_literals();
        probe_rules();
        probe_hashes();
        probe_enumeration();
        probe_text();
        probe_mistakes();
        probe_data();
        probe_indexes();
        probe_counted_sets();
        probe_errors();
        probe_geometry();
    }
    return 0;
}
