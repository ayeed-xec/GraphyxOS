/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "foundation.h"

#include <pthread.h>

@interface PlainUUID : NSUUID
@end
@implementation PlainUUID
@end

@interface FixedUUID : NSUUID
@end
@implementation FixedUUID
- (void)getUUIDBytes:(uuid_t _Nonnull)uuid
{
    memset(uuid, 0xAB, sizeof(uuid_t));
}
@end

static NSString *const sample = @"E621E1F8-C36C-495A-93FC-0C247A3E6E5F";
static uuid_t const sampleBytes = {0xE6, 0x21, 0xE1, 0xF8, 0xC3, 0x6C, 0x49, 0x5A,
                                   0x93, 0xFC, 0x0C, 0x24, 0x7A, 0x3E, 0x6E, 0x5F};

static NSUUID *uuid(NSString *text)
{
    return [[[NSUUID alloc] initWithUUIDString:text] autorelease];
}

static NSUUID *with_bytes(const unsigned char *bytes)
{
    return [[[NSUUID alloc] initWithUUIDBytes:bytes] autorelease];
}

static void parsing(void)
{
    static const char *const wrong[] = {
        "",
        "E621E1F8-C36C-495A-93FC-0C247A3E6E5",
        "E621E1F8-C36C-495A-93FC-0C247A3E6E5F0",
        "{E621E1F8-C36C-495A-93FC-0C247A3E6E5F}",
        " E621E1F8-C36C-495A-93FC-0C247A3E6E5F",
        "E621E1F8-C36C-495A-93FC-0C247A3E6E5F ",
        "E621E1F8C36C495A93FC0C247A3E6E5F",
        "E621E1F-8C36C-495A-93FC-0C247A3E6E5F",
        "E621E1F8_C36C_495A_93FC_0C247A3E6E5F",
        "G621E1F8-C36C-495A-93FC-0C247A3E6E5F",
        "E621E1F8-C36C-495A-93FC-0C247A3E6E5G",
        "+621E1F8-C36C-495A-93FC-0C247A3E6E5F",
        "0x21E1F8-C36C-495A-93FC-0C247A3E6E5F",
    };
    unichar units[40] = {0};
    uuid_t bytes;

    CHECK([[uuid(sample) UUIDString] isEqualToString:sample]);
    CHECK([[uuid(@"e621e1f8-c36c-495a-93fc-0c247a3e6e5f") UUIDString] isEqualToString:sample]);
    CHECK([[uuid(@"e621E1F8-c36C-495a-93Fc-0c247A3e6e5f") UUIDString] isEqualToString:sample]);
    [uuid(sample) getUUIDBytes:bytes];
    CHECK(memcmp(bytes, sampleBytes, sizeof(bytes)) == 0);
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++)
        CHECK(uuid([NSString stringWithUTF8String:wrong[i]]) == nil);
    CHECK(uuid(nil) == nil);

    [sample getCharacters:units range:NSMakeRange(0, 36)];
    CHECK([uuid([NSString stringWithCharacters:units length:37]) isEqual:uuid(sample)]);
    units[37] = 'x';
    CHECK([uuid([NSString stringWithCharacters:units length:38]) isEqual:uuid(sample)]);
    units[5] = 0;
    CHECK(uuid([NSString stringWithCharacters:units length:36]) == nil);
    units[5] = 0xFF11;
    CHECK(uuid([NSString stringWithCharacters:units length:36]) == nil);
    units[5] = 0x0130;
    CHECK(uuid([NSString stringWithCharacters:units length:36]) == nil);
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)uuid((NSString *)@5);
    }));
}

static void values(void)
{
    static uuid_t const zero, high = {0x80}, last = {[15] = 1};
    NSUUID *const one = with_bytes(sampleBytes), *const other = uuid(sample);
    NSUUID *const empty = with_bytes(NULL);

    CHECK(one != other && [one isEqual:other] && [one hash] == [other hash]);
    CHECK([one compare:other] == NSOrderedSame);
    CHECK([one hash] == 0x845610F && [empty hash] == 0);
    CHECK([[empty UUIDString] isEqualToString:@"00000000-0000-0000-0000-000000000000"]);
    CHECK([empty isEqual:with_bytes(zero)]);
    CHECK([empty compare:with_bytes(last)] == NSOrderedAscending);
    CHECK([with_bytes(high) compare:with_bytes(last)] == NSOrderedDescending);
    CHECK([one compare:(NSUUID *)nil] == NSOrderedDescending);
    CHECK([empty compare:(NSUUID *)nil] == NSOrderedSame);
    CHECK(![one isEqual:nil] && ![one isEqual:sample] && ![one isEqual:empty]);
    CHECK([one isKindOfClass:[NSUUID class]] && object_getClass(one) != [NSUUID class]);
    CHECK([one conformsToProtocol:@protocol(NSCopying)]);
    CHECK([[one copy] autorelease] == one);
    CHECK([[one description] isEqualToString:sample]);
    CHECK([[NSString stringWithFormat:@"%@", one] isEqualToString:sample]);
    CHECK([[one debugDescription] hasPrefix:@"<__NSConcreteUUID 0x"]);
    CHECK([[one debugDescription] hasSuffix:[@"> " stringByAppendingString:sample]]);
}

static void subclasses(void)
{
    PlainUUID *const plain = [[[PlainUUID alloc] init] autorelease];
    FixedUUID *const fixed = [[[FixedUUID alloc] init] autorelease];
    uuid_t bytes;

    memset(bytes, 1, sizeof(bytes));
    [plain getUUIDBytes:bytes];
    CHECK([with_bytes(bytes) isEqual:with_bytes(NULL)]);
    CHECK(object_getClass(plain) == [PlainUUID class]);
    CHECK(object_getClass([PlainUUID UUID]) == [PlainUUID class]);
    CHECK([[plain UUIDString] isEqualToString:@""]);
    CHECK([[[PlainUUID alloc] initWithUUIDString:sample] autorelease] == nil);
    CHECK([[[PlainUUID alloc] initWithUUIDBytes:sampleBytes] autorelease] == nil);
    CHECK([[plain copy] autorelease] == nil);
    memset(bytes, 0xAB, sizeof(bytes));
    CHECK([fixed isEqual:with_bytes(bytes)] && [with_bytes(bytes) isEqual:fixed]);
    CHECK([fixed hash] == [with_bytes(bytes) hash]);
    CHECK([fixed compare:with_bytes(bytes)] == NSOrderedSame);
}

enum { THREADS = 8, EACH = 500 };

static void *make_many(void *results)
{
    NSUUID **const list = results;
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];

    for (int i = 0; i < EACH; i++)
        list[i] = [[NSUUID UUID] retain];
    [pool drain];
    return NULL;
}

static int by_order(const void *left, const void *right)
{
    return (int)[*(NSUUID *const *)left compare:*(NSUUID *const *)right];
}

static void random_values(void)
{
    static NSUUID *all[THREADS * EACH];
    pthread_t threads[THREADS];
    BOOL right = YES, distinct = YES;

    for (int i = 0; i < THREADS; i++)
        CHECK(pthread_create(&threads[i], NULL, make_many, all + i * EACH) == 0);
    for (int i = 0; i < THREADS; i++)
        CHECK(pthread_join(threads[i], NULL) == 0);
    for (int i = 0; i < THREADS * EACH; i++) {
        uuid_t bytes;

        [all[i] getUUIDBytes:bytes];
        right = right && bytes[6] >> 4 == 4 && bytes[8] >> 6 == 2;
    }
    qsort(all, THREADS * EACH, sizeof(all[0]), by_order);
    for (int i = 1; i < THREADS * EACH; i++)
        distinct = distinct && ![all[i] isEqual:all[i - 1]];
    CHECK(right);
    CHECK(distinct);
    for (int i = 0; i < THREADS * EACH; i++)
        [all[i] release];
}

struct tally uuid_checks(void)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    parsing();
    values();
    subclasses();
    random_values();
    [pool drain];
    return (struct tally){checks, failures};
}
