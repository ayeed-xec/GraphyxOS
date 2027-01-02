/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Every method of NSString on every kind of string there is. What a method has to answer is
 * worked out here from the characters alone, or stands in a table.
 */

#include "foundation.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>

@implementation ProbeString

- (instancetype)initWithCharacters:(const unichar *)characters length:(NSUInteger)length
{
    if ((self = [super init]) == nil)
        return nil;
    _characters = malloc(length * sizeof(*characters) + 1);
    memcpy(_characters, characters, length * sizeof(*characters));
    _length = length;
    return self;
}

- (void)dealloc
{
    free(_characters);
    [super dealloc];
}

- (NSUInteger)length
{
    return _length;
}

- (unichar)characterAtIndex:(NSUInteger)index
{
    if (index >= _length)
        [NSException raise:NSRangeException format:@"index out of bounds"];
    return _characters[index];
}

@end

@implementation ProbeText

- (instancetype)init
{
    return [self initWithText:@""];
}

- (instancetype)initWithText:(NSString *)text
{
    if ((self = [super init]) == nil)
        return nil;
    [self replaceCharactersInRange:NSMakeRange(0, 0) withString:text];
    return self;
}

- (void)dealloc
{
    free(_characters);
    [super dealloc];
}

- (NSUInteger)length
{
    return _length;
}

- (unichar)characterAtIndex:(NSUInteger)index
{
    if (index >= _length)
        [NSException raise:NSRangeException format:@"index out of bounds"];
    return _characters[index];
}

- (void)replaceCharactersInRange:(NSRange)range withString:(NSString *)string
{
    NSUInteger const added = [string length], tail = _length - NSMaxRange(range);
    unichar *const characters = calloc(_length - range.length + added + 1, sizeof(unichar));

    if (_length > 0)
        memcpy(characters, _characters, range.location * sizeof(unichar));
    [string getCharacters:characters + range.location range:NSMakeRange(0, added)];
    if (tail > 0)
        memcpy(characters + range.location + added, _characters + NSMaxRange(range),
               tail * sizeof(unichar));
    free(_characters);
    _characters = characters;
    _length += added - range.length;
}

@end

/* One whose methods fail, as those of a program may: the call after `calls_left` more raises. */
@interface FailingText : ProbeText
@end

static int calls_left = -1;

static void fail_in_time(void)
{
    if (calls_left >= 0 && calls_left-- == 0)
        [NSException raise:@"ProbeFailure" format:@"the string cannot be read"];
}

@implementation FailingText
- (NSUInteger)length
{
    fail_in_time();
    return [super length];
}
- (void)getCharacters:(unichar *)buffer range:(NSRange)range
{
    fail_in_time();
    [super getCharacters:buffer range:range];
}
@end

/* A subclass that implements nothing: it has no place for a text. */
@interface BareString : NSString
@end
@implementation BareString
@end

@interface BareMutableString : NSMutableString
@end
@implementation BareMutableString
@end

#pragma mark The kinds of string

/* clang-format off */
#define LONG_TEXT(prefix) prefix##"The quick brown fox jumps over the lazy dog, and then it does so again: " \
                          prefix##"the quick brown fox jumps over the lazy dog, until the text is long enough."
/* clang-format on */

static const struct text {
    const unichar *characters;
    const char *utf8;
    CFStringRef constant;
} texts[] = {
#define TEXT(string)                                                                               \
    {                                                                                              \
        u##string, string, CFSTR(string)                                                           \
    }
    TEXT(""),
    TEXT("a"),
    TEXT("b"),
    TEXT("hello"),
    TEXT("aaaaaaa"),
    TEXT("aaaaaaaa"),
    TEXT("1,2,3,4,5,6"),
    TEXT("one\ntwo\nthree\n"),
    TEXT("a\r\nb\r\r\nc"),
    TEXT("café"),
    TEXT("héllo wörld 中文"),
    TEXT("😀 x 😀"),
    TEXT("x y z"),
    {LONG_TEXT(u), LONG_TEXT(), CFSTR(LONG_TEXT())},
};
enum { TEXTS = sizeof(texts) / sizeof(texts[0]) };

enum kind { TAGGED, HEAP_8BIT, HEAP_UNICODE, MUTABLE, CONSTANT, SUBCLASS, MUTABLE_SUBCLASS, KINDS };

static NSUInteger length_of(const struct text *text)
{
    NSUInteger length = 0;

    while (text->characters[length] != 0)
        length++;
    return length;
}

/* The text as a string of that kind, which the caller owns, or nil if the kind cannot have it. */
static NSString *make(enum kind kind, const struct text *text)
{
    const unichar *const characters = (const unichar *)text->characters;
    NSUInteger const length = length_of(text);
    BOOL ascii = YES;

    for (NSUInteger i = 0; i < length; i++)
        ascii = ascii && characters[i] < 0x80;
    switch (kind) {
    case TAGGED:
        if (!ascii || length < 1 || length > 7)
            return nil;
        return [[NSString alloc] initWithCharacters:characters length:length];
    case HEAP_8BIT:
        if (!ascii)
            return nil;
        return (NSString *)CFStringCreateWithBytes(NULL, (const UInt8 *)text->utf8, (CFIndex)length,
                                                   kCFStringEncodingASCII, false);
    case HEAP_UNICODE:
        return (NSString *)CFStringCreateWithCharactersNoCopy(NULL, characters, (CFIndex)length,
                                                              kCFAllocatorNull);
    case MUTABLE: {
        CFMutableStringRef string = CFStringCreateMutable(NULL, 0);

        CFStringAppendCharacters(string, characters, (CFIndex)length);
        return (NSString *)string;
    }
    case CONSTANT:
        return (NSString *)text->constant;
    case SUBCLASS:
        return [[ProbeString alloc] initWithCharacters:characters length:length];
    case MUTABLE_SUBCLASS: {
        NSString *source = make(HEAP_UNICODE, text);
        NSString *string = [[ProbeText alloc] initWithText:source];

        [source release];
        return string;
    }
    case KINDS:
        break;
    }
    return nil;
}

static void kinds_are_what_they_say(void)
{
    const struct text *const hello = &texts[3];
    static const char *const names[KINDS] = {
        "NSTaggedPointerString", "__NSCFString", "__NSCFString", "__NSCFString",
        "__NSCFConstantString",  "ProbeString",  "ProbeText",
    };

    for (enum kind kind = 0; kind < KINDS; kind++) {
        NSString *string = make(kind, hello);

        CHECK(strcmp(object_getClassName(string), names[kind]) == 0);
        CHECK(CFGetTypeID((CFStringRef)string) == CFStringGetTypeID());
        [string release];
    }
    for (int i = 0; i < TEXTS; i++)
        CHECK(length_of(&texts[i]) == (NSUInteger)CFStringGetLength(texts[i].constant));
}

#pragma mark What a string holds

static BOOL holds(NSString *string, const unichar *characters, NSUInteger length)
{
    unichar *copy;
    BOOL same;

    if (string == nil || [string length] != length)
        return NO;
    copy = calloc(length + 1, sizeof(unichar));
    [string getCharacters:copy range:NSMakeRange(0, length)];
    same = memcmp(copy, characters, length * sizeof(unichar)) == 0;
    free(copy);
    return same;
}

static NSRange find(const unichar *in, NSUInteger length, const unichar *what, NSUInteger size,
                    BOOL backwards)
{
    NSRange found = {NSNotFound, 0};

    if (size == 0 || size > length)
        return found;
    for (NSUInteger i = 0; i <= length - size; i++) {
        if (memcmp(in + i, what, size * sizeof(unichar)) != 0)
            continue;
        found = NSMakeRange(i, size);
        if (!backwards)
            break;
    }
    return found;
}

static void one_string(enum kind kind, const struct text *text)
{
    const unichar *const characters = (const unichar *)text->characters;
    NSUInteger const length = length_of(text), bytes = strlen(text->utf8);
    NSString *const string = make(kind, text);
    BOOL each = YES, parts = YES;
    char *buffer = malloc(bytes + 4);
    NSUInteger used = 0;
    NSRange rest = {9, 9};

    if (string == nil) {
        free(buffer);
        return;
    }
    CHECK(holds(string, characters, length));
    for (NSUInteger i = 0; i < length; i++)
        each = each && [string characterAtIndex:i] == characters[i];
    CHECK(each);

    CHECK(strcmp([string UTF8String], text -> utf8) == 0);
    CHECK([string lengthOfBytesUsingEncoding:NSUTF8StringEncoding] == bytes);
    CHECK([string maximumLengthOfBytesUsingEncoding:NSUTF8StringEncoding] >= bytes);
    CHECK([string canBeConvertedToEncoding:NSUTF8StringEncoding]);
    CHECK([string canBeConvertedToEncoding:NSASCIIStringEncoding] == (bytes == length));
    CHECK(([string lengthOfBytesUsingEncoding:NSASCIIStringEncoding] == length) ==
          (bytes == length));
    CHECK(([string cStringUsingEncoding:NSASCIIStringEncoding] != NULL) == (bytes == length));
    CHECK([string getCString:buffer maxLength:bytes + 1 encoding:NSUTF8StringEncoding]);
    CHECK(strcmp(buffer, text->utf8) == 0);
    CHECK(![string getCString:buffer maxLength:bytes encoding:NSUTF8StringEncoding]);
    if (length > 0) {
        CHECK([string getBytes:buffer
                     maxLength:bytes
                    usedLength:&used
                      encoding:NSUTF8StringEncoding
                       options:0
                         range:NSMakeRange(0, length)
                remainingRange:&rest]);
        CHECK(used == bytes && memcmp(buffer, text->utf8, bytes) == 0);
        CHECK(rest.location == length && rest.length == 0);
    }

    for (NSUInteger from = 0; from <= length; from += 1 + length / 16) {
        for (NSUInteger size = 0; size <= length - from; size += 1 + length / 16) {
            NSString *part = [string substringWithRange:NSMakeRange(from, size)];

            parts = parts && holds(part, characters + from, size);
            /* No string begins or ends with the empty one. */
            parts = parts && [string hasPrefix:part] ==
                                 (size > 0 && memcmp(characters, characters + from, size * 2) == 0);
        }
        parts = parts && holds([string substringFromIndex:from], characters + from, length - from);
        parts = parts && holds([string substringToIndex:from], characters, from);
        parts = parts && [string hasSuffix:[string substringFromIndex:from]] == (from < length);
    }
    CHECK(parts);

    /* A copy keeps the text of the moment. */
    NSString *copy = [string copy];
    NSMutableString *other = [string mutableCopy];
    CHECK(holds(copy, characters, length) && holds(other, characters, length));
    CHECK([copy hash] == [string hash] && [other hash] == [string hash]);
    CHECK([string isEqual:copy] && [copy isEqual:string] && [other isEqual:string]);
    [other appendString:@"!"];
    CHECK(holds(string, characters, length) && [other length] == length + 1);
    if (kind == MUTABLE || kind == MUTABLE_SUBCLASS) {
        [(NSMutableString *)string setString:@"changed"];
        CHECK(holds(copy, characters, length) && [string isEqualToString:@"changed"]);
    }
    [copy release];
    [other release];
    [string release];
    free(buffer);
}

static void two_strings(const struct text *left, const struct text *right)
{
    const unichar *const first = (const unichar *)left->characters;
    const unichar *const second = (const unichar *)right->characters;
    NSUInteger const size = length_of(left), other = length_of(right);
    NSString *lefts[KINDS], *rights[KINDS];
    BOOL const same = left == right;
    unichar *joined = calloc(size + other + 1, sizeof(unichar));
    NSComparisonResult order = NSOrderedSame;
    BOOL equal = YES, hashes = YES, orders = YES, finds = YES, joins = YES;

    memcpy(joined, first, size * sizeof(unichar));
    memcpy(joined + size, second, other * sizeof(unichar));
    for (NSUInteger i = 0; order == NSOrderedSame && i <= size && i <= other; i++)
        order = first[i] < second[i]   ? NSOrderedAscending
                : first[i] > second[i] ? NSOrderedDescending
                                       : NSOrderedSame;
    for (enum kind kind = 0; kind < KINDS; kind++) {
        lefts[kind] = make(kind, left);
        rights[kind] = make(kind, right);
    }
    for (enum kind a = 0; a < KINDS; a++) {
        for (enum kind b = 0; b < KINDS; b++) {
            NSString *const one = lefts[a], *const two = rights[b];

            if (one == nil || two == nil)
                continue;
            equal = equal && [one isEqualToString:two] == same && [one isEqual:two] == same &&
                    CFEqual((CFStringRef)one, (CFStringRef)two) == same;
            hashes = hashes && (!same || ([one hash] == [two hash] &&
                                          CFHash((CFStringRef)one) == CFHash((CFStringRef)two)));
            orders = orders && [one compare:two options:NSLiteralSearch] == order;
            finds = finds && NSEqualRanges([one rangeOfString:two options:NSLiteralSearch],
                                           find(first, size, second, other, NO));
            finds = finds && NSEqualRanges([one rangeOfString:two
                                                      options:NSLiteralSearch | NSBackwardsSearch],
                                           find(first, size, second, other, YES));
            joins = joins && holds([one stringByAppendingString:two], joined, size + other);
        }
    }
    CHECK(equal);
    CHECK(hashes);
    CHECK(orders);
    CHECK(finds);
    CHECK(joins);
    for (enum kind kind = 0; kind < KINDS; kind++) {
        [lefts[kind] release];
        [rights[kind] release];
    }
    free(joined);
}

#pragma mark Replacing

/* Documented: the matches are those of the original text, and the search options are honoured.
   How often an anchored search matches is the published CFStringFindAndReplace. */
static const struct replacement {
    CFStringRef text, target, with;
    NSStringCompareOptions options;
    NSRange range;
    NSUInteger count;
    CFStringRef result;
} replacements[] = {
#define ALL ((NSRange){0, NSNotFound})
    {CFSTR("aaaaaaaa"), CFSTR("a"), CFSTR("b"), 0, ALL, 8, CFSTR("bbbbbbbb")},
    {CFSTR("1,2,3,4,5,6"), CFSTR(","), CFSTR(";"), 0, ALL, 5, CFSTR("1;2;3;4;5;6")},
    {CFSTR("one two one"), CFSTR("one"), CFSTR("1"), 0, ALL, 2, CFSTR("1 two 1")},
    {CFSTR("one two one"), CFSTR("one"), CFSTR("three"), 0, ALL, 2, CFSTR("three two three")},
    {CFSTR("a-b-c-"), CFSTR("-"), CFSTR(""), 0, ALL, 3, CFSTR("abc")},
    {CFSTR("aaa"), CFSTR("a"), CFSTR("aa"), 0, ALL, 3, CFSTR("aaaaaa")},
    {CFSTR("aaaaa"), CFSTR("aa"), CFSTR("b"), 0, ALL, 2, CFSTR("bba")},
    {CFSTR("aaaaa"), CFSTR("aa"), CFSTR("b"), NSBackwardsSearch, ALL, 2, CFSTR("abb")},
    {CFSTR("aaaaaa"), CFSTR("a"), CFSTR("b"), 0, {2, 3}, 3, CFSTR("aabbba")},
    {CFSTR("aaaaaa"), CFSTR("a"), CFSTR("bcd"), 0, {4, 2}, 2, CFSTR("aaaabcdbcd")},
    {CFSTR("aaaaaa"), CFSTR("aa"), CFSTR(""), 0, {1, 3}, 1, CFSTR("aaaa")},
    {CFSTR("aaaaaa"), CFSTR("a"), CFSTR("b"), 0, {6, 0}, 0, CFSTR("aaaaaa")},
    {CFSTR("aabaa"), CFSTR("a"), CFSTR("x"), NSAnchoredSearch, ALL, 2, CFSTR("xxbaa")},
    {CFSTR("aabaa"), CFSTR("a"), CFSTR("x"), NSAnchoredSearch | NSBackwardsSearch, ALL, 2,
     CFSTR("aabxx")},
    {CFSTR("baa"), CFSTR("a"), CFSTR("x"), NSAnchoredSearch, ALL, 0, CFSTR("baa")},
    {CFSTR("aAbA"), CFSTR("a"), CFSTR("x"), 0, ALL, 1, CFSTR("xAbA")},
    {CFSTR("aAbA"), CFSTR("a"), CFSTR("x"), NSCaseInsensitiveSearch, ALL, 3, CFSTR("xxbx")},
    {CFSTR("中a中"), CFSTR("中"), CFSTR("é"), 0, ALL, 2, CFSTR("éaé")},
    {CFSTR("a.b.c"), CFSTR("."), CFSTR("中文"), 0, ALL, 2, CFSTR("a中文b中文c")},
    {CFSTR("abc"), CFSTR("abc"), CFSTR(""), 0, ALL, 1, CFSTR("")},
    {CFSTR("abc"), CFSTR("abcd"), CFSTR("x"), 0, ALL, 0, CFSTR("abc")},
    {CFSTR(""), CFSTR("a"), CFSTR("x"), 0, ALL, 0, CFSTR("")},
    {CFSTR("abc"), CFSTR(""), CFSTR("x"), 0, ALL, 0, CFSTR("abc")},
};

static void replacing(void)
{
    for (size_t i = 0; i < sizeof(replacements) / sizeof(replacements[0]); i++) {
        const struct replacement *const row = &replacements[i];
        NSString *const text = (NSString *)row->text, *const target = (NSString *)row->target;
        NSString *const with = (NSString *)row->with, *const result = (NSString *)row->result;
        NSRange range = row->range;
        int const before = failures;

        if (range.length == NSNotFound)
            range.length = [text length];

        NSMutableString *string = [NSMutableString stringWithString:text];
        CHECK([string replaceOccurrencesOfString:target
                                      withString:with
                                         options:row->options
                                           range:range] == row->count);
        CHECK([string isEqualToString:result]);

        ProbeText *own = [[[ProbeText alloc] initWithText:text] autorelease];
        CHECK([own replaceOccurrencesOfString:target
                                   withString:with
                                      options:row->options
                                        range:range] == row->count);
        CHECK([own isEqualToString:result]);
        /* Documented: an empty string is not found. */
        CHECK([[own stringByReplacingOccurrencesOfString:result withString:text]
            isEqualToString:[result length] > 0 ? text : result]);
        CHECK([[text stringByReplacingOccurrencesOfString:target
                                               withString:with
                                                  options:row->options
                                                    range:range] isEqualToString:result]);
        if (failures != before)
            printf("replacing: row %zu gives %s\n", i, [string UTF8String]);
    }

    /* A string may be its own target and replacement. */
    NSMutableString *self = [NSMutableString stringWithString:@"abc"];
    CHECK([self replaceOccurrencesOfString:self
                                withString:self
                                   options:0
                                     range:NSMakeRange(0, 3)] == 1);
    CHECK([self isEqualToString:@"abc"]);

    /* As long as it takes to build the text once: with one move of the tail for each match this
       would take a hundred thousand times as long. */
    NSMutableString *many = [NSMutableString string];
    for (int i = 0; i < 1000; i++)
        [many appendString:@"a,a,a,a,a,a,a,a,a,a,a,a,a,a,a,a,a,a,a,a,"];
    CHECK([many replaceOccurrencesOfString:@","
                                withString:@"--"
                                   options:NSLiteralSearch
                                     range:NSMakeRange(0, [many length])] == 20000);
    CHECK([many length] == 60000 && [many hasSuffix:@"a--a--"]);
}

#pragma mark Lines

/* Leaves something on the stack that is no pointer, where the next call has its variables. */
__attribute__((noinline)) static void dirty_stack(void)
{
    char volatile bytes[4096];

    for (size_t i = 0; i < sizeof(bytes); i++)
        bytes[i] = 0x41;
}

enum { USES = 7 };

/* Methods that read both strings. */
static NSUInteger use_both(int use, NSString *one, NSString *two)
{
    switch (use) {
    case 0:
        return (NSUInteger)[one compare:two];
    case 1:
        return [one isEqualToString:two];
    case 2:
        return [one rangeOfString:two].location;
    case 3:
        return [[one stringByReplacingOccurrencesOfString:two withString:two] length];
    case 4:
        return [[one stringByAppendingString:two] length];
    case 5:
        return [[one stringByPaddingToLength:300 withString:two startingAtIndex:0] length];
    default:
        return [one hash] + [two hash] + strlen([one UTF8String]) + strlen([two UTF8String]);
    }
}

/* A method that ends early, or in which one of the strings raises, frees only what it made. */
static void ending_early(void)
{
    /* Longer than what a view has room for on the stack. */
    NSString *const text = (NSString *)CFSTR(LONG_TEXT());

    CHECK(survives(^{
      NSMutableString *const own = [NSMutableString stringWithString:text];
      dirty_stack();
      [own replaceOccurrencesOfString:@"" withString:@"x" options:0 range:NSMakeRange(0, 3)];
      dirty_stack();
      (void)[text stringByReplacingOccurrencesOfString:@"" withString:@"x"];
    }));
    for (int use = 0; use < USES; use++) {
        for (int failing = 0; failing < 2; failing++) {
            int end = CHILD_RAISED;

            /* One call later each time, until the method gets through. */
            for (int calls = 0; end == CHILD_RAISED && calls < 32; calls++) {
                end = child(@"ProbeFailure", ^{
                  NSString *const bad = [[[FailingText alloc] initWithText:text] autorelease];

                  calls_left = calls;
                  dirty_stack();
                  (void)use_both(use, failing == 0 ? bad : text, failing == 0 ? text : bad);
                });
                CHECK(end == CHILD_RAISED || (end == CHILD_DONE && calls > 0));
            }
            CHECK(end == CHILD_DONE);
            if (end != CHILD_DONE)
                printf("strings: use %d, string %d ends with %d\n", use, failing, end);
        }
    }
}

/* Documented for lines: they end after U+000A, U+000D, U+000D U+000A, U+0085, U+2028 or U+2029.
   For paragraphs neither U+0085 nor U+2028 is one of them. */
static const struct line {
    const unichar *text;
    NSRange range;
    NSUInteger start, end, contents;
    NSUInteger paragraph, paragraph_end, paragraph_contents;
} lines[] = {
#define SAME(start, end, contents) start, end, contents, start, end, contents
    {u"one\ntwo\nthree\n", {1, 5}, SAME(0, 8, 7)},
    {u"one\ntwo\nthree\n", {0, 0}, SAME(0, 4, 3)},
    {u"one\ntwo\nthree\n", {3, 0}, SAME(0, 4, 3)},
    {u"one\ntwo\nthree\n", {3, 1}, SAME(0, 4, 3)},
    {u"one\ntwo\nthree\n", {4, 0}, SAME(4, 8, 7)},
    {u"one\ntwo\nthree\n", {3, 2}, SAME(0, 8, 7)},
    {u"one\ntwo\nthree\n", {0, 14}, SAME(0, 14, 13)},
    {u"one\ntwo\nthree\n", {14, 0}, SAME(14, 14, 14)},
    {u"one\ntwo", {5, 1}, SAME(4, 7, 7)},
    {u"ab\r\ncd\r\n", {1, 1}, SAME(0, 4, 2)},
    {u"ab\r\ncd\r\n", {2, 0}, SAME(0, 4, 2)},
    {u"ab\r\ncd\r\n", {2, 1}, SAME(0, 4, 2)},
    {u"ab\r\ncd\r\n", {3, 0}, SAME(0, 4, 2)},
    {u"ab\r\ncd\r\n", {3, 1}, SAME(0, 4, 2)},
    {u"ab\r\ncd\r\n", {1, 2}, SAME(0, 4, 2)},
    {u"ab\r\ncd\r\n", {3, 2}, SAME(0, 8, 6)},
    {u"ab\r\ncd\r\n", {4, 3}, SAME(4, 8, 6)},
    {u"a\r\rb", {2, 0}, SAME(2, 3, 2)},
    {u"\n", {0, 1}, SAME(0, 1, 0)},
    {u"\r\n", {1, 0}, SAME(0, 2, 0)},
    {u"", {0, 0}, SAME(0, 0, 0)},
    {u"a\u2028b\u2029c", {0, 1}, 0, 2, 1, 0, 4, 3},
    {u"a\u2028b\u2029c", {2, 0}, 2, 4, 3, 0, 4, 3},
    {u"a\u2028b\u2029c", {4, 1}, SAME(4, 5, 5)},
    {u"a\x85"
     u"b",
     {2, 1},
     2,
     3,
     3,
     0,
     3,
     3},
};

static void line_ranges(void)
{
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        const struct line *const row = &lines[i];
        struct text const text = {row->text, "", CFSTR("")};
        BOOL right = YES;

        for (enum kind kind = 0; kind < KINDS; kind++) {
            NSString *string = kind == CONSTANT ? nil : make(kind, &text);
            NSUInteger start = 99, end = 99, contents = 99;

            if (string == nil)
                continue;
            if (kind == HEAP_8BIT) {
                [string release];
                string = [make(SUBCLASS, &text) mutableCopy];
            }
            [string getLineStart:&start end:&end contentsEnd:&contents forRange:row->range];
            right = right && start == row->start && end == row->end && contents == row->contents;
            [string getLineStart:NULL end:NULL contentsEnd:&contents forRange:row->range];
            right = right && contents == row->contents;
            right = right && NSEqualRanges([string lineRangeForRange:row->range],
                                           NSMakeRange(row->start, row->end - row->start));
            [string getParagraphStart:&start end:&end contentsEnd:&contents forRange:row->range];
            right = right && start == row->paragraph && end == row->paragraph_end &&
                    contents == row->paragraph_contents;
            [string release];
        }
        CHECK(right);
        if (!right)
            printf("line_ranges: row %zu\n", i);
    }
}

#pragma mark Bounds, nil and mutation

/* Documented: NSRangeException for a range outside the string. Measured: that a nil search string
   raises NSInvalidArgumentException. Assumed: the same for the other nil arguments. */

static void bounds(void)
{
    const struct text *const hello = &texts[3];
    NSRange const bad[] = {{5, 1},         {6, 0}, {0, 6}, {2, NSUIntegerMax}, {NSUIntegerMax, 1},
                           {NSNotFound, 0}};

    for (enum kind kind = 0; kind < KINDS; kind++) {
        NSString *const string = make(kind, hello);

        /* A subclass answers for its own characters. */
        CHECK(raises(NSRangeException, ^{
          (void)[string characterAtIndex:5];
        }));
        for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
            NSRange const range = bad[i];

            CHECK(raises(NSRangeException, ^{
              unichar buffer[8];
              [string getCharacters:buffer range:range];
            }));
        }
        CHECK(raises(NSRangeException, ^{
          (void)[string substringWithRange:NSMakeRange(3, 3)];
        }));
        CHECK(raises(NSRangeException, ^{
          (void)[string substringFromIndex:6];
        }));
        CHECK(raises(NSRangeException, ^{
          (void)[string substringToIndex:6];
        }));
        CHECK(raises(NSRangeException, ^{
          (void)[string lineRangeForRange:NSMakeRange(6, 0)];
        }));
        CHECK(raises(NSRangeException, ^{
          (void)[string rangeOfString:@"l" options:0 range:NSMakeRange(2, 4)];
        }));
        CHECK(raises(NSInvalidArgumentException, ^{
          (void)[string rangeOfString:(NSString *_Nonnull)nil];
        }));
        CHECK(raises(NSInvalidArgumentException, ^{
          (void)[string hasPrefix:(NSString *_Nonnull)nil];
        }));
        CHECK(raises(NSInvalidArgumentException, ^{
          (void)[string stringByAppendingString:(NSString *_Nonnull)nil];
        }));
        CHECK(![string isEqualToString:(NSString *_Nonnull)nil] && ![string isEqual:nil]);
        /* Documented: an empty string is not found. */
        CHECK([string rangeOfString:@""].location == NSNotFound);
        [string release];
    }

    NSMutableString *mutable = [NSMutableString stringWithString:@"hello"];
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        NSRange const range = bad[i];

        CHECK(raises(NSRangeException, ^{
          [mutable replaceCharactersInRange:range withString:@"x"];
        }));
        CHECK(raises(NSRangeException, ^{
          [mutable deleteCharactersInRange:range];
        }));
        CHECK(raises(NSRangeException, ^{
          (void)[mutable replaceOccurrencesOfString:@"l" withString:@"x" options:0 range:range];
        }));
    }
    CHECK(raises(NSRangeException, ^{
      [mutable insertString:@"x" atIndex:6];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      [mutable replaceCharactersInRange:NSMakeRange(0, 1) withString:(NSString *_Nonnull)nil];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      [mutable appendString:(NSString *_Nonnull)nil];
    }));
    for (enum kind kind = TAGGED; kind <= CONSTANT; kind++) {
        NSMutableString *const fixed = (NSMutableString *)make(kind, hello);

        if (kind == MUTABLE) {
            [fixed release];
            continue;
        }
        CHECK(raises(NSInvalidArgumentException, ^{
          [fixed replaceCharactersInRange:NSMakeRange(0, 1) withString:@"x"];
        }));
        [fixed release];
    }
}

#pragma mark Making strings

static void making(void)
{
    static const unichar high[] = {0xD83D, 0xDE00};
    NSString *format = @"%@|%d|%s|%5.2f|%c|%%";

    CHECK([[NSString stringWithFormat:format, @"é", -7, "x", 1.5, 'z']
        isEqualToString:@"é|-7|x| 1.50|z|%"]);
    CHECK([[NSMutableString stringWithFormat:@"%@", @"text of some length"]
        isEqualToString:@"text of some length"]);
    CHECK([[@"a" stringByAppendingFormat:@"%d", 1] isEqualToString:@"a1"]);
    CHECK([[NSString stringWithCharacters:high length:2] isEqualToString:@"😀"]);
    CHECK([NSString stringWithCString:"\xff" encoding:NSUTF8StringEncoding] == nil);
    CHECK([[NSString stringWithCString:"\xe9"
                              encoding:NSISOLatin1StringEncoding] isEqualToString:@"é"]);
    CHECK([[[[NSString alloc] initWithBytes:"a\0b" length:3
                                   encoding:NSUTF8StringEncoding] autorelease] length] == 3);

    /* Documented: a byte order mark says how UTF-16 is stored. Measured (macOS
       26.3): that it is no character of the string, and that text without one is big-endian. */
    CHECK([[[[NSString alloc] initWithBytes:"\xff\xfe\x2d\x4e"
                                     length:4
                                   encoding:NSUnicodeStringEncoding] autorelease]
        isEqualToString:@"中"]);
    CHECK([[[[NSString alloc] initWithBytes:"\xfe\xff\x4e\x2d"
                                     length:4
                                   encoding:NSUnicodeStringEncoding] autorelease]
        isEqualToString:@"中"]);
    CHECK([[[[NSString alloc] initWithBytes:"\x4e\x2d" length:2
                                   encoding:NSUnicodeStringEncoding] autorelease]
        isEqualToString:@"中"]);
    /* Assumed: half a character is no text, and no bytes are the empty string. */
    CHECK([[NSString alloc] initWithBytes:"a" length:1 encoding:NSUnicodeStringEncoding] == nil);
    CHECK([[[[NSString alloc] initWithBytes:"" length:0
                                   encoding:NSUnicodeStringEncoding] autorelease] length] == 0);

    /* Documented: the current locale formats the numbers, as it does in CFString. */
    CFLocaleRef const locale = CFLocaleCopyCurrent();
    CFStringRef const localized =
        CFStringCreateWithFormat(NULL, (CFDictionaryRef)locale, CFSTR("%d %.2f"), 1234567, 1234.5);
    CHECK([[NSString localizedStringWithFormat:@"%d %.2f", 1234567, 1234.5]
        isEqualToString:(NSString *)localized]);
    CHECK([[NSMutableString localizedStringWithFormat:@"%@", @"é"] isEqualToString:@"é"]);
    CFRelease(localized);
    CFRelease(locale);

    /* The capacity is a hint, not a limit. */
    NSMutableString *grown = [NSMutableString stringWithCapacity:2];
    [grown appendString:@"more than two"];
    [grown insertString:@"much " atIndex:0];
    [grown appendFormat:@" %d", 3];
    CHECK([grown isEqualToString:@"much more than two 3"]);
    [grown deleteCharactersInRange:NSMakeRange(0, 5)];
    CHECK([grown isEqualToString:@"more than two 3"]);

    CHECK([[@"abc" stringByPaddingToLength:7 withString:@"12"
                           startingAtIndex:1] isEqualToString:@"abc2121"]);
    CHECK([[@"abc" stringByPaddingToLength:2 withString:@"."
                           startingAtIndex:0] isEqualToString:@"ab"]);
    CHECK([[@"a中c" stringByReplacingCharactersInRange:NSMakeRange(1, 1)
                                            withString:@"b"] isEqualToString:@"abc"]);

    /* What a string method gives back does not change any more. */
    CHECK(raises(NSInvalidArgumentException, ^{
      [(NSMutableString *)[@"a longer text" stringByAppendingString:@"!"] appendString:@"?"];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      [(NSMutableString *)[@"a longer text" stringByReplacingOccurrencesOfString:@"a"
                                                                      withString:@"b"]
          appendString:@"?"];
    }));

    /* Documented: a subclass has storage and initializers of its own. NSString cannot put a text
       into it, and must not say that it did. */
    CHECK([[[[BareString alloc] init] autorelease] class] == [BareString class]);
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[[BareString alloc] initWithString:@"lost"];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[[BareString alloc] initWithBytes:"lost" length:4 encoding:NSUTF8StringEncoding];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[[BareString alloc] initWithUTF8String:"lost"];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[[BareString alloc] initWithFormat:@"%d", 1];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[[BareString alloc] initWithCharacters:high length:2];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[[BareMutableString alloc] initWithString:@"lost"];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[BareMutableString stringWithString:@"lost"];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[[[[BareString alloc] init] autorelease] length];
    }));

    /* Documented: with a lossy conversion an accent goes, not the letter. */
    char ascii[8] = "";
    NSUInteger used = 0;
    NSRange rest;
    CHECK([@"é1" getBytes:ascii
                maxLength:8
               usedLength:&used
                 encoding:NSASCIIStringEncoding
                  options:NSStringEncodingConversionAllowLossy
                    range:NSMakeRange(0, 2)
           remainingRange:&rest]);
    CHECK(used == 2 && memcmp(ascii, "e1", 2) == 0);
    /* No half of a character: two bytes of three do not fit into 4. */
    CHECK([@"中文" getBytes:ascii
                  maxLength:4
                 usedLength:&used
                   encoding:NSUTF8StringEncoding
                    options:0
                      range:NSMakeRange(0, 2)
             remainingRange:&rest]);
    CHECK(used == 3 && rest.location == 1 && rest.length == 1);
}

static void searching(void)
{
    NSString *const text = @"Résumé resume RESUME";

    CHECK([text rangeOfString:@"resume"].location == 7);
    CHECK([text rangeOfString:@"resume" options:NSBackwardsSearch | NSCaseInsensitiveSearch]
              .location == 14);
    CHECK([text rangeOfString:@"resume"
                      options:NSCaseInsensitiveSearch | NSDiacriticInsensitiveSearch]
              .location == 0);
    CHECK([text rangeOfString:@"resume" options:NSAnchoredSearch].location == NSNotFound);
    CHECK([text containsString:@"RESUME"] && ![text containsString:@"none"]);
    /* Measured for the prefix (macOS 26.3), assumed for the suffix; CFStringHasSuffix says no too.
     */
    CHECK(![text hasPrefix:@""] && ![text hasSuffix:@""]);
    CHECK(![@"" hasPrefix:@""] && ![@"" hasSuffix:@""]);
    CHECK([@"file10" compare:@"file9" options:NSNumericSearch] == NSOrderedDescending);
    CHECK([@"file10" compare:@"file9"] == NSOrderedAscending);
    CHECK([@"ABC" caseInsensitiveCompare:@"abc"] == NSOrderedSame);
    CHECK([@"b" localizedCompare:@"a"] == NSOrderedDescending);
    CHECK([@"xabc" compare:@"abc" options:0 range:NSMakeRange(1, 3)] == NSOrderedSame);
    CHECK(NSEqualRanges([@"a😀b" rangeOfComposedCharacterSequenceAtIndex:2], NSMakeRange(1, 2)));
    CHECK(NSEqualRanges([@"ae\u0301b" rangeOfComposedCharacterSequencesForRange:NSMakeRange(2, 1)],
                        NSMakeRange(1, 2)));
}

/* The numbers a string starts with, from every kind of string: the methods are NSString's own,
   so a constant, a tagged and a subclass string answer alike. Documented: leading white space
   is skipped, what follows the number is ignored, a width's ends are returned beyond them, and
   the text is not read for the user's locale. Tests/host/foundation_string_number has the
   reader's other cases. */
static void numbers(void)
{
#define NUMBER(string)                                                                             \
    {                                                                                              \
        u"" string, string, CFSTR(string)                                                          \
    }
    static const struct text twelve = NUMBER("12"), spaced = NUMBER(" -12.75x"),
                             large = NUMBER("99999999999999999999"), word = NUMBER("Yes"),
                             none = NUMBER("x"), zeros = NUMBER("0010");
#undef NUMBER

    CHECK([@"12" intValue] == 12);
    CHECK([@"2.25" doubleValue] == 2.25);
    for (enum kind kind = 0; kind < KINDS; kind++) {
        NSString *string = make(kind, &twelve);

        CHECK([string intValue] == 12 && [string integerValue] == 12);
        CHECK([string longLongValue] == 12 && [string doubleValue] == 12);
        CHECK([string floatValue] == 12 && [string boolValue]);
        [string release];

        string = make(kind, &spaced);
        if (string != nil) {
            CHECK([string intValue] == -12 && [string longLongValue] == -12);
            CHECK([string doubleValue] == -12.75 && [string floatValue] == -12.75f);
            CHECK([string boolValue]);
            [string release];
        }

        string = make(kind, &large);
        if (string != nil) {
            CHECK([string intValue] == INT_MAX && [string integerValue] == NSIntegerMax);
            CHECK([string longLongValue] == LLONG_MAX && [string doubleValue] == 1e20);
            [string release];
        }

        string = make(kind, &word);
        CHECK([string boolValue] && [string intValue] == 0 && [string doubleValue] == 0);
        [string release];

        string = make(kind, &none);
        CHECK(![string boolValue] && [string intValue] == 0 && [string doubleValue] == 0);
        [string release];

        string = make(kind, &zeros);
        CHECK([string boolValue] && [string intValue] == 10);
        [string release];
    }
    CHECK([@"" intValue] == 0 && [@"" doubleValue] == 0 && ![@"" boolValue]);
    CHECK([@"1e999" doubleValue] == HUGE_VAL && [@"-1e999" floatValue] == -HUGE_VALF);
    CHECK([@"1e39" floatValue] == HUGE_VALF && [@"1e39" doubleValue] == 1e39);
    {
        /* Longer than the room the methods have on the stack. */
        NSMutableString *const text = [NSMutableString string];

        for (int i = 0; i < 40; i++)
            [text appendString:@"          "];
        [text appendString:@"4096.5"];
        CHECK([text intValue] == 4096 && [text doubleValue] == 4096.5);
    }
}

#pragma mark Normal forms

/* One field of a line of NormalizationTest.txt: code points in hexadecimal with spaces
   between, up to a semicolon. Answers the string and moves *at behind the semicolon; nil when
   the field is not one. */
static NSString *normal_field(const char **at)
{
    unichar units[64];
    NSUInteger count = 0;
    const char *p = *at;

    for (;;) {
        char *end;
        unsigned long const point = strtoul(p, &end, 16);

        if (end == p || point > 0x10ffff || count + 2 > sizeof(units) / sizeof(units[0]))
            return nil;
        if (point >= 0x10000) {
            units[count++] = (unichar)(0xd800 + ((point - 0x10000) >> 10));
            units[count++] = (unichar)(0xdc00 + ((point - 0x10000) & 0x3ff));
        }
        else
            units[count++] = (unichar)point;
        p = end;
        if (*p == ';')
            break;
        if (*p != ' ')
            return nil;
    }
    *at = p + 1;
    return [NSString stringWithCharacters:units length:count];
}

/* Unicode's own conformance data (documented: UAX #15, "Conformance"), every line: for the
   columns c1 to c5, NFC of c1, c2 and c3 is c2 and of c4 and c5 is c4; NFD of c1, c2 and c3 is
   c3 and of c4 and c5 is c5; NFKC of all five is c4; NFKD of all five is c5. */
static void normal_data(void)
{
    FILE *const file = fopen("/usr/share/unicode/NormalizationTest.txt", "r");
    char line[1024];
    int lines = 0, wrong = 0;

    CHECK(file != NULL);
    if (file == NULL)
        return;
    while (fgets(line, sizeof line, file) != NULL) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
        const char *at = line;
        NSString *c[5];
        BOOL right = YES;

        if (line[0] == '#' || line[0] == '@' || line[0] == '\n') {
            [pool drain];
            continue;
        }
        for (int i = 0; i < 5 && right; i++)
            right = (c[i] = normal_field(&at)) != nil;
        CHECK(right);
        for (int i = 0; i < 5 && right; i++) {
            right =
                [[c[i] precomposedStringWithCanonicalMapping] isEqualToString:c[i < 3 ? 1 : 3]] &&
                [[c[i] decomposedStringWithCanonicalMapping] isEqualToString:c[i < 3 ? 2 : 4]] &&
                [[c[i] precomposedStringWithCompatibilityMapping] isEqualToString:c[3]] &&
                [[c[i] decomposedStringWithCompatibilityMapping] isEqualToString:c[4]];
        }
        lines++;
        if (!right && wrong++ < 20)
            printf("strings: normal forms differ for the line %.40s\n", line);
        [pool drain];
    }
    fclose(file);
    printf("strings: %d lines of normalization data, %d differ\n", lines, wrong);
    CHECK(lines > 19000);
    CHECK(wrong == 0);
}

static void normal_forms(void)
{
    /* documented: e with acute, and the ligature fi, which only the compatibility forms take
       apart. */
    static const unichar composed[] = {0x00e9, 0xfb01}, apart[] = {'e', 0x0301, 0xfb01},
                         plain[] = {'e', 0x0301, 'f', 'i'}, joined[] = {0x00e9, 'f', 'i'};
    NSString *const text = [NSString stringWithCharacters:composed length:2];
    NSString *const d = [text decomposedStringWithCanonicalMapping];
    NSString *const kd = [text decomposedStringWithCompatibilityMapping];

    CHECK([d isEqualToString:[NSString stringWithCharacters:apart length:3]]);
    CHECK([kd isEqualToString:[NSString stringWithCharacters:plain length:4]]);
    CHECK([[d precomposedStringWithCanonicalMapping] isEqualToString:text]);
    CHECK([[d precomposedStringWithCompatibilityMapping]
        isEqualToString:[NSString stringWithCharacters:joined length:3]]);

    /* An empty string and one that is normal already come back equal, in every form and for
       every kind of string. Whether a Mac answers the same object is not measured (R251), and
       nothing here depends on it. */
    SEL const forms[] = {
        @selector(decomposedStringWithCanonicalMapping),
        @selector(precomposedStringWithCanonicalMapping),
        @selector(decomposedStringWithCompatibilityMapping),
        @selector(precomposedStringWithCompatibilityMapping)
    };
    for (int form = 0; form < 4; form++) {
        NSMutableString *const changing = [NSMutableString stringWithString:@"plain text"];
        NSString *normal;

        CHECK([[@"" performSelector:forms[form]] length] == 0);
        CHECK([[@"abc" performSelector:forms[form]] isEqualToString:@"abc"]);
        /* The answer of a mutable string does not change with it. */
        normal = [changing performSelector:forms[form]];
        [changing appendString:@"!"];
        CHECK([normal isEqualToString:@"plain text"]);
    }

    /* Unicode gives a surrogate that stands alone no mapping (documented: UAX #15); it stays
       where it is and what is around it is still mapped. Assumed against a Mac (R251). */
    static const unichar lone[] = {0xd800, 0x00e9, 0xdc00, 'e', 0x0301, 0xdbff};
    static const unichar lone_d[] = {0xd800, 'e', 0x0301, 0xdc00, 'e', 0x0301, 0xdbff};
    static const unichar lone_c[] = {0xd800, 0x00e9, 0xdc00, 0x00e9, 0xdbff};
    NSString *const broken = [NSString stringWithCharacters:lone length:6];
    CHECK([[broken decomposedStringWithCanonicalMapping]
        isEqualToString:[NSString stringWithCharacters:lone_d length:7]]);
    CHECK([[broken precomposedStringWithCanonicalMapping]
        isEqualToString:[NSString stringWithCharacters:lone_c length:5]]);

    /* documented (UAX #15): marks are put in the order of their combining classes however
       many there are, and a precomposed Hangul syllable is three letters apart. */
    static const unichar marks[] = {'a', 0x0315, 0x0300, 0x05ae, 0x0062};
    static const unichar ordered[] = {'a', 0x05ae, 0x0300, 0x0315, 0x0062};
    static const unichar syllable[] = {0xd4db}, letters[] = {0x1111, 0x1171, 0x11b6};
    CHECK([[[NSString stringWithCharacters:marks length:5] decomposedStringWithCanonicalMapping]
        isEqualToString:[NSString stringWithCharacters:ordered length:5]]);
    CHECK([[[NSString stringWithCharacters:syllable length:1] decomposedStringWithCanonicalMapping]
        isEqualToString:[NSString stringWithCharacters:letters length:3]]);
    CHECK([[[NSString stringWithCharacters:letters length:3] precomposedStringWithCanonicalMapping]
        isEqualToString:[NSString stringWithCharacters:syllable length:1]]);

    /* A very long string: a million composed letters, and one letter under 5000 marks. */
    enum { LONG = 1000000, MARKS = 5000 };
    unichar *const units = malloc(LONG * 2 * sizeof(unichar));
    NSString *many, *back;
    BOOL right = YES;

    for (int i = 0; i < LONG; i++)
        units[i] = 0x00e9;
    many = [[NSString stringWithCharacters:units length:LONG] decomposedStringWithCanonicalMapping];
    CHECK([many length] == LONG * 2);
    for (NSUInteger i = 0; i < LONG * 2 && right; i++)
        right = [many characterAtIndex:i] == (i % 2 == 0 ? 'e' : 0x0301);
    CHECK(right);
    back = [many precomposedStringWithCanonicalMapping];
    CHECK([back length] == LONG && [back characterAtIndex:LONG - 1] == 0x00e9);
    units[0] = 'a';
    for (int i = 1; i <= MARKS; i++)
        units[i] = i % 2 != 0 ? 0x0315 : 0x0300;
    many = [[NSString stringWithCharacters:units
                                    length:MARKS + 1] decomposedStringWithCanonicalMapping];
    CHECK([many length] == MARKS + 1);
    /* Class 230 (U+0300) before class 232 (U+0315), each kind in the order it came. */
    right = [many characterAtIndex:0] == 'a';
    for (NSUInteger i = 1; i <= MARKS && right; i++)
        right = [many characterAtIndex:i] == (i <= MARKS / 2 ? 0x0300 : 0x0315);
    CHECK(right);
    free(units);
    normal_data();
}

struct tally string_checks(void)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    kinds_are_what_they_say();
    for (int i = 0; i < TEXTS; i++) {
        for (enum kind kind = 0; kind < KINDS; kind++) {
            int const before = failures;

            one_string(kind, &texts[i]);
            if (failures != before)
                printf("strings: text %d, kind %d\n", i, kind);
        }
        for (int j = 0; j < TEXTS; j++) {
            int const before = failures;

            two_strings(&texts[i], &texts[j]);
            if (failures != before)
                printf("strings: texts %d and %d\n", i, j);
        }
    }
    replacing();
    ending_early();
    line_ranges();
    bounds();
    making();
    searching();
    numbers();
    normal_forms();
    [pool drain];
    return (struct tally){checks, failures};
}
