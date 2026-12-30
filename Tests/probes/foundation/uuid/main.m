// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <malloc/malloc.h>
#import <objc/runtime.h>
#include <sys/wait.h>
#include <uuid/uuid.h>

#include "../../probe.h"

static id nothing;
static const unsigned char *no_bytes;
static uuid_t const ordinary = {0xe6, 0x21, 0xe1, 0xf8, 0xc3, 0x6c, 0x49, 0x5a,
                                0x93, 0xfc, 0x0c, 0x24, 0x7a, 0x3e, 0x6e, 0x5f};

static const char *text_of(NSString *string)
{
    const char *const text = [string UTF8String];

    return text != NULL ? text : "(null)";
}

static NSString *without_addresses(NSString *text)
{
    return [text stringByReplacingOccurrencesOfString:@"0x[0-9a-f]{6,}"
                                           withString:@"0xADDRESS"
                                              options:NSRegularExpressionSearch
                                                range:NSMakeRange(0, [text length])];
}

static void attempt(const char *check, const char *name, NSString * (^body)(void))
{
    @autoreleasepool {
        @try {
            probe_note(check, "case=%s value=%s", name, text_of(without_addresses(body())));
        }
        @catch (NSException *exception) {
            probe_note(check, "case=%s raised=%s reason=%s", name, text_of([exception name]),
                       text_of(without_addresses([exception reason])));
        }
    }
}

static void child(const char *check, const char *name, NSString * (^body)(void))
{
    int status = 0;
    pid_t process;

    fflush(stdout);
    process = fork();
    must(process >= 0, "fork");
    if (process == 0) {
        quiet_signals();
        alarm(10);
        attempt(check, name, body);
        _exit(0);
    }
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (signal_of(status) != 0)
        probe_note(check, "case=%s signal=%d", name, signal_of(status));
}

static const char *image_of(Class class)
{
    const char *const path = class != Nil ? class_getImageName(class) : NULL;
    const char *const slash = path != NULL ? strrchr(path, '/') : NULL;

    return slash != NULL ? slash + 1 : "-";
}

static void describe_class(const char *name, Class class)
{
    if (class == Nil) {
        probe_note("class", "case=%s found=no", name);
        return;
    }
    probe_note("class", "case=%s name=%s superclass=%s image=%s size=%zu", name,
               class_getName(class),
               class_getSuperclass(class) != Nil ? class_getName(class_getSuperclass(class)) : "-",
               image_of(class), class_getInstanceSize(class));
}

static int by_name(const void *one, const void *two)
{
    return strcmp(*(const char *const *)one, *(const char *const *)two);
}

static void list_methods(const char *kind, Class class)
{
    unsigned count = 0;
    Method *const methods = class_copyMethodList(class, &count);
    const char **const names = calloc(count + 1, sizeof(*names));

    must(names != NULL, "calloc");
    for (unsigned i = 0; i < count; i++)
        names[i] = sel_getName(method_getName(methods[i]));
    qsort(names, count, sizeof(*names), by_name);
    for (unsigned i = 0; i < count; i++) {
        if (names[i][0] != '_')
            probe_note("method", "class=%s kind=%s name=%s", class_getName(class), kind, names[i]);
    }
    free(names);
    free(methods);
}

static NSUUID *from_bytes(const unsigned char *bytes)
{
    return [[NSUUID alloc] initWithUUIDBytes:bytes];
}

@interface PlainChild : NSUUID
@end
@implementation PlainChild
@end

@interface BytesChild : NSUUID
@end
@implementation BytesChild
- (void)getUUIDBytes:(uuid_t)uuid
{
    memcpy(uuid, ordinary, sizeof(uuid_t));
}
@end

@interface StringChild : NSUUID
@end
@implementation StringChild
- (NSString *)UUIDString
{
    return @"00000000-0000-0000-0000-000000000001";
}
@end

static NSString *named(id object)
{
    return [NSString stringWithFormat:@"%s", object != nil ? object_getClassName(object) : "nil"];
}

static NSString *bytes_of(NSUUID *uuid)
{
    uuid_t bytes;
    NSMutableString *const text = [NSMutableString string];

    memset(bytes, 0xaa, sizeof(bytes));
    [uuid getUUIDBytes:bytes];
    for (size_t i = 0; i < sizeof(bytes); i++)
        [text appendFormat:@"%02x", bytes[i]];
    return text;
}

static void probe_classes(void)
{
    NSUUID *const made = [[NSUUID alloc] init];
    NSUUID *const fixed = from_bytes(ordinary);

    describe_class("NSUUID", [NSUUID class]);
    describe_class("+alloc", object_getClass([NSUUID alloc]));
    describe_class("-init", object_getClass(made));
    describe_class("+UUID", object_getClass([NSUUID UUID]));
    describe_class("-initWithUUIDBytes:", object_getClass(fixed));
    describe_class("-initWithUUIDString:",
                   object_getClass([[NSUUID alloc] initWithUUIDString:[fixed UUIDString]]));
    describe_class("__NSConcreteUUID", objc_lookUpClass("__NSConcreteUUID"));
    describe_class("_NSUUIDBridge", objc_lookUpClass("_NSUUIDBridge"));
    probe_note("class", "case=alloc-identity same=%d", [NSUUID alloc] == [NSUUID alloc]);
    probe_note("class", "case=allocated-bytes size=%zu", malloc_size((__bridge const void *)fixed));
    for (Class class = object_getClass(fixed); class != Nil && class != [NSObject class];
         class = class_getSuperclass(class)) {
        list_methods("instance", class);
        list_methods("class", object_getClass(class));
    }
    probe_note("protocol", "copying=%d coding=%d secure=%d supports-secure=%d",
               [fixed conformsToProtocol:@protocol(NSCopying)],
               [fixed conformsToProtocol:@protocol(NSCoding)],
               [fixed conformsToProtocol:@protocol(NSSecureCoding)], [NSUUID supportsSecureCoding]);
    probe_note("protocol", "class-for-coder=%s class-for-keyed-archiver=%s",
               class_getName([fixed classForCoder]),
               [fixed classForKeyedArchiver] != Nil ? class_getName([fixed classForKeyedArchiver])
                                                    : "nil");
}

static void probe_random(void)
{
    int version = 1, variant = 1, seen[16] = {0};
    int distinct = 1;
    uuid_t before = {0};

    for (int i = 0; i < 2000; i++) {
        @autoreleasepool {
            uuid_t bytes;

            [(i % 2 == 0 ? [NSUUID UUID] : [[NSUUID alloc] init]) getUUIDBytes:bytes];
            version &= (bytes[6] >> 4) == 4;
            variant &= (bytes[8] >> 6) == 2;
            seen[bytes[8] >> 4] = 1;
            distinct &= memcmp(before, bytes, sizeof(bytes)) != 0;
            memcpy(before, bytes, sizeof(bytes));
        }
    }
    probe_note("random",
               "version4=%d variant10=%d nibble8=%d nibble9=%d nibblea=%d nibbleb=%d "
               "distinct=%d",
               version, variant, seen[8], seen[9], seen[10], seen[11], distinct);
}

static void parse(const char *name, NSString *text)
{
    child("parse", name, ^{
      NSUUID *const uuid = [[NSUUID alloc] initWithUUIDString:text];
      return uuid != nil ? [uuid UUIDString] : @"nil";
    });
}

static void probe_parse(void)
{
    parse("upper", @"E621E1F8-C36C-495A-93FC-0C247A3E6E5F");
    parse("lower", @"e621e1f8-c36c-495a-93fc-0c247a3e6e5f");
    parse("mixed", @"e621E1f8-C36c-495a-93FC-0c247A3e6E5f");
    parse("zero", @"00000000-0000-0000-0000-000000000000");
    parse("ones", @"FFFFFFFF-FFFF-FFFF-FFFF-FFFFFFFFFFFF");
    parse("version1", @"E621E1F8-C36C-195A-13FC-0C247A3E6E5F");
    parse("braces", @"{E621E1F8-C36C-495A-93FC-0C247A3E6E5F}");
    parse("urn", @"urn:uuid:E621E1F8-C36C-495A-93FC-0C247A3E6E5F");
    parse("space-before", @" E621E1F8-C36C-495A-93FC-0C247A3E6E5F");
    parse("space-after", @"E621E1F8-C36C-495A-93FC-0C247A3E6E5F ");
    parse("newline-after", @"E621E1F8-C36C-495A-93FC-0C247A3E6E5F\n");
    parse("space-inside", @"E621E1F8-C36C-495A-93FC-0C247A3E 6E5");
    parse("short-by-one", @"E621E1F8-C36C-495A-93FC-0C247A3E6E5");
    parse("long-by-one", @"E621E1F8-C36C-495A-93FC-0C247A3E6E5F0");
    parse("long-by-many", @"E621E1F8-C36C-495A-93FC-0C247A3E6E5F-E621E1F8-C36C-495A-93FC");
    parse("no-hyphens", @"E621E1F8C36C495A93FC0C247A3E6E5F");
    parse("one-hyphen-missing", @"E621E1F8C36C-495A-93FC-0C247A3E6E5F");
    parse("hyphens-moved", @"E621E1F-8C36C-495A-93FC-0C247A3E6E5F");
    parse("underscores", @"E621E1F8_C36C_495A_93FC_0C247A3E6E5F");
    parse("minus-signs", @"E621E1F8\u2212C36C\u2212495A\u221293FC\u22120C247A3E6E5F");
    parse("not-hex-first", @"G621E1F8-C36C-495A-93FC-0C247A3E6E5F");
    parse("not-hex-last", @"E621E1F8-C36C-495A-93FC-0C247A3E6E5G");
    parse("sign", @"+621E1F8-C36C-495A-93FC-0C247A3E6E5F");
    parse("0x", @"0x21E1F8-C36C-495A-93FC-0C247A3E6E5F");
    parse("arabic-digit", @"\u066621E1F8-C36C-495A-93FC-0C247A3E6E5F");
    parse("fullwidth-digit", @"\uff1621E1F8-C36C-495A-93FC-0C247A3E6E5F");
    parse("empty", @"");
    parse("nul-inside",
          [NSString stringWithFormat:@"E621E1F8-C36C-495A-93FC-0C247A3E%CE5F", (unichar)0]);
    parse("nul-after",
          [NSString stringWithFormat:@"E621E1F8-C36C-495A-93FC-0C247A3E6E5F%C", (unichar)0]);
    parse("nul-after-and-more",
          [NSString stringWithFormat:@"E621E1F8-C36C-495A-93FC-0C247A3E6E5F%Cxyz", (unichar)0]);
    parse("nil", nothing);
    parse("number", (NSString *)(id) @5);
    parse("mutable-string",
          [NSMutableString stringWithString:@"E621E1F8-C36C-495A-93FC-0C247A3E6E5F"]);
}

static void probe_bytes(void)
{
    child("bytes", "ordinary", ^{
      return bytes_of(from_bytes(ordinary));
    });
    child("bytes", "null", ^{
      return bytes_of(from_bytes(no_bytes));
    });
    child("bytes", "null-equals-zero", ^{
      uuid_t const zero = {0};
      return [NSString stringWithFormat:@"%d", [from_bytes(no_bytes) isEqual:from_bytes(zero)]];
    });
    child("bytes", "get-into-null", ^{
      unsigned char *const nowhere = (unsigned char *)no_bytes;
      [from_bytes(ordinary) getUUIDBytes:nowhere];
      return @"returned";
    });
}

static void probe_text(void)
{
    NSUUID *const uuid = from_bytes(ordinary);

    probe_note("text", "string=%s", text_of([uuid UUIDString]));
    probe_note("text", "string-class=%s", object_getClassName([uuid UUIDString]));
    probe_note("text", "description=%s", text_of([uuid description]));
    probe_note("text", "debug-description=%s", text_of(without_addresses([uuid debugDescription])));
    probe_note("text", "format=%s", text_of([NSString stringWithFormat:@"%@", uuid]));
}

static void hash_line(const char *name, const unsigned char *bytes)
{
    NSUUID *const uuid = from_bytes(bytes);
    NSData *const data = [NSData dataWithBytes:bytes length:16];

    probe_note("hash", "case=%s hash=%016lx cfhash-same=%d data-hash=%016lx", name,
               (unsigned long)[uuid hash], CFHash((__bridge CFTypeRef)uuid) == [uuid hash],
               (unsigned long)[data hash]);
}

static void probe_hash(void)
{
    uuid_t bytes = {0};
    char name[32];

    hash_line("zero", bytes);
    hash_line("ordinary", ordinary);
    memset(bytes, 0xff, sizeof(bytes));
    hash_line("ones", bytes);
    for (unsigned i = 0; i < sizeof(bytes); i++)
        bytes[i] = (unsigned char)i;
    hash_line("counting", bytes);
    for (unsigned i = 0; i < sizeof(bytes); i++) {
        memset(bytes, 0, sizeof(bytes));
        bytes[i] = 1;
        snprintf(name, sizeof(name), "byte%u=01", i);
        hash_line(name, bytes);
        bytes[i] = 0x80;
        snprintf(name, sizeof(name), "byte%u=80", i);
        hash_line(name, bytes);
    }
}

static void probe_equal(void)
{
    NSUUID *const one = from_bytes(ordinary);
    NSUUID *const two = [[NSUUID alloc] initWithUUIDString:@"e621e1f8-c36c-495a-93fc-0c247a3e6e5f"];
    uuid_t other_bytes;
    CFUUIDRef const cf = CFUUIDCreateFromString(NULL, (__bridge CFStringRef)[one UUIDString]);

    memcpy(other_bytes, ordinary, sizeof(other_bytes));
    other_bytes[15] ^= 1;
    probe_note("equal", "same-object=%d same-bytes=%d other=%d nil=%d string=%d number=%d",
               [one isEqual:one], [one isEqual:two], [one isEqual:from_bytes(other_bytes)],
               [one isEqual:nothing], [one isEqual:[one UUIDString]], [one isEqual:@5]);
    probe_note("equal", "pointer-same=%d hash-same=%d", one == two, [one hash] == [two hash]);
    probe_note("equal", "to-cfuuid=%d from-cfuuid=%d cfequal=%d", [one isEqual:(__bridge id)cf],
               [(__bridge id)cf isEqual:one], CFEqual((__bridge CFTypeRef)one, cf));
    probe_note("equal", "cfuuid-class=%s uuid-typeid-is-cfuuid=%d uuid-typeid-of-nsobject=%d",
               object_getClassName((__bridge id)cf),
               CFGetTypeID((__bridge CFTypeRef)one) == CFUUIDGetTypeID(),
               CFGetTypeID((__bridge CFTypeRef)one) ==
                   CFGetTypeID((__bridge CFTypeRef)[[NSObject alloc] init]));
    probe_note("equal", "cfuuid-responds-to-uuidstring=%d cfuuid-is-kind-of-nsuuid=%d",
               [(__bridge id)cf respondsToSelector:@selector(UUIDString)],
               [(__bridge id)cf isKindOfClass:[NSUUID class]]);
    child("equal", "bytes-child", ^{
      NSUUID *const subclass = [[BytesChild alloc] init];
      return [NSString
          stringWithFormat:@"to=%d from=%d", [one isEqual:subclass], [subclass isEqual:one]];
    });
    child("equal", "plain-child", ^{
      NSUUID *const subclass = [[PlainChild alloc] init];
      return [NSString
          stringWithFormat:@"to=%d from=%d", [one isEqual:subclass], [subclass isEqual:one]];
    });
    child("copy", "identity", ^{
      return [NSString stringWithFormat:@"%d", [one copy] == one];
    });
    child("copy", "plain-child", ^{
      NSUUID *const subclass = [[PlainChild alloc] init];
      return [NSString stringWithFormat:@"%d", [subclass copy] == subclass];
    });
    child("copy", "plain-child-gives", ^{
      NSUUID *const copy = [[[PlainChild alloc] init] copy];
      return [NSString stringWithFormat:@"%@ %@", named(copy), bytes_of(copy)];
    });
    child("copy", "bytes-child-gives", ^{
      NSUUID *const copy = [[[BytesChild alloc] init] copy];
      return [NSString stringWithFormat:@"%@ %@", named(copy), bytes_of(copy)];
    });
    CFRelease(cf);
}

static void probe_compare(void)
{
    static const struct {
        const char *name;
        uuid_t bytes;
    } rows[] = {
        {"zero", {0}},
        {"last-01", {[15] = 1}},
        {"last-80", {[15] = 0x80}},
        {"byte7-01", {[7] = 1}},
        {"byte8-01", {[8] = 1}},
        {"first-01", {1}},
        {"first-7f", {0x7f}},
        {"first-80", {0x80}},
        {"first-ff", {0xff}},
        {"first-01-last-ff", {[0] = 1, [15] = 0xff}},
        {"second-01", {0, 1}},
        {"byte3-01", {[3] = 1}},
    };
    size_t const count = sizeof(rows) / sizeof(rows[0]);

    for (size_t i = 0; i < count; i++) {
        char line[128] = "";

        for (size_t j = 0; j < count; j++) {
            size_t const used = strlen(line);
            snprintf(line + used, sizeof(line) - used, "%s%ld", j != 0 ? "," : "",
                     (long)[from_bytes(rows[i].bytes) compare:from_bytes(rows[j].bytes)]);
        }
        probe_note("compare", "one=%s with-each-in-order=%s", rows[i].name, line);
    }
    child("compare", "nil", ^{
      return [NSString stringWithFormat:@"%ld", (long)[from_bytes(ordinary) compare:nothing]];
    });
    child("compare", "string", ^{
      NSUUID *const wrong = (NSUUID *)(id) @"E621E1F8-C36C-495A-93FC-0C247A3E6E5F";
      return [NSString stringWithFormat:@"%ld", (long)[from_bytes(ordinary) compare:wrong]];
    });
    child("compare", "bytes-child", ^{
      NSUUID *const subclass = [[BytesChild alloc] init];
      uuid_t const zero = {0};
      return [NSString stringWithFormat:@"same=%ld zero=%ld reverse=%ld",
                                        (long)[from_bytes(ordinary) compare:subclass],
                                        (long)[from_bytes(zero) compare:subclass],
                                        (long)[subclass compare:from_bytes(zero)]];
    });
}

static void probe_subclasses(void)
{
    child("subclass", "alloc-class", ^{
      return named([PlainChild alloc]);
    });
    child("subclass", "init-class", ^{
      return named([[PlainChild alloc] init]);
    });
    child("subclass", "init-bytes", ^{
      return bytes_of([[PlainChild alloc] init]);
    });
    child("subclass", "UUID-class", ^{
      return named([PlainChild UUID]);
    });
    child("subclass", "init-string", ^{
      return [NSString stringWithFormat:@"<%@>", [[[PlainChild alloc] init] UUIDString]];
    });
    child("subclass", "with-bytes", ^{
      return named([[PlainChild alloc] initWithUUIDBytes:ordinary]);
    });
    child("subclass", "with-string", ^{
      return named([[PlainChild alloc] initWithUUIDString:@"E621E1F8-C36C-495A-93FC-0C247A3E6E5F"]);
    });
    child("subclass", "with-bad-string", ^{
      return named([[PlainChild alloc] initWithUUIDString:@"no"]);
    });
    child("subclass", "bytes-only-string", ^{
      return [NSString stringWithFormat:@"<%@>", [[[BytesChild alloc] init] UUIDString]];
    });
    child("subclass", "bytes-only-description", ^{
      return [[[BytesChild alloc] init] description];
    });
    child("subclass", "bytes-only-hash", ^{
      return [NSString
          stringWithFormat:@"%d", [[[BytesChild alloc] init] hash] == [from_bytes(ordinary) hash]];
    });
    child("subclass", "string-only-description", ^{
      return [[[StringChild alloc] init] description];
    });
    child("subclass", "string-only-bytes", ^{
      return bytes_of([[StringChild alloc] init]);
    });
    child("subclass", "string-only-hash", ^{
      return [NSString stringWithFormat:@"%lx", (unsigned long)[[[StringChild alloc] init] hash]];
    });
    child("subclass", "instance-size", ^{
      return [NSString stringWithFormat:@"%zu", class_getInstanceSize([PlainChild class])];
    });
}

static void allow_classes_to_initialize_after_fork(char **argv)
{
    static const char *const setting = "OBJC_DISABLE_INITIALIZE_FORK_SAFETY";

    if (getenv(setting) != NULL)
        return;
    must(setenv(setting, "YES", 1) == 0, "setenv");
    execv(argv[0], argv);
    must(0, "execv");
}

int main(int argc, char **argv)
{
    allow_classes_to_initialize_after_fork(argv);
    probe_enter(argc, argv);
    @autoreleasepool {
        probe_classes();
        probe_random();
        probe_parse();
        probe_bytes();
        probe_text();
        probe_hash();
        probe_equal();
        probe_compare();
        probe_subclasses();
    }
    return 0;
}
