/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSValue and the encodings of its types: the compiler says what each size and alignment is.
 * The texts of the exceptions and the bytes in a description are assumed.
 */

#include "foundation.h"

#include <complex.h>
#include <stdlib.h>

struct node {
    struct node *next;
    int value;
};
struct empty {};
struct bits {
    unsigned int low : 3, high : 29;
};
struct mixed {
    char c;
    int i;
    char d;
    double x;
    short s[3];
    union {
        char c;
        long long q;
        char text[9];
    } u;
    struct bits *bits;
    void (^block)(int, struct node *);
    id object;
    NSString *string;
    void (*function)(int);
    Class class;
    SEL selector;
    const char *text;
    float matrix[2][3];
    struct {
        char only;
    } inner;
    long double big;
    char last;
};

@interface ProbeRange : NSValue {
    NSRange _range;
}
- (instancetype)initWithRange:(NSRange)range;
@end
@implementation ProbeRange
- (instancetype)initWithRange:(NSRange)range
{
    if ((self = [super init]) != nil)
        _range = range;
    return self;
}
- (const char *)objCType
{
    return @encode(NSRange);
}
- (void)getValue:(void *)value size:(NSUInteger)size
{
    CHECK(size == sizeof(_range));
    memcpy(value, &_range, sizeof(_range));
}
@end

@interface BareValue : NSValue
@end
@implementation BareValue
@end

/* A value of T, with each byte of it different: it comes back whole, and nothing is written
   behind it. */
#define ROUND(T)                                                                                   \
    do {                                                                                           \
        unsigned char in[sizeof(T) + 1], out[sizeof(T) + 1];                                       \
        NSUInteger size = 99, alignment = 99;                                                      \
        NSValue *value, *same;                                                                     \
        for (size_t i = 0; i < sizeof(in); i++)                                                    \
            in[i] = (unsigned char)(i * 7 + 1);                                                    \
        const char *const rest = NSGetSizeAndAlignment(@encode(T), &size, &alignment);             \
        CHECK(*rest == '\0');                                                                      \
        CHECK(size == sizeof(T));                                                                  \
        CHECK(alignment == _Alignof(T));                                                           \
        value = [NSValue valueWithBytes:in objCType:@encode(T)];                                   \
        CHECK(strcmp([value objCType], @encode(T)) == 0);                                          \
        memset(out, 0xEE, sizeof(out));                                                            \
        [value getValue:out];                                                                      \
        CHECK(memcmp(in, out, sizeof(T)) == 0 && out[sizeof(T)] == 0xEE);                          \
        memset(out, 0xEE, sizeof(out));                                                            \
        [value getValue:out size:sizeof(T)];                                                       \
        CHECK(memcmp(in, out, sizeof(T)) == 0 && out[sizeof(T)] == 0xEE);                          \
        same = [[[NSValue alloc] initWithBytes:in objCType:@encode(T)] autorelease];               \
        CHECK([value isEqual:same] && [value isEqualToValue:same] && [value hash] == [same hash]); \
        in[sizeof(T) - 1] ^= 1;                                                                    \
        same = [NSValue valueWithBytes:in objCType:@encode(T)];                                    \
        CHECK(![value isEqual:same]);                                                              \
        CHECK([value copy] == value);                                                              \
        [value release];                                                                           \
        CHECK(raises(NSInvalidArgumentException, ^{                                                \
          unsigned char small[sizeof(T) + 1];                                                      \
          [value getValue:small size:sizeof(T) - 1];                                               \
        }));                                                                                       \
        CHECK(raises(NSInvalidArgumentException, ^{                                                \
          unsigned char large[sizeof(T) + 1];                                                      \
          [value getValue:large size:sizeof(T) + 1];                                               \
        }));                                                                                       \
    } while (0)

typedef struct {
    char c;
    int i;
} char_int;
typedef int four_ints[4];
typedef struct node *node_pointer;
typedef void (^block)(int);
typedef struct {
    struct {
        char a[3];
        short b;
    } inner[2];
    char last;
} nested;

static void encodings(void)
{
    static const char *const bad[] = {
        "",
        "x",
        "{a",
        "{a=i",
        "{a=i]",
        "[4i",
        "[i]",
        "[4]",
        "(u=i",
        "^",
        "r",
        "@\"NSStr",
        "@?<v",
        "{a=\"x}",
        "{a}",
        "?",
        "b3",
        "{b=b3}",
        "b",
        "ii",
        "{a=i}}",
        "j",
        "jv",
        "\xff",
        "[9223372036854775807i]",
        "{a=[4611686018427387904q]c}",
        "[99999999999999999999999c]",
        "[4611686018427387904[4c]]",
        "{a=[9223372036854775807c]c}",
    };
    static const struct {
        const char *encoding;
        size_t size, alignment;
    } good[] = {
        {"^i", 8, 8},
        {"^^{node}", 8, 8},
        {"^{bits=b3b29}", 8, 8},
        {"^?", 8, 8},
        {"r^{node=^{node}i}", 8, 8},
        {"rnNoORVAi", 4, 4},
        {"@\"NSString\"", 8, 8},
        {"@\"<NSCopying>\"", 8, 8},
        {"@?<v@?i@?<v@?>>", 8, 8},
        {"{?=\"x\"d\"y\"c}", 16, 8},
        {"{pair<int, a<char>>=ic}", 8, 4},
        {"{e=}", 0, 1},
        {"[0i]", 0, 4},
        {"jf", 8, 4},
        {"jd", 16, 8},
        {"l", 4, 4},
        {"L", 4, 4},
        {"(u=c[9c]s)", 10, 2},
        {"v", 0, 1},
    };
    static char deep[2048];

    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        NSUInteger size = 99, alignment = 99;
        const char *const rest = NSGetSizeAndAlignment(good[i].encoding, &size, &alignment);

        CHECK(*rest == '\0' && size == good[i].size && alignment == good[i].alignment);
    }
    /* One type at a time. */
    CHECK(strcmp(NSGetSizeAndAlignment("{a=ic}@:", NULL, NULL), "@:") == 0);

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        const char *const encoding = bad[i];
        BOOL const refused = raises(NSInvalidArgumentException, ^{
          (void)[NSValue valueWithBytes:&(char[64]){0} objCType:encoding];
        });

        CHECK(refused);
        if (!refused)
            printf("values: encoding %s\n", encoding);
    }
    for (size_t i = 0; i < 1000; i++) {
        deep[i] = i % 2 != 0 ? '1' : '[';
        deep[i + 1001] = ']';
    }
    deep[1000] = 'c';
    deep[2001] = '\0';
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)NSGetSizeAndAlignment(deep, NULL, NULL);
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)NSGetSizeAndAlignment((const char *_Nonnull)NULL, NULL, NULL);
    }));
}

static void values(void)
{
    int number = 5, *pointer = &number;
    NSRange const range = {2, 3};
    ProbeRange *const probe = [[[ProbeRange alloc] initWithRange:range] autorelease];
    NSValue *const value = [NSValue valueWithRange:range];
    NSRange read = {0, 0};

    /* "^i" is one pointer: what it points to is not of the value. */
    NSValue *const address = [NSValue valueWithBytes:&pointer objCType:@encode(int *)];
    CHECK([address pointerValue] == pointer);
    CHECK([[NSValue valueWithPointer:pointer] pointerValue] == pointer);
    CHECK([[NSValue valueWithPointer:NULL] pointerValue] == NULL);
    CHECK([[NSValue valueWithNonretainedObject:probe] nonretainedObjectValue] == probe);
    CHECK([[NSValue valueWithNonretainedObject:nil] nonretainedObjectValue] == nil);

    /* Measured. */
    CHECK([[value description] isEqualToString:@"NSRange: {2, 3}"]);
    CHECK([[[NSValue valueWithPoint:NSMakePoint(1.5, -2.25)] description]
        isEqualToString:@"NSPoint: {1.5, -2.25}"]);
    CHECK([[[NSValue valueWithSize:NSMakeSize(3, 4.5)] description]
        isEqualToString:@"NSSize: {3, 4.5}"]);
    CHECK([[[NSValue valueWithRect:NSMakeRect(1, 2, 3, 4)] description]
        isEqualToString:@"NSRect: {{1, 2}, {3, 4}}"]);
    CHECK([[NSValue valueWithRect:NSMakeRect(1, 2, 3, 4)] rectValue].size.height == 4);
    CHECK([[NSValue valueWithPoint:NSMakePoint(1.5, -2.25)] pointValue].y == -2.25);
    CHECK(NSEdgeInsetsEqual(
        [[NSValue valueWithEdgeInsets:NSEdgeInsetsMake(1, 2, 3, 4)] edgeInsetsValue],
        NSEdgeInsetsMake(1, 2, 3, 4)));
    CHECK(strcmp([[NSValue valueWithEdgeInsets:NSEdgeInsetsZero] objCType],
                 "{NSEdgeInsets=dddd}") == 0);
    CHECK([[NSValue valueWithSize:NSMakeSize(3, 4.5)] sizeValue].width == 3);
    /* Assumed. */
    CHECK([[[NSValue valueWithBytes:&(short){0x0102} objCType:"s"] description]
        isEqualToString:@"{length = 2, bytes = 0x0201}"]);

    /* A subclass with the newer of the two readers answers the older one too, and is equal to
       the value of NSValue's own, both ways. */
    [probe getValue:&read];
    CHECK(NSEqualRanges(read, range) && NSEqualRanges([probe rangeValue], range));
    CHECK([probe isEqual:value] && [value isEqual:probe] && [probe hash] == [value hash]);
    CHECK([[probe description] isEqualToString:@"NSRange: {2, 3}"]);
    CHECK(![value isEqual:nil] && ![value isEqual:@"x"]);
    CHECK(![value isEqualToValue:[NSValue valueWithPoint:NSMakePoint(2, 3)]]);
    /* Measured (macOS 26.3): the value is equal to the number, and the number not to the value. */
    CHECK([[NSValue valueWithBytes:&number objCType:"i"] isEqual:@5]);
    CHECK(![@5 isEqual:[NSValue valueWithBytes:&number objCType:"i"]]);

    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[address rangeValue];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[NSValue valueWithBytes:(const void *_Nonnull)NULL objCType:"i"];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[NSValue valueWithBytes:"" objCType:(const char *_Nonnull)NULL];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[BareValue valueWithBytes:"" objCType:"c"];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[[[[BareValue alloc] init] autorelease] objCType];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      char byte;
      [[[[BareValue alloc] init] autorelease] getValue:&byte];
    }));
    /* NSNumber is a value as well, and its size is checked too. */
    CHECK(raises(NSInvalidArgumentException, ^{
      long long wide;
      [@5 getValue:&wide size:sizeof(wide)];
    }));
    number = 0;
    [@5 getValue:&number size:sizeof(number)];
    CHECK(number == 5);
}

static void ranges(void)
{
    /* Documented: two integers, one, or none. Assumed: what is between them, a sign, and a number
       that is too large. */
    static const struct {
        NSString *text;
        NSRange range;
    } rows[] = {
        {@"{3, 4}", {3, 4}},
        {@"3 4", {3, 4}},
        {@"  {  12,34 }", {12, 34}},
        {@"{0, 0}", {0, 0}},
        {@"7", {7, 0}},
        {@"{7", {7, 0}},
        {@"", {0, 0}},
        {@"none", {0, 0}},
        {@"a1b2c3", {1, 2}},
        {@"{9223372036854775807, 0}", {NSNotFound, 0}},
        {@"{18446744073709551615, 18446744073709551616}", {NSUIntegerMax, NSUIntegerMax}},
        {@"{99999999999999999999999, 1}", {NSUIntegerMax, 1}},
        {@"\u4e2d 5\u6587 6", {5, 6}},
    };
    static const NSRange back[] = {{0, 0}, {3, 4}, {NSNotFound, 0}, {NSUIntegerMax, NSUIntegerMax}};

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        NSRange const range = NSRangeFromString(rows[i].text);

        CHECK(NSEqualRanges(range, rows[i].range));
        if (!NSEqualRanges(range, rows[i].range))
            printf("values: range %s\n", [rows[i].text UTF8String]);
    }
    for (size_t i = 0; i < sizeof(back) / sizeof(back[0]); i++)
        CHECK(NSEqualRanges(NSRangeFromString(NSStringFromRange(back[i])), back[i]));
    CHECK([NSStringFromRange(NSMakeRange(3, 4)) isEqualToString:@"{3, 4}"]);
    CHECK(NSEqualRanges(NSUnionRange(NSMakeRange(2, 3), NSMakeRange(8, 1)), NSMakeRange(2, 7)));
    CHECK(NSEqualRanges(NSIntersectionRange(NSMakeRange(2, 3), NSMakeRange(8, 1)),
                        NSMakeRange(0, 0)));
}

static void geometry(void)
{
    NSRect const one = NSMakeRect(1, 2, 3, 4), empty = NSMakeRect(9, 9, 0, 5);
    CGRect const same = one;

    /* Documented: they are the types of CoreGraphics, and so a value has their names. */
    CHECK(strcmp(@encode(NSPoint), "{CGPoint=dd}") == 0);
    CHECK(strcmp(@encode(NSSize), "{CGSize=dd}") == 0);
    CHECK(strcmp(@encode(NSRect), "{CGRect={CGPoint=dd}{CGSize=dd}}") == 0);
    CHECK([[NSValue valueWithBytes:&same objCType:"{CGRect={CGPoint=dd}{CGSize=dd}}"]
        isEqual:[NSValue valueWithRect:one]]);

    /* Documented. */
    CHECK(NSEqualRects(NSUnionRect(one, NSMakeRect(0, 5, 2, 2)), NSMakeRect(0, 2, 4, 5)));
    CHECK(NSEqualRects(NSUnionRect(one, empty), one) && NSEqualRects(NSUnionRect(empty, one), one));
    CHECK(NSEqualRects(NSUnionRect(empty, empty), NSZeroRect));
    CHECK(
        NSEqualRects(NSIntegralRect(NSMakeRect(-1.5, 1.5, 2, 1e300)), NSMakeRect(-2, 1, 3, 1e300)));
    CHECK(NSEqualRects(NSIntegralRect(empty), NSZeroRect));
    CHECK(NSEqualRects(NSInsetRect(one, 1, -1), NSMakeRect(2, 1, 1, 6)));
    CHECK(NSEqualRects(NSOffsetRect(one, 1, -1), NSMakeRect(2, 1, 3, 4)));
    CHECK(NSPointInRect(NSMakePoint(1, 2), one) && !NSPointInRect(NSMakePoint(4, 2), one));
    CHECK(NSIsEmptyRect(empty) && NSIsEmptyRect(NSMakeRect(0, 0, 1, -1)) && !NSIsEmptyRect(one));
    CHECK(NSEqualPoints(NSZeroPoint, NSMakePoint(0, 0)));
    CHECK(NSEqualSizes(NSZeroSize, NSMakeSize(0, 0)) && !NSEqualSizes(one.size, NSZeroSize));
}

/* Documented: an empty rectangle has nothing in common with any, and only touching is nothing. */
static void two_rectangles(void)
{
    static struct {
        NSRect one, other, both;
        BOOL contains;
    } const rows[] = {
        {{{0, 0}, {4, 4}}, {{1, 1}, {2, 2}}, {{1, 1}, {2, 2}}, YES},
        {{{0, 0}, {4, 4}}, {{0, 0}, {4, 4}}, {{0, 0}, {4, 4}}, YES},
        {{{0, 0}, {4, 4}}, {{2, 3}, {5, 5}}, {{2, 3}, {2, 1}}, NO},
        {{{0, 0}, {4, 4}}, {{-1, 1}, {9, 1}}, {{0, 1}, {4, 1}}, NO},
        {{{0, 0}, {4, 4}}, {{4, 0}, {4, 4}}, {{0, 0}, {0, 0}}, NO},
        {{{0, 0}, {4, 4}}, {{0, 4}, {4, 4}}, {{0, 0}, {0, 0}}, NO},
        {{{0, 0}, {4, 4}}, {{1, 1}, {0, 2}}, {{0, 0}, {0, 0}}, NO},
        {{{0, 0}, {4, 4}}, {{3, 3}, {-1, 1}}, {{0, 0}, {0, 0}}, NO},
        {{{0, 0}, {0, 0}}, {{0, 0}, {0, 0}}, {{0, 0}, {0, 0}}, NO},
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        NSRect const one = rows[i].one, other = rows[i].other;

        CHECK(NSEqualRects(NSIntersectionRect(one, other), rows[i].both));
        CHECK(NSEqualRects(NSIntersectionRect(other, one), rows[i].both));
        CHECK(NSIntersectsRect(one, other) == !NSIsEmptyRect(rows[i].both));
        CHECK(NSIntersectsRect(other, one) == !NSIsEmptyRect(rows[i].both));
        CHECK(NSContainsRect(one, other) == rows[i].contains);
    }

    /* The first row of pixels: on the lower edge when the y axis goes down, else on the upper. */
    NSRect const square = NSMakeRect(0, 0, 4, 4);
    CHECK(NSMouseInRect(NSMakePoint(1, 0), square, YES));
    CHECK(!NSMouseInRect(NSMakePoint(1, 4), square, YES));
    CHECK(!NSMouseInRect(NSMakePoint(1, 0), square, NO));
    CHECK(NSMouseInRect(NSMakePoint(1, 4), square, NO));
    for (int flipped = 0; flipped < 2; flipped++) {
        CHECK(NSMouseInRect(NSMakePoint(0, 1), square, flipped != 0));
        CHECK(!NSMouseInRect(NSMakePoint(4, 1), square, flipped != 0));
    }
    CHECK(NSEdgeInsetsEqual(NSEdgeInsetsMake(0, 0, 0, 0), NSEdgeInsetsZero));
    CHECK(!NSEdgeInsetsEqual(NSEdgeInsetsMake(0, 0, 0, 1), NSEdgeInsetsZero));
}

/* The slice is on the named side, and never more than there is. */
static void divided_rectangles(void)
{
    static struct {
        CGFloat amount;
        NSRectEdge edge;
        NSRect slice, rest;
    } const rows[] = {
        {3, NSRectEdgeMinX, {{1, 2}, {3, 8}}, {{4, 2}, {7, 8}}},
        {3, NSRectEdgeMaxX, {{8, 2}, {3, 8}}, {{1, 2}, {7, 8}}},
        {3, NSRectEdgeMinY, {{1, 2}, {10, 3}}, {{1, 5}, {10, 5}}},
        {3, NSRectEdgeMaxY, {{1, 7}, {10, 3}}, {{1, 2}, {10, 5}}},
        {0, NSRectEdgeMinX, {{1, 2}, {0, 8}}, {{1, 2}, {10, 8}}},
        {10, NSRectEdgeMinX, {{1, 2}, {10, 8}}, {{11, 2}, {0, 8}}},
        {99, NSRectEdgeMaxY, {{1, 2}, {10, 8}}, {{1, 2}, {10, 0}}},
        {-1, NSRectEdgeMinY, {{1, 2}, {10, 0}}, {{1, 2}, {10, 8}}}, /* assumed */
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        NSRect slice, rest;

        NSDivideRect(NSMakeRect(1, 2, 10, 8), &slice, &rest, rows[i].amount, rows[i].edge);
        CHECK(NSEqualRects(slice, rows[i].slice) && NSEqualRects(rest, rows[i].rest));
    }
}

/* Documented: which way each edge goes. Assumed: half way goes up, and down when flipped. */
static void whole_rectangles(void)
{
    static struct {
        NSAlignmentOptions options;
        NSRect of, is;
    } const rows[] = {
        {NSAlignAllEdgesInward, {{0.25, -1.5}, {3, 3}}, {{1, -1}, {2, 2}}},
        {NSAlignAllEdgesOutward, {{0.25, -1.5}, {3, 3}}, {{0, -2}, {4, 4}}},
        {NSAlignAllEdgesNearest, {{0.25, -1.75}, {3, 3}}, {{0, -2}, {3, 3}}},
        {NSAlignAllEdgesNearest, {{0.5, 0.5}, {2, 2}}, {{1, 1}, {2, 2}}},
        {NSAlignAllEdgesNearest | NSAlignRectFlipped, {{0.5, 0.5}, {2, 2}}, {{1, 0}, {2, 2}}},
        {NSAlignAllEdgesInward, {{0.25, 0.25}, {0.5, 0.5}}, {{1, 1}, {0, 0}}},
        {NSAlignAllEdgesOutward, {{1, 2}, {3, 4}}, {{1, 2}, {3, 4}}},
        {NSAlignMinXOutward | NSAlignWidthInward | NSAlignMinYInward | NSAlignHeightOutward,
         {{0.5, 0.5}, {2.5, 2.5}},
         {{0, 1}, {2, 3}}},
        {NSAlignMaxXOutward | NSAlignWidthInward | NSAlignMaxYInward | NSAlignHeightOutward,
         {{0.5, 0.75}, {2.75, 2.5}},
         {{2, 0}, {2, 3}}},
    };
    static NSAlignmentOptions const wrong[] = {
        0,
        NSAlignMinXInward,
        NSAlignAllEdgesInward | NSAlignWidthInward,
        NSAlignAllEdgesInward | NSAlignMinXOutward,
        NSAlignMinXInward | NSAlignMaxXInward,
        NSAlignWidthInward | NSAlignHeightInward,
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++)
        CHECK(NSEqualRects(NSIntegralRectWithOptions(rows[i].of, rows[i].options), rows[i].is));
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        NSString *name = nil;

        @try {
            (void)NSIntegralRectWithOptions(NSMakeRect(0, 0, 1, 1), wrong[i]);
        }
        @catch (NSException *exception) {
            name = [exception name];
        }
        CHECK([name isEqualToString:NSInvalidArgumentException]);
    }
}

static void geometry_texts(void)
{
    static struct {
        NSString *text;
        NSRect rect;
    } const rows[] = {
        {@"{{1, 2}, {3.25, 4}}", {{1, 2}, {3.25, 4}}},
        {@"{{-0.5, 1e+300}, {0, -4}}", {{-0.5, 1e300}, {0, -4}}},
        {@"1 2 3 4 5", {{1, 2}, {3, 4}}},
        {@"{{-.5, +.25}, {--3, .}}", {{-0.5, 0.25}, {-3, 0}}},
        {@"{{1, 2}}", {{1, 2}, {0, 0}}},
        {@"x=1, y=\u00e92", {{1, 2}, {0, 0}}},
        {@"no number -", {{0, 0}, {0, 0}}},
        {@"", {{0, 0}, {0, 0}}},
    };
    static CGFloat const values[] = {0, -1, 0.1, 1.0 / 3, 1e-300, 1.7976931348623157e308};

    CHECK([NSStringFromPoint(NSMakePoint(1, -2.5)) isEqualToString:@"{1, -2.5}"]);
    CHECK([NSStringFromSize(NSMakeSize(1, -2.5)) isEqualToString:@"{1, -2.5}"]);
    CHECK([NSStringFromRect(rows[0].rect) isEqualToString:rows[0].text]);
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        CHECK(NSEqualRects(NSRectFromString(rows[i].text), rows[i].rect));
        CHECK(NSEqualPoints(NSPointFromString(rows[i].text), rows[i].rect.origin));
        CHECK(NSSizeFromString(rows[i].text).height == rows[i].rect.origin.y);
    }
    /* What a rectangle is written as reads as the same one. */
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        NSRect const rect = NSMakeRect(values[i], -values[i], 1, values[i]);

        CHECK(NSEqualRects(NSRectFromString(NSStringFromRect(rect)), rect));
    }
    CHECK(NSEqualRects(NSRectFromString((id _Nonnull)nil), NSZeroRect));
}

struct tally value_checks(void)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    ROUND(char);
    ROUND(unsigned char);
    ROUND(_Bool);
    ROUND(short);
    ROUND(int);
    ROUND(unsigned int);
    ROUND(long);
    ROUND(unsigned long);
    ROUND(long long);
    ROUND(__int128);
    ROUND(float);
    ROUND(double);
    ROUND(long double);
    ROUND(double complex);
    ROUND(char *);
    ROUND(id);
    ROUND(Class);
    ROUND(SEL);
    ROUND(block);
    ROUND(int *);
    ROUND(node_pointer);
    ROUND(struct node);
    ROUND(struct bits *);
    ROUND(char_int);
    ROUND(four_ints);
    ROUND(nested);
    ROUND(struct mixed);
    ROUND(NSRect);
    encodings();
    values();
    ranges();
    geometry();
    two_rectangles();
    divided_rectangles();
    whole_rectangles();
    geometry_texts();
    [pool drain];
    return (struct tally){checks, failures};
}
