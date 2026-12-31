// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#include <limits.h>
#include <math.h>
#import <objc/runtime.h>
#include <pthread.h>
#include <stdint.h>
#include <sys/wait.h>

#include "../../probe.h"

// What F1a had to assume about numbers, values, ranges and strings (ADR-321 to
// ADR-326). Fixed values only: no clock, no user locale, no home path. A call that
// may crash runs in a child, whose line says how it ended.

// Nothing where the headers ask for something, which a literal nil may not be.
static id nothing;
static const char *no_type;

static const char *text_of(NSString *string)
{
    const char *const text = [string UTF8String];

    return text != NULL ? text : "(null)";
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
                       text_of([exception reason]));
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
        _exit(0);
    }
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (WIFSIGNALED(status))
        probe_note(check, "case=%s signal=%d", name, WTERMSIG(status));
}

static void number(const char *check, const char *name, NSNumber *value)
{
    CFNumberRef const cf = (__bridge CFNumberRef)value;
    BOOL const is_boolean = CFGetTypeID(cf) == CFBooleanGetTypeID();

    probe_note(check,
               "case=%s class=%s type=%s cftype=%ld description=%s string=%s hash=%lu bool=%d "
               "char=%d int=%d longlong=%lld ulonglong=%llu float=%a double=%a",
               name, object_getClassName(value), [value objCType],
               is_boolean ? -1L : (long)CFNumberGetType(cf), text_of([value description]),
               text_of([value stringValue]), (unsigned long)[value hash], [value boolValue],
               [value charValue], [value intValue], [value longLongValue],
               [value unsignedLongLongValue], (double)[value floatValue], [value doubleValue]);
}

#define NUMBER(Name, ...)                                                                          \
    number("number", #Name "(" #__VA_ARGS__ ")", [NSNumber numberWith##Name:(__VA_ARGS__)]);       \
    number("number-init", #Name "(" #__VA_ARGS__ ")",                                              \
           [[NSNumber alloc] initWith##Name:(__VA_ARGS__)])

static void probe_numbers(void)
{
    NUMBER(Bool, YES);
    NUMBER(Bool, NO);
    NUMBER(Char, 1);
    NUMBER(Char, CHAR_MIN);
    NUMBER(UnsignedChar, 1);
    NUMBER(UnsignedChar, 200);
    NUMBER(Short, 1);
    NUMBER(Short, SHRT_MIN);
    NUMBER(UnsignedShort, 1);
    NUMBER(UnsignedShort, USHRT_MAX);
    NUMBER(Int, 1);
    NUMBER(Int, INT_MIN);
    NUMBER(UnsignedInt, 1);
    NUMBER(UnsignedInt, UINT_MAX);
    NUMBER(Long, 1);
    NUMBER(Long, LONG_MIN);
    NUMBER(UnsignedLong, 1);
    NUMBER(UnsignedLong, ULONG_MAX);
    NUMBER(LongLong, 1);
    NUMBER(LongLong, 1LL << 50);
    NUMBER(LongLong, (1LL << 53) + 1);
    NUMBER(LongLong, 1LL << 60);
    NUMBER(LongLong, LLONG_MIN);
    NUMBER(LongLong, LLONG_MAX);
    NUMBER(UnsignedLongLong, 1);
    NUMBER(UnsignedLongLong, LLONG_MAX);
    NUMBER(UnsignedLongLong, 1ULL << 63);
    NUMBER(UnsignedLongLong, ULLONG_MAX);
    NUMBER(Integer, 1);
    NUMBER(UnsignedInteger, 1);
    NUMBER(UnsignedInteger, NSUIntegerMax);
    NUMBER(Float, 1);
    NUMBER(Float, 1.5F);
    NUMBER(Float, 0.1F);
    NUMBER(Float, 16777216.0F);
    NUMBER(Float, NAN);
    NUMBER(Double, 0.0);
    NUMBER(Double, -0.0);
    NUMBER(Double, 1);
    NUMBER(Double, 0.1);
    NUMBER(Double, 0.5);
    NUMBER(Double, 1e10);
    NUMBER(Double, 1e30);
    NUMBER(Double, -1e30);
    NUMBER(Double, 1e100);
    NUMBER(Double, 1.0 / 3);
    NUMBER(Double, NAN);
    NUMBER(Double, INFINITY);
    NUMBER(Double, -INFINITY);
}

static void probe_equality(void)
{
    int const heap = 500;
    NSNumber *const heap_number =
        (__bridge_transfer NSNumber *)CFNumberCreate(NULL, kCFNumberIntType, &heap);
    struct {
        const char *name;
        NSNumber *value;
    } const rows[] = {
        {"yes", [NSNumber numberWithBool:YES]},
        {"no", [NSNumber numberWithBool:NO]},
        {"int0", [NSNumber numberWithInt:0]},
        {"int1", [NSNumber numberWithInt:1]},
        {"double1", [NSNumber numberWithDouble:1]},
        {"float1", [NSNumber numberWithFloat:1]},
        {"char1", [NSNumber numberWithChar:1]},
        {"int500", [NSNumber numberWithInt:500]},
        {"cf500", heap_number},
        {"longlong500", [NSNumber numberWithLongLong:500]},
        {"double500", [NSNumber numberWithDouble:500]},
        {"minus0", [NSNumber numberWithDouble:-0.0]},
        {"zero", [NSNumber numberWithDouble:0.0]},
        {"nan", [NSNumber numberWithDouble:NAN]},
        {"nan-float", [NSNumber numberWithFloat:NAN]},
        {"2^53", [NSNumber numberWithLongLong:1LL << 53]},
        {"2^53+1", [NSNumber numberWithLongLong:(1LL << 53) + 1]},
        {"2^53-double", [NSNumber numberWithDouble:0x1p53]},
        {"2^63", [NSNumber numberWithUnsignedLongLong:1ULL << 63]},
        {"2^63-double", [NSNumber numberWithDouble:0x1p63]},
        {"-2^63", [NSNumber numberWithLongLong:LLONG_MIN]},
        {"ulonglong-max", [NSNumber numberWithUnsignedLongLong:ULLONG_MAX]},
        {"-1", [NSNumber numberWithInt:-1]},
        {"2^64-double", [NSNumber numberWithDouble:0x1p64]},
        {"infinity", [NSNumber numberWithDouble:INFINITY]},
    };
    size_t const count = sizeof(rows) / sizeof(rows[0]);

    for (size_t i = 0; i < count; i++) {
        for (size_t j = 0; j < count; j++)
            probe_note(
                "equal", "one=%s two=%s equal=%d number=%d compare=%ld hash=%d cfequal=%d",
                rows[i].name, rows[j].name, [rows[i].value isEqual:rows[j].value],
                [rows[i].value isEqualToNumber:rows[j].value],
                (long)[rows[i].value compare:rows[j].value],
                [rows[i].value hash] == [rows[j].value hash],
                CFEqual((__bridge CFTypeRef)rows[i].value, (__bridge CFTypeRef)rows[j].value));
    }
    for (size_t i = 0; i < count; i++)
        probe_note("hash", "case=%s hash=%lu", rows[i].name, (unsigned long)[rows[i].value hash]);
    child("number-nil", "compare", ^{
      return [NSString stringWithFormat:@"%ld", (long)[@5 compare:nothing]];
    });
    child("number-nil", "isEqualToNumber", ^{
      return [NSString stringWithFormat:@"%d", [@5 isEqualToNumber:nothing]];
    });
}

static void probe_ranges(void)
{
    static NSString *const texts[] = {
        @"{3, 4}",
        @"3 4",
        @"7",
        @"{7",
        @"",
        @"none",
        @"a1b2c3",
        @"{-3, 4}",
        @"{3, -4}",
        @"{+3,4}",
        @"{3.5, 4}",
        @"{0x10, 4}",
        @"{3}",
        @"{3, x4}",
        @"1,2,3",
        @"3\n4",
        @"{ , 4}",
        @"\u0663 \u0664",
        @"{18446744073709551615, 1}",
        @"{99999999999999999999999, 1}",
        @"{9223372036854775807, 0}",
        @"{9223372036854775808, 0}",
    };

    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
        NSString *const text = texts[i];

        child("range", text_of(text), ^{
          NSRange const range = NSRangeFromString(text);
          return [NSString stringWithFormat:@"%lu %lu", (unsigned long)range.location,
                                            (unsigned long)range.length];
        });
    }
    child("range", "nil", ^{
      return NSStringFromRange(NSRangeFromString(nothing));
    });
}

typedef struct {
    char c;
    int i;
} char_int;

static void probe_values(void)
{
    static const char *const encodings[] = {
        "i",       "l",
        "{a=ci}",  "[4i]",
        "^i",      "^{a}",
        "(u=ci)",  "b3",
        "{a=b3}",  "{a}",
        "?",       "",
        "x",       "{a=i",
        "[4i",     "v",
        "ri",      "Ai",
        "jd",      "D",
        "t",       "@?",
        "ii",      "{?=\"x\"i}",
        "[0i]",    "@\"NSString\"",
        "v16@0:8", "@?<v@?>",
        "{e=}",
    };
    char_int const pair = {1, 2};
    static const int four[4] = {1, 2, 3, 4};
    unsigned char bytes[40];
    void *const address = (void *)(uintptr_t)0x12345678;

    for (size_t i = 0; i < sizeof(bytes); i++)
        bytes[i] = (unsigned char)i;
    for (size_t i = 0; i < sizeof(encodings) / sizeof(encodings[0]); i++) {
        const char *const encoding = encodings[i];

        child("encoding", encoding, ^{
          NSUInteger size = 0, alignment = 0;
          const char *const rest = NSGetSizeAndAlignment(encoding, &size, &alignment);
          return
              [NSString stringWithFormat:@"size=%lu alignment=%lu rest=%s", (unsigned long)size,
                                         (unsigned long)alignment, rest != NULL ? rest : "(null)"];
        });
        child("value", encoding, ^{
          unsigned char room[64] = {0};
          return [[NSValue valueWithBytes:room objCType:encoding] description];
        });
    }
    attempt("value-description", "char_int", ^{
      return [[NSValue valueWithBytes:&pair objCType:@encode(char_int)] description];
    });
    attempt("value-description", "int[4]", ^{
      return [[NSValue valueWithBytes:four objCType:"[4i]"] description];
    });
    attempt("value-description", "pointer", ^{
      return [[NSValue valueWithPointer:address] description];
    });
    for (int size = 23; size <= 40; size += size == 25 ? 15 : 1) {
        char encoding[16];
        const char *const type = encoding;
        const unsigned char *const from = bytes;

        snprintf(encoding, sizeof(encoding), "[%dC]", size);
        attempt("value-description", type, ^{
          return [[NSValue valueWithBytes:from objCType:type] description];
        });
    }
    attempt("value-description", "point 0.1", ^{
      return [[NSValue valueWithPoint:NSMakePoint(0.1, 1e10)] description];
    });
    child("value-size", "smaller", ^{
      char small;
      [[NSValue valueWithBytes:&pair objCType:@encode(char_int)] getValue:&small size:1];
      return @"no exception";
    });
    child("value-size", "larger", ^{
      char large[32];
      [[NSValue valueWithBytes:&pair objCType:@encode(char_int)] getValue:large size:32];
      return @"no exception";
    });
    child("value-size", "point-of-pointer", ^{
      (void)[[NSValue valueWithPointer:NULL] pointValue];
      return @"no exception";
    });
    child("value-size", "number", ^{
      long long wide = 0;
      [@5 getValue:&wide size:sizeof(wide)];
      return @"no exception";
    });
    child("value-nil", "type", ^{
      return [[NSValue valueWithBytes:"" objCType:no_type] description];
    });
    child("value-equal", "number", ^{
      int const five = 5;
      NSValue *const value = [NSValue valueWithBytes:&five objCType:"i"];
      return [NSString stringWithFormat:@"%d %d", [value isEqual:@5], [@5 isEqual:value]];
    });
}

@interface BareString : NSString
@end
@implementation BareString
- (NSUInteger)length
{
    return 2;
}
- (unichar)characterAtIndex:(NSUInteger)index
{
    return index == 0 ? 'o' : 'k';
}
@end
@interface BareMutable : NSMutableString
@end
@implementation BareMutable
@end
@interface BareNumber : NSNumber
@end
@implementation BareNumber
@end
@interface BareValue : NSValue
@end
@implementation BareValue
@end

static NSString *named(id object)
{
    return [NSString stringWithFormat:@"%s", object != nil ? object_getClassName(object) : "nil"];
}

// What the class clusters say to a subclass that does not have the method.
static void probe_subclasses(void)
{
    child("subclass", "string-initWithString", ^{
      return named([[BareString alloc] initWithString:@"text"]);
    });
    child("subclass", "string-initWithCharacters", ^{
      return named([[BareString alloc] initWithCharacters:(const unichar[]){'a'} length:1]);
    });
    child("subclass", "string-initWithBytes", ^{
      return named([[BareString alloc] initWithBytes:"a" length:1 encoding:NSUTF8StringEncoding]);
    });
    child("subclass", "string-initWithFormat", ^{
      return named([[BareString alloc] initWithFormat:@"%d", 1]);
    });
    child("subclass", "string-stringWithString", ^{
      return named([BareString stringWithString:@"text"]);
    });
    child("subclass", "mutable-initWithCapacity", ^{
      return named([[BareMutable alloc] initWithCapacity:4]);
    });
    child("subclass", "mutable-initWithString", ^{
      return named([[BareMutable alloc] initWithString:@"text"]);
    });
    child("subclass", "mutable-length", ^{
      return [NSString stringWithFormat:@"%lu", (unsigned long)[[[BareMutable alloc] init] length]];
    });
    child("subclass", "number-initWithInt", ^{
      return named([[BareNumber alloc] initWithInt:5]);
    });
    child("subclass", "number-numberWithInt", ^{
      return named([BareNumber numberWithInt:5]);
    });
    child("subclass", "number-intValue", ^{
      return [NSString stringWithFormat:@"%d", [[[BareNumber alloc] init] intValue]];
    });
    child("subclass", "value-initWithBytes", ^{
      return named([[BareValue alloc] initWithBytes:"" objCType:"c"]);
    });
    child("subclass", "value-objCType", ^{
      return [NSString stringWithFormat:@"%s", [[[BareValue alloc] init] objCType]];
    });
}

static void probe_strings(void)
{
    NSString *const heap = [NSString stringWithFormat:@"%@ on the heap for certain", @"text"];
    NSString *const tagged = [NSString stringWithFormat:@"%@", @"abc"];
    NSString *const lines = @"one\r\ntwo\u2028three\u2029four\xc2\x85"
                            @"five";
    NSString *const both[] = {heap, tagged};
    static const char *const names[] = {"heap", "tagged"};

    for (int i = 0; i < 2; i++) {
        NSString *const string = both[i];
        NSUInteger const length = [string length];

        child("string-bounds", names[i], ^{
          unichar units[8];
          [string getCharacters:units range:NSMakeRange(length, 1)];
          return @"no exception";
        });
        child("string-bounds", names[i], ^{
          return [NSString stringWithFormat:@"%d", [string characterAtIndex:length]];
        });
        child("string-bounds", names[i], ^{
          return [string substringWithRange:NSMakeRange(1, NSUIntegerMax)];
        });
        child("string-bounds", names[i], ^{
          return NSStringFromRange([string lineRangeForRange:NSMakeRange(length, 1)]);
        });
        child("string-nil", names[i], ^{
          return [string stringByAppendingString:nothing];
        });
        child("string-nil", names[i], ^{
          return [NSString stringWithFormat:@"%d", [string hasPrefix:nothing]];
        });
        child("string-nil", names[i], ^{
          return [NSString stringWithFormat:@"%ld", (long)[string compare:nothing]];
        });
        child("string-empty", names[i], ^{
          return
              [NSString stringWithFormat:@"%@ %d %d", NSStringFromRange([string rangeOfString:@""]),
                                         [string hasPrefix:@""], [string containsString:@""]];
        });
        child("string-empty-suffix", names[i], ^{
          return [NSString stringWithFormat:@"%d", [string hasSuffix:@""]];
        });
    }
    child("string-bounds", "replace", ^{
      NSMutableString *const mutable = [NSMutableString stringWithString:@"abc"];
      [mutable replaceCharactersInRange:NSMakeRange(2, 5) withString:@"x"];
      return mutable;
    });
    child("string-bounds", "insert", ^{
      NSMutableString *const mutable = [NSMutableString stringWithString:@"abc"];
      [mutable insertString:@"x" atIndex:4];
      return mutable;
    });
    child("string-replace", "empty-target", ^{
      return [@"abc" stringByReplacingOccurrencesOfString:@"" withString:@"x"];
    });
    child("string-replace", "overlap", ^{
      return [@"aaaaa" stringByReplacingOccurrencesOfString:@"aa" withString:@"b"];
    });
    child("string-replace", "overlap-backwards", ^{
      return [@"aaaaa" stringByReplacingOccurrencesOfString:@"aa"
                                                 withString:@"b"
                                                    options:NSBackwardsSearch
                                                      range:NSMakeRange(0, 5)];
    });
    child("string-replace", "anchored", ^{
      return [@"aaba" stringByReplacingOccurrencesOfString:@"a"
                                                withString:@"x"
                                                   options:NSAnchoredSearch
                                                     range:NSMakeRange(0, 4)];
    });
    child("string-replace", "anchored-backwards", ^{
      return [@"abaa" stringByReplacingOccurrencesOfString:@"a"
                                                withString:@"x"
                                                   options:NSAnchoredSearch | NSBackwardsSearch
                                                     range:NSMakeRange(0, 4)];
    });
    for (NSUInteger start = 0; start <= [lines length]; start++) {
        NSUInteger line[3], paragraph[3];
        NSRange const range = NSMakeRange(start, 0);

        [lines getLineStart:&line[0] end:&line[1] contentsEnd:&line[2] forRange:range];
        [lines getParagraphStart:&paragraph[0]
                             end:&paragraph[1]
                     contentsEnd:&paragraph[2]
                        forRange:range];
        probe_note("string-lines", "at=%lu line=%lu,%lu,%lu paragraph=%lu,%lu,%lu",
                   (unsigned long)start, (unsigned long)line[0], (unsigned long)line[1],
                   (unsigned long)line[2], (unsigned long)paragraph[0], (unsigned long)paragraph[1],
                   (unsigned long)paragraph[2]);
    }
}

static NSString *decoded(const char *bytes, NSUInteger length, NSStringEncoding encoding)
{
    NSString *const string = [[NSString alloc] initWithBytes:bytes length:length encoding:encoding];
    NSMutableString *const units = [NSMutableString string];

    for (NSUInteger i = 0; i < [string length]; i++)
        [units appendFormat:@"%04x ", [string characterAtIndex:i]];
    return string != nil ? units : nil;
}

// What a byte order mark becomes.
static void probe_marks(void)
{
    child("mark", "utf16-little", ^{
      return decoded("\xff\xfe\x2d\x4e", 4, NSUTF16StringEncoding);
    });
    child("mark", "utf16-big", ^{
      return decoded("\xfe\xff\x4e\x2d", 4, NSUTF16StringEncoding);
    });
    child("mark", "utf16-none", ^{
      return decoded("\x2d\x4e", 2, NSUTF16StringEncoding);
    });
    child("mark", "utf16-half", ^{
      return decoded("a", 1, NSUTF16StringEncoding);
    });
    child("mark", "utf16-given-order", ^{
      return decoded("\xff\xfe\x2d\x4e", 4, NSUTF16LittleEndianStringEncoding);
    });
    child("mark", "utf32-none", ^{
      return decoded("\x2d\x4e\0\0", 4, NSUTF32StringEncoding);
    });
    child("mark", "utf8", ^{
      return decoded("\xef\xbb\xbf"
                     "a",
                     4, NSUTF8StringEncoding);
    });
}

// What a failed assertion raises, and what it logs: the line is not in the result, only its text
// after the thread's number.
static NSString *failure(void (^fail)(NSAssertionHandler *handler))
{
    char text[1024];
    int ends[2], saved;
    NSString *raised = @"nothing";

    must(pipe(ends) == 0, "pipe");
    saved = dup(STDERR_FILENO);
    must(saved >= 0 && dup2(ends[1], STDERR_FILENO) >= 0, "dup2");
    close(ends[1]);
    @try {
        fail([NSAssertionHandler currentHandler]);
    }
    @catch (NSException *exception) {
        raised = [NSString stringWithFormat:@"%@ <%@>", [exception name], [exception reason]];
    }
    dup2(saved, STDERR_FILENO);
    close(saved);
    ssize_t const count = read(ends[0], text, sizeof(text) - 1);
    close(ends[0]);
    text[count > 0 ? count : 0] = '\0';
    const char *const message = strstr(text, "] ");
    return [NSString stringWithFormat:@"%@ log=<%s>", raised, message != NULL ? message + 2 : ""];
}

static void probe_assertions(void)
{
    child("assertion", "function", ^{
      return failure(^(NSAssertionHandler *handler) {
        [handler handleFailureInFunction:@"f" file:@"file.m" lineNumber:12 description:@"%d", 5];
      });
    });
    child("assertion", "instance-method", ^{
      return failure(^(NSAssertionHandler *handler) {
        [handler handleFailureInMethod:@selector(description)
                                object:[[NSObject alloc] init]
                                  file:@"file.m"
                            lineNumber:12
                           description:@"%d", 5];
      });
    });
    child("assertion", "class-method", ^{
      return failure(^(NSAssertionHandler *handler) {
        [handler handleFailureInMethod:@selector(new)
                                object:[NSObject class]
                                  file:@"file.m"
                            lineNumber:12
                           description:@"%d", 5];
      });
    });
}

// NSLog's number in brackets is that of the thread, if it is the one printed here.
static void probe_log(void)
{
    char text[512];
    uint64_t thread = 0;
    int ends[2], saved;
    ssize_t count;

    pthread_threadid_np(NULL, &thread);
    must(pipe(ends) == 0, "pipe");
    saved = dup(STDERR_FILENO);
    must(saved >= 0 && dup2(ends[1], STDERR_FILENO) >= 0, "dup2");
    NSLog(@"probe");
    dup2(saved, STDERR_FILENO);
    close(ends[1]);
    count = read(ends[0], text, sizeof(text) - 1);
    close(ends[0]);
    text[count > 0 ? count : 0] = '\0';
    // Only the text from the process id on: the date and the time are not for a result.
    char *const bracket = strchr(text, '[');
    unsigned long long process = 0, printed = 0;
    int const fields = bracket != NULL ? sscanf(bracket, "[%llu:%llu]", &process, &printed) : 0;
    probe_note("log", "fields=%d process-is-pid=%d thread-is-threadid=%d", fields,
               process == (unsigned long long)getpid(), printed == thread);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    @autoreleasepool {
        probe_numbers();
        probe_equality();
        probe_ranges();
        probe_values();
        probe_subclasses();
        probe_strings();
        probe_marks();
        probe_assertions();
        probe_log();
    }
    return 0;
}
