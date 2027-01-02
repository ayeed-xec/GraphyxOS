/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Foundation.framework F1a as a program uses it: strings, numbers, values, errors, exceptions,
 * null, autorelease pools, assertions and the CoreFoundation bridge in both directions. The
 * files foundation-*.m beside this one go through each class method by method; foundation.h
 * says where the expected values come from.
 */

#include "foundation.h"

#include <execinfo.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

/* Subclass of the mutable cluster placeholder: a super init call must keep self. */
@interface ProbeMutableString : NSMutableString
@end

@implementation ProbeMutableString

- (instancetype)initWithCapacity:(NSUInteger)capacity
{
    return [super initWithCapacity:capacity];
}

@end

/* A subclass with storage of its own. It starts with -init: NSNumber's other initializers are
   those of the cluster, which has no place for the value of a subclass. */
@interface ProbeNumber : NSNumber {
    int _probeValue;
}
@end

@implementation ProbeNumber

- (instancetype)initWithInt:(int)value
{
    if ((self = [super init]) == nil) {
        return nil;
    }
    _probeValue = value;
    return self;
}

- (const char *)objCType
{
    return "i";
}

- (void)getValue:(void *)value
{
    *(int *)value = _probeValue;
}

@end

/* The same for NSValue. */
@interface ProbeValue : NSValue {
    unsigned char _probeBytes[sizeof(NSRange)];
    char _probeType[16];
}
@end

@implementation ProbeValue

- (instancetype)initWithBytes:(const void *)value objCType:(const char *)objCType
{
    if ((self = [super init]) == nil) {
        return nil;
    }
    if (strcmp(objCType, @encode(NSRange)) != 0) {
        [self release];
        return nil;
    }
    memcpy(_probeBytes, value, sizeof(NSRange));
    strncpy(_probeType, objCType, sizeof(_probeType) - 1);
    _probeType[sizeof(_probeType) - 1] = '\0';
    return self;
}

- (const char *)objCType
{
    return _probeType;
}

- (void)getValue:(void *)value size:(NSUInteger)size
{
    (void)size;
    memcpy(value, _probeBytes, sizeof(NSRange));
}

@end

/* A crash says where it was, in the log, before the program ends as it would have: the
   machine the tests boot in keeps no crash report. */
const char *foundation_case;

static void on_crash(int number)
{
    void *frames[48];
    int const count = backtrace(frames, 48);

    if (foundation_case != NULL) {
        write(STDOUT_FILENO, "foundation: crashed in case ", 28);
        write(STDOUT_FILENO, foundation_case, strlen(foundation_case));
        write(STDOUT_FILENO, "\n", 1);
    }

    backtrace_symbols_fd(frames, count, STDOUT_FILENO);
    signal(number, SIG_DFL);
    raise(number);
}

int main(void)
{
    static const int crashes[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};

    for (size_t i = 0; i < sizeof(crashes) / sizeof(crashes[0]); i++)
        signal(crashes[i], on_crash);
    /* Each line is written when it ends: a failed check is in the log even if the program
       dies after it. */
    setvbuf(stdout, NULL, _IOLBF, 0);

    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    NSString *text = [NSString stringWithFormat:@"%@-%d-%.1f", @"value", 42, 2.5];
    CHECK([text isEqualToString:@"value-42-2.5"]);
    CHECK([text length] == 12);
    CHECK([text characterAtIndex:0] == 'v');
    CHECK([[text substringWithRange:NSMakeRange(0, 5)] isEqualToString:@"value"]);
    CHECK([text rangeOfString:@"42"].location == 6);
    CHECK([text hasPrefix:@"value"]);
    CHECK([text hasSuffix:@"2.5"]);
    /* Measured. */
    CHECK([@"hello" hash] == 17891280220473ULL);
    CHECK([@"" hash] == 0);

    unichar composed[] = {'e', 0x0301};
    NSString *combined = [NSString stringWithCharacters:composed length:2];
    CHECK([combined length] == 2);
    CHECK(![combined isEqualToString:@"é"]);

    NSMutableString *mutable = [[NSMutableString alloc] initWithString:@"abc"];
    [mutable appendString:@"def"];
    CHECK([mutable isEqualToString:@"abcdef"]);
    CHECK([[mutable copy] isEqualToString:@"abcdef"]);
    [mutable deleteCharactersInRange:NSMakeRange(1, 2)];
    CHECK([mutable isEqualToString:@"adef"]);
    CHECK(raises(NSRangeException, ^{
      (void)[mutable substringWithRange:NSMakeRange(4, 2)];
    }));
    [mutable release];

    unichar hello[] = {'h', 'e', 'l', 'l', 'o'};
    ProbeString *probe = [[ProbeString alloc] initWithCharacters:hello length:5];
    CHECK([probe isEqualToString:@"hello"]);
    CHECK([[probe description] length] == 5);
    CFStringRef cfProbe = CFStringCreateCopy(kCFAllocatorDefault, (CFStringRef)probe);
    CHECK(cfProbe != NULL && CFStringGetLength(cfProbe) == 5);
    CHECK(cfProbe != NULL && CFStringGetCharacterAtIndex(cfProbe, 1) == 'e');
    if (cfProbe != NULL) {
        CFRelease(cfProbe);
    }
    NSString *fromProbe = (NSString *)CFStringCreateWithFormat(kCFAllocatorDefault, NULL,
                                                               CFSTR("[%@]"), (CFStringRef)probe);
    CHECK([fromProbe isEqualToString:@"[hello]"]);
    [fromProbe release];

    NSNumber *fortyTwo = [NSNumber numberWithInt:42];
    CHECK([fortyTwo intValue] == 42);
    CHECK([fortyTwo isKindOfClass:[NSNumber class]]);
    CHECK([fortyTwo isKindOfClass:[NSValue class]]);
    CHECK([@"abc" isKindOfClass:[NSString class]]);
    /* Measured. */
    CHECK([fortyTwo hash] == 111486301962ULL);
    CHECK([[NSNumber numberWithInt:-1] hash] == 2654435761ULL);
    CHECK([[NSNumber numberWithDouble:2.5] hash] == 9223372044818083091ULL);
    CHECK([[NSNumber numberWithBool:YES] hash] == 2654435761ULL);
    CHECK([[NSNumber numberWithLongLong:1234567890123LL] hash] == 12007455878219252571ULL);
    CHECK([[fortyTwo stringValue] isEqualToString:@"42"]);
    NSNumber *big = @9223372036854775807LL;
    CHECK(strcmp([big objCType], "q") == 0);
    CHECK([big longLongValue] == 9223372036854775807LL);
    NSNumber *constantDouble = @2.5;
    CHECK([constantDouble doubleValue] == 2.5);

    NSRange range = NSMakeRange(2, 3);
    NSValue *value = [NSValue valueWithRange:range];
    /* Measured. */
    CHECK([[value description] isEqualToString:@"NSRange: {2, 3}"]);
    CHECK([value rangeValue].location == 2 && [value rangeValue].length == 3);
    CHECK(NSStringFromRange(range) != nil);

    NSError *error = [NSError errorWithDomain:NSCocoaErrorDomain code:4 userInfo:nil];
    CHECK([error code] == 4);
    CHECK([[error domain] isEqualToString:NSCocoaErrorDomain]);
    CHECK([[error localizedDescription] length] > 0);

    CHECK([NSNull null] == [NSNull null]);
    CHECK([[NSNull null] isKindOfClass:[NSNull class]]);

    CHECK(raises(NSInvalidArgumentException, ^{
      [NSException raise:NSInvalidArgumentException format:@"bad %d", 1];
    }));
    CHECK(raises(NSRangeException, ^{
      (void)[@"abc" characterAtIndex:3];
    }));

    /* Subclasses keep their objects: alloc/init, init and factories return the subclass. */
    CHECK(object_getClass(probe) == [ProbeString class]);
    ProbeString *probeInit = [[ProbeString alloc] init];
    CHECK(object_getClass(probeInit) == [ProbeString class]);
    [probeInit release];
    ProbeString *probeString = [ProbeString string];
    CHECK(object_getClass(probeString) == [ProbeString class]);
    ProbeString *probeWithChars = [ProbeString stringWithCharacters:hello length:5];
    CHECK(object_getClass(probeWithChars) == [ProbeString class]);
    CHECK([probeWithChars isEqualToString:@"hello"]);
    [probe release];

    ProbeMutableString *probeMutable = [[ProbeMutableString alloc] initWithCapacity:4];
    CHECK(object_getClass(probeMutable) == [ProbeMutableString class]);
    [probeMutable release];
    ProbeMutableString *probeMutableString = [ProbeMutableString string];
    CHECK(object_getClass(probeMutableString) == [ProbeMutableString class]);

    ProbeNumber *probeNumber = [[ProbeNumber alloc] initWithInt:9];
    CHECK(object_getClass(probeNumber) == [ProbeNumber class]);
    CHECK([probeNumber intValue] == 9);
    [probeNumber release];
    ProbeNumber *probeNumberFactory = (ProbeNumber *)[ProbeNumber numberWithInt:11];
    CHECK(object_getClass(probeNumberFactory) == [ProbeNumber class]);
    CHECK([probeNumberFactory intValue] == 11);
    ProbeNumber *probeNumberInit = [[ProbeNumber alloc] init];
    CHECK(object_getClass(probeNumberInit) == [ProbeNumber class]);
    [probeNumberInit release];

    NSRange probeRange = NSMakeRange(4, 5);
    ProbeValue *probeValue = [[ProbeValue alloc] initWithBytes:&probeRange
                                                      objCType:@encode(NSRange)];
    CHECK(object_getClass(probeValue) == [ProbeValue class]);
    CHECK([probeValue rangeValue].location == 4 && [probeValue rangeValue].length == 5);
    [probeValue release];
    ProbeValue *probeValueFactory = (ProbeValue *)[ProbeValue valueWithRange:probeRange];
    CHECK(object_getClass(probeValueFactory) == [ProbeValue class]);
    CHECK([probeValueFactory rangeValue].location == 4);
    ProbeValue *probeValueInit = [[ProbeValue alloc] init];
    CHECK(object_getClass(probeValueInit) == [ProbeValue class]);
    [probeValueInit release];

    /* Init ownership: the caller owns the result. Long and non-ASCII strings are not
       tagged pointers, so an extra autorelease shows up when the pool drains. */
    unichar longText[] = {'h',    0x00E9, 'l', 'l', 'o', ' ',    'w',
                          0x00F6, 'r',    'l', 'd', ' ', 0x4E2D, 0x6587};
    NSUInteger longLength = sizeof(longText) / sizeof(longText[0]);
    const char *utf8Text = "héllo wörld 中文";
    NSAutoreleasePool *inner = [[NSAutoreleasePool alloc] init];
    NSString *ownedChars = [[NSString alloc] initWithCharacters:longText length:longLength];
    CHECK([ownedChars isEqualToString:@"héllo wörld 中文"]);
    CHECK(object_getClass(ownedChars) != [NSString class]);
    [ownedChars release];
    [inner drain];

    inner = [[NSAutoreleasePool alloc] init];
    NSString *ownedCString = [[NSString alloc] initWithCString:utf8Text
                                                      encoding:NSUTF8StringEncoding];
    CHECK([ownedCString isEqualToString:@"héllo wörld 中文"]);
    [ownedCString release];
    [inner drain];

    inner = [[NSAutoreleasePool alloc] init];
    NSString *ownedBytes = [[NSString alloc] initWithBytes:utf8Text
                                                    length:strlen(utf8Text)
                                                  encoding:NSUTF8StringEncoding];
    CHECK([ownedBytes isEqualToString:@"héllo wörld 中文"]);
    [ownedBytes release];
    [inner drain];

    inner = [[NSAutoreleasePool alloc] init];
    NSString *ownedFormat = [[NSString alloc] initWithFormat:@"%@-%d", @"héllo wörld", 42];
    CHECK([ownedFormat isEqualToString:@"héllo wörld-42"]);
    [ownedFormat release];
    [inner drain];

    inner = [[NSAutoreleasePool alloc] init];
    NSString *ownedString = [[NSString alloc] initWithString:@"héllo wörld"];
    CHECK([ownedString isEqualToString:@"héllo wörld"]);
    [ownedString release];
    [inner drain];

    inner = [[NSAutoreleasePool alloc] init];
    NSString *ownedEmpty = [[NSString alloc] init];
    CHECK([ownedEmpty length] == 0);
    CHECK(object_getClass(ownedEmpty) != [NSString class]);
    [ownedEmpty release];
    [inner drain];

    inner = [[NSAutoreleasePool alloc] init];
    NSMutableString *ownedMutable = [[NSMutableString alloc] initWithString:@"héllo wörld"];
    [ownedMutable appendString:@" 中文"];
    CHECK([ownedMutable isEqualToString:@"héllo wörld 中文"]);
    CHECK(object_getClass(ownedMutable) != [NSMutableString class]);
    [ownedMutable release];
    [inner drain];

    inner = [[NSAutoreleasePool alloc] init];
    NSMutableString *ownedCapacity = [[NSMutableString alloc] initWithCapacity:16];
    [ownedCapacity appendString:@"héllo wörld 中文"];
    CHECK([ownedCapacity isEqualToString:@"héllo wörld 中文"]);
    [ownedCapacity release];
    [inner drain];

    inner = [[NSAutoreleasePool alloc] init];
    NSMutableString *ownedMutableEmpty = [[NSMutableString alloc] init];
    [ownedMutableEmpty appendString:@"héllo wörld 中文"];
    CHECK([ownedMutableEmpty isEqualToString:@"héllo wörld 中文"]);
    [ownedMutableEmpty release];
    [inner drain];

    inner = [[NSAutoreleasePool alloc] init];
    NSMutableString *ownedMutableFormat =
        [[NSMutableString alloc] initWithFormat:@"%@-%d", @"héllo", 7];
    CHECK([ownedMutableFormat isEqualToString:@"héllo-7"]);
    [ownedMutableFormat release];
    [inner drain];

    inner = [[NSAutoreleasePool alloc] init];
    NSNumber *ownedNumber = [[NSNumber alloc] initWithLongLong:1234567890123456789LL];
    CHECK([ownedNumber longLongValue] == 1234567890123456789LL);
    CHECK(object_getClass(ownedNumber) != [NSNumber class]);
    [ownedNumber release];
    [inner drain];

    inner = [[NSAutoreleasePool alloc] init];
    NSNumber *ownedTagged = [[NSNumber alloc] initWithInt:7];
    CHECK([ownedTagged intValue] == 7);
    [ownedTagged release];
    [inner drain];

    inner = [[NSAutoreleasePool alloc] init];
    NSValue *ownedValue = [[NSValue alloc] initWithBytes:&probeRange objCType:@encode(NSRange)];
    CHECK([ownedValue rangeValue].location == 4);
    CHECK(object_getClass(ownedValue) != [NSValue class]);
    [ownedValue release];
    [inner drain];

    /* Literal search: kCFCompareNonliteral is set only when NSLiteralSearch is absent. */
    unichar precomposed[] = {0x00E9};
    NSString *composedString = [NSString stringWithCharacters:precomposed length:1];
    NSString *decomposedString = [NSString stringWithCharacters:composed length:2];
    CHECK([composedString length] == 1);
    CHECK([decomposedString length] == 2);
    CHECK([composedString rangeOfString:decomposedString options:NSLiteralSearch].location ==
          NSNotFound);
    CHECK([composedString rangeOfString:decomposedString options:0].location == 0);
    CHECK([decomposedString rangeOfString:composedString options:NSLiteralSearch].location ==
          NSNotFound);
    CHECK([decomposedString rangeOfString:composedString options:0].location == 0);

    /* Bridge with Foundation linked: CF classes take Foundation's cluster classes as
       superclass, as on macOS (probe `cluster kind=nsmutablestring class=__NSCFString`). */
    /* Measured: a mutable string is an __NSCFString. Assumed: the superclass of __NSCFBoolean. */
    CHECK(objc_getClass("__NSCFString") != Nil);
    CHECK([NSMutableString class] != Nil);
    CHECK(class_getSuperclass([NSMutableString class]) == [NSString class]);
    CHECK(class_getSuperclass(objc_getClass("__NSCFString")) == [NSMutableString class]);
    CHECK(class_getSuperclass(objc_getClass("__NSCFConstantString")) ==
          objc_getClass("__NSCFString"));
    CHECK(class_getSuperclass(objc_getClass("NSTaggedPointerString")) == [NSString class]);
    CHECK(class_getSuperclass(objc_getClass("__NSCFNumber")) == [NSNumber class]);
    CHECK(class_getSuperclass(objc_getClass("__NSCFBoolean")) == objc_getClass("__NSCFNumber"));
    CFStringRef cfBridged =
        CFStringCreateWithCString(kCFAllocatorDefault, "bridged string", kCFStringEncodingUTF8);
    CHECK(cfBridged != NULL);
    CHECK([(id)cfBridged isKindOfClass:[NSString class]]);
    CHECK([(id)cfBridged isKindOfClass:[NSMutableString class]]);
    if (cfBridged != NULL) {
        CFRelease(cfBridged);
    }
    CFMutableStringRef cfMutable = CFStringCreateMutable(kCFAllocatorDefault, 0);
    CHECK(cfMutable != NULL);
    CHECK(object_getClass((id)cfMutable) == objc_getClass("__NSCFString"));
    CHECK([(id)cfMutable isKindOfClass:[NSMutableString class]]);
    CHECK([(id)cfMutable isKindOfClass:[NSString class]]);
    if (cfMutable != NULL) {
        [(NSMutableString *)cfMutable appendString:@"abcd"];
        CHECK([(NSMutableString *)cfMutable isEqualToString:@"abcd"]);
        CFRelease(cfMutable);
    }
    int numberValue = 7;
    CFNumberRef cfNumber = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &numberValue);
    CHECK(cfNumber != NULL);
    CHECK([(id)cfNumber isKindOfClass:[NSNumber class]]);
    CHECK([(id)cfNumber isKindOfClass:[NSValue class]]);
    if (cfNumber != NULL) {
        CFRelease(cfNumber);
    }
    CHECK([(id)kCFBooleanTrue isKindOfClass:[NSNumber class]]);
    CHECK([@"literal" isKindOfClass:[NSString class]]);

    /* Deterministic fuzz of UTF-8 decoding and integer format conversion. */
    uint32_t seed = 0x12345678u;
    static const char *const tokens[] = {"abc ", "%%", "%d", "%5d", "%-3d", "%+d", "-", " "};
    for (int iteration = 0; iteration < 512; iteration++) {
        unsigned char bytes[32];
        seed = seed * 1664525u + 1013904223u;
        NSUInteger length = (NSUInteger)((seed >> 8) % (sizeof(bytes) + 1));
        for (NSUInteger index = 0; index < length; index++) {
            seed = seed * 1664525u + 1013904223u;
            bytes[index] = (unsigned char)(seed >> 24);
        }
        NSString *decoded = [[[NSString alloc] initWithBytes:bytes
                                                      length:length
                                                    encoding:NSUTF8StringEncoding] autorelease];
        if (decoded != nil) {
            CHECK([decoded length] <= length);
        }
        NSMutableString *format = [NSMutableString string];
        int conversions = 0;
        for (int part = 0; part < 4; part++) {
            seed = seed * 1664525u + 1013904223u;
            const char *token = tokens[(seed >> 16) % 8];
            if (token[1] != '%' && token[0] == '%') {
                if (conversions == 4) {
                    continue;
                }
                conversions++;
            }
            [format appendString:[NSString stringWithUTF8String:token]];
        }
        NSString *formatted = [NSString stringWithFormat:format, 7, 0, -3, 42];
        CHECK([formatted isKindOfClass:[NSString class]]);
    }

    struct tally (*const parts[])(void) = {
        string_checks,       string_bridge_checks, number_checks,    value_checks,
        error_checks,        uuid_checks,          decimal_checks,   transform_checks,
        f1d_checks,          invocation_checks,    signature_checks, undo_checks,
        notification_checks, kvc_checks,           kvc_arc_checks};
    static const char *const names[] = {"string",       "string-bridge", "number",    "value",
                                        "error",        "uuid",          "decimal",   "transform",
                                        "f1d",          "invocation",    "signature", "undo",
                                        "notification", "kvc",           "kvc-arc"};
    _Static_assert(sizeof(names) / sizeof(names[0]) == sizeof(parts) / sizeof(parts[0]),
                   "a name for each part");
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        /* Said before the part runs and written at once, so that the log names the part a
           crash or a hang is in. */
        printf("foundation: part %s\n", names[i]);
        fflush(stdout);
        struct tally const part = parts[i]();

        checks += part.checks;
        failures += part.failures;
    }

    hot_path_times();
    [pool drain];

    return finish("foundation");
}
