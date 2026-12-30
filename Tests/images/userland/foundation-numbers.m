/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Every constructor of NSNumber against every way to read it, at the limits of each type, for
 * a tagged number, a CFNumber, a CFBoolean and an object of a subclass. The expected values are
 * C's own conversions, which Apple documents for these methods. Measured are the types of the
 * literals of char, short, int, long long, float and double, and that YES is equal to 1.
 */

#include "foundation.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

/* A number class of a program's own, with the two methods that NSNumber asks for. */
@interface ProbeCount : NSNumber {
    char _type[2];
    size_t _size;
    unsigned char _bytes[8];
}
+ (instancetype)countWithBytes:(const void *)bytes size:(size_t)size type:(char)type;
@end

@implementation ProbeCount

+ (instancetype)countWithBytes:(const void *)bytes size:(size_t)size type:(char)type
{
    ProbeCount *const count = [[[self alloc] init] autorelease];

    count->_type[0] = type;
    count->_size = size;
    memcpy(count->_bytes, bytes, size);
    return count;
}

- (const char *)objCType
{
    return _type;
}

- (void)getValue:(void *)value
{
    memcpy(value, _bytes, _size);
}

@end

#define COUNT(T, value) [ProbeCount countWithBytes:&(T){value} size:sizeof(T) type:@encode(T)[0]]

@interface BareNumber : NSNumber
@end
@implementation BareNumber
@end

/* Does -getValue: write a T of the value, and not a byte more? */
#define WRITES(number, T, value)                                                                   \
    ({                                                                                             \
        unsigned char bytes[16];                                                                   \
        T const expected = (T)(value);                                                             \
        BOOL right;                                                                                \
        memset(bytes, 0xA5, sizeof(bytes));                                                        \
        [(number) getValue:bytes];                                                                 \
        right = memcmp(bytes, &expected, sizeof(T)) == 0;                                          \
        for (size_t at = sizeof(T); at < sizeof(bytes); at++)                                      \
            right = right && bytes[at] == 0xA5;                                                    \
        right;                                                                                     \
    })

static BOOL writes(NSNumber *number, __int128 value)
{
    switch ([number objCType][0]) {
    case 'c':
        return WRITES(number, char, value);
    case 'C':
        return WRITES(number, unsigned char, value);
    case 's':
        return WRITES(number, short, value);
    case 'S':
        return WRITES(number, unsigned short, value);
    case 'i':
        return WRITES(number, int, value);
    case 'I':
        return WRITES(number, unsigned int, value);
    case 'q':
        return WRITES(number, long long, value);
    case 'Q':
        return WRITES(number, unsigned long long, value);
    default:
        return NO;
    }
}

static void integer(NSNumber *number, __int128 value, const char *type, int line)
{
    int const before = failures;
    char text[32];
    CFNumberRef const cf = (CFNumberRef)number;
    long long wide = 0;
    double real = 0;

    if (value > INT64_MAX)
        snprintf(text, sizeof(text), "%llu", (unsigned long long)value);
    else
        snprintf(text, sizeof(text), "%lld", (long long)value);
    CHECK(strcmp([number objCType], type) == 0);
    CHECK(writes(number, value));
    CHECK([number charValue] == (char)value);
    CHECK([number unsignedCharValue] == (unsigned char)value);
    CHECK([number shortValue] == (short)value);
    CHECK([number unsignedShortValue] == (unsigned short)value);
    CHECK([number intValue] == (int)value);
    CHECK([number unsignedIntValue] == (unsigned int)value);
    CHECK([number longValue] == (long)value);
    CHECK([number unsignedLongValue] == (unsigned long)value);
    CHECK([number longLongValue] == (long long)value);
    CHECK([number unsignedLongLongValue] == (unsigned long long)value);
    CHECK([number integerValue] == (NSInteger)value);
    CHECK([number unsignedIntegerValue] == (NSUInteger)value);
    CHECK([number floatValue] == (float)value);
    CHECK([number doubleValue] == (double)value);
    CHECK([number boolValue] == (value != 0));
    CHECK([[number stringValue] isEqualToString:[NSString stringWithUTF8String:text]]);
    CHECK([[number description] isEqualToString:[number stringValue]]);
    CHECK([[NSString stringWithFormat:@"%@", number] isEqualToString:[number stringValue]]);
    CHECK([number hash] == [[NSNumber numberWithDouble:(double)value] hash]);
    CHECK([number copy] == number);

    CHECK(CFNumberGetValue(cf, kCFNumberSInt64Type, &wide) && wide == (long long)value);
    CFNumberGetValue(cf, kCFNumberFloat64Type, &real);
    CHECK(real == (double)value);
    if (CFGetTypeID(cf) == CFNumberGetTypeID()) {
        CHECK(!CFNumberIsFloatType(cf));
        CHECK(CFNumberGetType(cf) != 0);
    }
    if (failures != before)
        printf("numbers: line %d, %s of type %s, %s\n", line, text, [number objCType],
               object_getClassName(number));
    [number release];
}

static void real(NSNumber *number, double value, const char *type, int line)
{
    int const before = failures;
    double wide = 0;

    CHECK(strcmp([number objCType], type) == 0);
    CHECK(type[0] == 'f' ? WRITES(number, float, value) : WRITES(number, double, value));
    CHECK([number floatValue] == (float)value);
    CHECK([number doubleValue] == value);
    CHECK([number boolValue] == (value != 0));
    if (fabs(value) < 128) {
        CHECK([number charValue] == (char)value);
        CHECK([number shortValue] == (short)value);
    }
    if (value > -0x1p31 && value < 0x1p31) {
        CHECK([number intValue] == (int)value);
        CHECK([number longValue] == (long)value);
        CHECK([number longLongValue] == (long long)value);
        CHECK([number integerValue] == (NSInteger)value);
    }
    if (value >= 0 && value < 0x1p32) {
        CHECK([number unsignedIntValue] == (unsigned int)value);
        CHECK([number unsignedLongLongValue] == (unsigned long long)value);
    }
    CHECK(CFNumberIsFloatType((CFNumberRef)number));
    CFNumberGetValue((CFNumberRef)number, kCFNumberFloat64Type, &wide);
    CHECK(wide == value);
    if (failures != before)
        printf("numbers: line %d, %g of type %s\n", line, value, [number objCType]);
}

/* Each value once from the class method, once from the initializer, once from a subclass and,
   if CFNumber has the type, once from CFNumberCreate, which has its own objects of type int for
   -1 to 12. */
#define EACH(Name, T, type, cf_type, ...)                                                          \
    do {                                                                                           \
        T const values[] = {__VA_ARGS__};                                                          \
        for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {                          \
            T const value = values[i];                                                             \
            const char *const as = value > (T)0 && (__int128)value > INT64_MAX ? "Q" : type;       \
            integer([[NSNumber numberWith##Name:value] retain], value, as, __LINE__);              \
            integer([[NSNumber alloc] initWith##Name:value], value, as, __LINE__);                 \
            integer([COUNT(T, value) retain], value, @encode(T), __LINE__);                        \
            if (cf_type != 0)                                                                      \
                integer((NSNumber *)CFNumberCreate(NULL, cf_type, &value), value,                  \
                        value >= -1 && value <= 12 ? "i" : type, __LINE__);                        \
        }                                                                                          \
    } while (0)

static void constructors(void)
{
    /* Assumed: the type of an unsigned number is the next longer signed one, as CFNumber has it. */
    EACH(Char, char, "c", kCFNumberCharType, 0, 1, -1, 13, CHAR_MIN, CHAR_MAX);
    EACH(UnsignedChar, unsigned char, "s", 0, 0, 1, 127, 128, 200, UCHAR_MAX);
    EACH(Short, short, "s", kCFNumberShortType, 0, 1, -1, 256, SHRT_MIN, SHRT_MAX);
    EACH(UnsignedShort, unsigned short, "i", 0, 0, 1, 32768, USHRT_MAX);
    EACH(Int, int, "i", kCFNumberIntType, 0, 1, -1, 256, 65536, INT_MIN, INT_MAX);
    EACH(UnsignedInt, unsigned int, "q", 0, 0, 1, 0x80000000U, UINT_MAX);
    EACH(Long, long, "q", kCFNumberLongType, 0, 1, -1, 256, 1L << 50, -(1L << 50), LONG_MIN,
         LONG_MAX);
    EACH(UnsignedLong, unsigned long, "q", 0, 0, 1, 1UL << 50, 1UL << 63, ULONG_MAX);
    EACH(LongLong, long long, "q", kCFNumberLongLongType, 0, 1, -1, (1LL << 39) - 1, 1LL << 39,
         -(1LL << 39), -(1LL << 39) - 1, 1LL << 53, (1LL << 53) + 1, LLONG_MIN, LLONG_MAX);
    EACH(UnsignedLongLong, unsigned long long, "q", 0, 0, 1, LLONG_MAX, 1ULL << 63, ULLONG_MAX);
    EACH(Integer, NSInteger, "q", kCFNumberNSIntegerType, 0, 1, -1, NSIntegerMin, NSIntegerMax);
    EACH(UnsignedInteger, NSUInteger, "q", 0, 0, 1, NSUIntegerMax);

    /* Measured: a boolean is a char, and prints as a number. */
    integer([[NSNumber numberWithBool:YES] retain], 1, "c", __LINE__);
    integer([[NSNumber numberWithBool:NO] retain], 0, "c", __LINE__);
    integer([[NSNumber alloc] initWithBool:YES], 1, "c", __LINE__);

    static const float floats[] = {0, 1, -1, 1.5F, -0.5F, 0.1F, FLT_MIN, FLT_MAX, -FLT_MAX};
    static const double doubles[] = {0,       1,        -1,     1.5,    0.5,
                                     -0.5,    0.1,      1e10,   -1e10,  DBL_MIN,
                                     DBL_MAX, -DBL_MAX, 0x1p53, 5e-324, 4294967296.5};
    for (size_t i = 0; i < sizeof(floats) / sizeof(floats[0]); i++) {
        real([NSNumber numberWithFloat:floats[i]], floats[i], "f", __LINE__);
        real([[[NSNumber alloc] initWithFloat:floats[i]] autorelease], floats[i], "f", __LINE__);
        real(COUNT(float, floats[i]), floats[i], "f", __LINE__);
    }
    for (size_t i = 0; i < sizeof(doubles) / sizeof(doubles[0]); i++) {
        real([NSNumber numberWithDouble:doubles[i]], doubles[i], "d", __LINE__);
        real([[[NSNumber alloc] initWithDouble:doubles[i]] autorelease], doubles[i], "d", __LINE__);
        real(COUNT(double, doubles[i]), doubles[i], "d", __LINE__);
    }
}

/* Numbers from the least to the greatest; those of one rank are equal. The order of a NaN and
   of the two zeroes is that of the published CFNumberCompare. */
static void order(void)
{
    /* CFNumber's 128-bit type, which no header has: the high half is first. */
    struct {
        int64_t high;
        uint64_t low;
    } const low = {-(1LL << 36), 0}, high = {1LL << 36, 0};
    struct {
        int rank;
        NSNumber *number;
    } const row[] = {
        {0, @(-INFINITY)},
        {1, @(-DBL_MAX)},
        {2, [(NSNumber *)CFNumberCreate(NULL, (CFNumberType)17, &low) autorelease]},
        {2, @(-0x1p100)},
        {3, @(LLONG_MIN)},
        {3, @(-0x1p63)},
        {3, COUNT(long long, LLONG_MIN)},
        {4, @(-500)},
        {4, [(NSNumber *)CFNumberCreate(NULL, kCFNumberShortType, &(short){-500}) autorelease]},
        {4,
         [(NSNumber *)CFNumberCreate(NULL, kCFNumberSInt64Type, &(long long){-500}) autorelease]},
        {4, @(-500.0F)},
        {4, @(-500.0)},
        {4, COUNT(short, -500)},
        {5, @(-1)},
        {5, @(-1.0)},
        {6, @(-0.5)},
        {7, @(-0.0)},
        {8, @(NAN)},
        {8, @((float)NAN)},
        {9, @0},
        {9, @NO},
        {9, @0.0},
        {9, @0ULL},
        {9, COUNT(char, 0)},
        {10, @0.5},
        {11, @1},
        {11, @YES},
        {11, @1.0},
        {11, @1.0F},
        {11, @((char)1)},
        {11, [(NSNumber *)CFNumberCreate(NULL, kCFNumberIntType, &(int){1}) autorelease]},
        {11, COUNT(unsigned char, 1)},
        {11, COUNT(double, 1.0)},
        {12, @5},
        {12, @5.0},
        {13, @500},
        {13, [(NSNumber *)CFNumberCreate(NULL, kCFNumberIntType, &(int){500}) autorelease]},
        {13, COUNT(int, 500)},
        {14, @500.25},
        {15, @(1LL << 53)},
        {15, @(0x1p53)},
        {16, @((1LL << 53) + 1)},
        {16, COUNT(long long, (1LL << 53) + 1)},
        {17, @(LLONG_MAX)},
        {17, @((unsigned long long)LLONG_MAX)},
        {18, @(0x1p63)},
        {18, @(1ULL << 63)},
        {19, @(ULLONG_MAX - 1)},
        {20, @(ULLONG_MAX)},
        {20, COUNT(unsigned long long, ULLONG_MAX)},
        {21, @(0x1p64)},
        {22, [(NSNumber *)CFNumberCreate(NULL, (CFNumberType)17, &high) autorelease]},
        {22, @(0x1p100)},
        {23, @(DBL_MAX)},
        {24, @(INFINITY)},
    };
    size_t const count = sizeof(row) / sizeof(row[0]);

    for (size_t i = 0; i < count; i++) {
        for (size_t j = 0; j < count; j++) {
            NSNumber *const one = row[i].number, *const two = row[j].number;
            CFNumberRef const first = (CFNumberRef)one, second = (CFNumberRef)two;
            NSComparisonResult const right = row[i].rank < row[j].rank   ? NSOrderedAscending
                                             : row[i].rank > row[j].rank ? NSOrderedDescending
                                                                         : NSOrderedSame;
            BOOL const same = right == NSOrderedSame;
            int const before = failures;

            CHECK([one compare:two] == right);
            CHECK([one isEqualToNumber:two] == same);
            CHECK([one isEqual:two] == same);
            CHECK(!same || [one hash] == [two hash]);
            CHECK((NSComparisonResult)CFNumberCompare(first, second, NULL) == right);
            if (failures != before)
                printf("numbers: %s %s and %s %s\n", object_getClassName(one),
                       [[one description] UTF8String], object_getClassName(two),
                       [[two description] UTF8String]);
        }
    }
    /* 2^100, which only CFNumber can hold. */
    CHECK([[row[2].number description] isEqualToString:@"-1267650600228229401496703205376"]);
    CHECK([[row[count - 4].number description] isEqualToString:@"1267650600228229401496703205376"]);
    CHECK(![@5 isEqual:@"5"] && ![@5 isEqual:nil] && ![@"5" isEqual:@5]);
    CHECK(![@5 isEqualToNumber:(NSNumber *_Nonnull)nil]);
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[@5 compare:(NSNumber *_Nonnull)nil];
    }));
}

/* Documented for -descriptionWithLocale:, which -description and -stringValue call: %0.7g for a
   float and %0.16g for a double. */
static void text(void)
{
    struct {
        NSNumber *number;
        NSString *text;
    } const rows[] = {
        {@1.5, @"1.5"},
        {@1.5F, @"1.5"},
        {@0.1, @"0.1"},
        {@0.1F, @"0.1"},
        {@3.0, @"3"},
        {@-2.25, @"-2.25"},
        {@1e10, @"10000000000"},
        {@1e100, @"1e+100"},
        {@16777216.0F, @"1.677722e+07"},
        {@YES, @"1"},
        {@NO, @"0"},
        {@(ULLONG_MAX), @"18446744073709551615"},
        {@(LLONG_MIN), @"-9223372036854775808"},
        {COUNT(double, 1.5), @"1.5"},
        {COUNT(unsigned char, 200), @"200"},
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        CHECK([[rows[i].number description] isEqualToString:rows[i].text]);
        CHECK([[rows[i].number stringValue] isEqualToString:rows[i].text]);
        CHECK([[rows[i].number descriptionWithLocale:nil] isEqualToString:rows[i].text]);
        CHECK([[NSString stringWithFormat:@"%@", rows[i].number] isEqualToString:rows[i].text]);
    }
}

/* What each function of CFNumber answers for a number that is not a CFNumber. */
static void bridge(void)
{
    NSNumber *const tagged = @300, *const subclass = COUNT(int, 300);
    NSNumber *const rows[] = {tagged, subclass};

    for (size_t i = 0; i < 2; i++) {
        CFNumberRef const number = (CFNumberRef)rows[i];
        signed char tiny = 0;
        int value = 0;
        float real = 0;

        CHECK(CFGetTypeID(number) == CFNumberGetTypeID());
        CHECK(CFNumberGetType(number) == kCFNumberSInt32Type);
        CHECK(CFNumberGetByteSize(number) == 4);
        CHECK(CFNumberGetValue(number, kCFNumberIntType, &value) && value == 300);
        CHECK(CFNumberGetValue(number, kCFNumberFloatType, &real) && real == 300);
        /* Published: the low byte, and false because it is not the value. */
        CHECK(!CFNumberGetValue(number, kCFNumberSInt8Type, &tiny) && tiny == 44);
        CHECK(CFNumberGetValue(number, kCFNumberIntType, NULL));
        CHECK(CFEqual(number, (CFNumberRef)rows[1 - i]));
        CHECK(CFHash(number) == [tagged hash]);
    }
    CHECK(CFBooleanGetValue((CFBooleanRef) @YES) && !CFBooleanGetValue((CFBooleanRef) @NO));
    CHECK(CFGetTypeID((CFTypeRef) @YES) == CFBooleanGetTypeID());

    /* A real that an integer type cannot hold goes to its limit, on both architectures. */
    CHECK([@1e10 intValue] == INT_MAX && [@-1e10 intValue] == INT_MIN);
    CHECK([@1e30 longLongValue] == LLONG_MAX && [@-1e30 longLongValue] == LLONG_MIN);
    CHECK([@1e30 unsignedLongLongValue] == ULLONG_MAX);
    CHECK([@1.5e19 unsignedLongLongValue] == 15000000000000000000ULL);
    CHECK([@(NAN) intValue] == 0 && [@(NAN) unsignedLongLongValue] == 0);

    /* Documented: a subclass has storage of its own. NSNumber cannot put the value there. */
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[[BareNumber alloc] initWithInt:5];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[BareNumber numberWithDouble:5];
    }));
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[[[[BareNumber alloc] init] autorelease] intValue];
    }));
}

struct tally number_checks(void)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    constructors();
    order();
    text();
    bridge();
    [pool drain];
    return (struct tally){checks, failures};
}
