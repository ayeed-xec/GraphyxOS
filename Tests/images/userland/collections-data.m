/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* NSData and NSMutableData. */

#include "collections.h"

static NSData *with_bytes(const uint8_t *bytes, NSUInteger length)
{
    return [NSData dataWithBytes:bytes length:length];
}

static NSData *mutable_data(const uint8_t *bytes, NSUInteger length)
{
    return [NSMutableData dataWithBytes:bytes length:length];
}

static NSData *copied(const uint8_t *bytes, NSUInteger length)
{
    return [[mutable_data(bytes, length) copy] autorelease];
}

static NSData *not_copied(const uint8_t *bytes, NSUInteger length)
{
    void *const block = malloc(length + 1);

    memcpy(block, bytes, length);
    return [NSData dataWithBytesNoCopy:block length:length];
}

static NSData *appended(const uint8_t *bytes, NSUInteger length)
{
    NSMutableData *const data = [NSMutableData data];

    for (NSUInteger i = 0; i < length; i += 977)
        [data appendBytes:bytes + i length:length - i < 977 ? length - i : 977];
    return data;
}

static NSData *of_cf(const uint8_t *bytes, NSUInteger length)
{
    return (NSData *)CFAutorelease(CFDataCreate(NULL, bytes, (CFIndex)length));
}

static NSData *of_cf_mutable(const uint8_t *bytes, NSUInteger length)
{
    CFMutableDataRef const data = CFDataCreateMutable(NULL, 0);

    CFDataAppendBytes(data, bytes, (CFIndex)length);
    return (NSData *)CFAutorelease(data);
}

static NSData *of_subclass(const uint8_t *bytes, NSUInteger length)
{
    return [ProbeData dataWithBytes:bytes length:length];
}

static NSData *of_mutable_subclass(const uint8_t *bytes, NSUInteger length)
{
    ProbeMutableData *const data = [[[ProbeMutableData alloc] init] autorelease];

    [data appendBytes:bytes length:length];
    return data;
}

static const struct {
    const char *name;
    NSData *(*make)(const uint8_t *bytes, NSUInteger length);
    BOOL changes;
} kinds[] = {
    {"immutable", with_bytes, NO},
    {"mutable", mutable_data, YES},
    {"copy", copied, NO},
    {"not copied", not_copied, NO},
    {"appended", appended, YES},
    {"CFData", of_cf, NO},
    {"mutable CFData", of_cf_mutable, YES},
    {"subclass", of_subclass, NO},
    {"mutable subclass", of_mutable_subclass, YES},
};

static int holds(NSData *data, const uint8_t *bytes, NSUInteger length)
{
    return [data length] == length && (length == 0 || memcmp([data bytes], bytes, length) == 0);
}

static NSUInteger model_find(const uint8_t *bytes, NSRange range, const uint8_t *what,
                             NSUInteger length, NSDataSearchOptions options)
{
    NSUInteger found = NSNotFound;

    for (NSUInteger i = range.location; i + length <= NSMaxRange(range); i++) {
        BOOL const at_end = i + length == NSMaxRange(range);

        if (memcmp(bytes + i, what, length) != 0)
            continue;
        if ((options & NSDataSearchAnchored) != 0 &&
            !((options & NSDataSearchBackwards) != 0 ? at_end : i == range.location))
            continue;
        found = i;
        if ((options & NSDataSearchBackwards) == 0)
            break;
    }
    return found;
}

static void reading_one(NSData *data, const uint8_t *bytes, NSUInteger length, BOOL changes)
{
    static uint8_t buffer[200000];
    NSRange const part = NSMakeRange(length / 3, length / 2);
    NSUInteger __block visited = 0;
    BOOL __block same = YES;
    NSData *const copy = [[data copy] autorelease];
    NSMutableData *const mutable = [[data mutableCopy] autorelease];
    uint8_t const more = 1;

    CHECK(holds(data, bytes, length));
    memset(buffer, 0, length + 1);
    [data getBytes:buffer length:length + 1];
    CHECK(memcmp(buffer, bytes, length) == 0 && buffer[length] == 0);
    memset(buffer, 0, length + 1);
    [data getBytes:buffer range:part];
    CHECK(memcmp(buffer, bytes + part.location, part.length) == 0 && buffer[part.length] == 0);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [data getBytes:buffer];
#pragma clang diagnostic pop
    CHECK(memcmp(buffer, bytes, length) == 0);
    CHECK(holds([data subdataWithRange:part], bytes + part.location, part.length));
    CHECK(holds([data subdataWithRange:NSMakeRange(0, length)], bytes, length));
    CHECK([[data subdataWithRange:NSMakeRange(length, 0)] length] == 0);
    [data enumerateByteRangesUsingBlock:^(const void *start, NSRange range, BOOL *stop) {
      (void)stop;
      same &= range.location == visited && memcmp(start, bytes + visited, range.length) == 0;
      visited += range.length;
    }];
    CHECK(same && visited == length);

    CHECK(holds(copy, bytes, length) && holds(mutable, bytes, length));
    CHECK([copy isEqual:data] && [data isEqualToData:mutable] && [copy hash] == [data hash]);
    CHECK((id) mutable != (id)data && [mutable isKindOfClass:[NSMutableData class]]);
    CHECK(!changes || copy != data || length == 0);
    [mutable appendBytes:&more length:1];
    CHECK([data length] == length && ![data isEqual:mutable] && ![mutable isEqual:data]);
    CHECK(![data isEqual:@"x"]);
    for (int options = 0; options < 4 && length <= 1000; options++)
        for (NSUInteger size = 1; size < 5 && size <= length; size++)
            for (NSUInteger from = 0; from + size <= length; from += length / 5 + 1) {
                NSData *const what = with_bytes(bytes + from, size);
                NSRange const all = NSMakeRange(0, length);

                CHECK([data rangeOfData:what options:(NSDataSearchOptions)options range:all]
                          .location ==
                      model_find(bytes, all, bytes + from, size, (NSDataSearchOptions)options));
                CHECK([data rangeOfData:what options:(NSDataSearchOptions)options range:part]
                          .location ==
                      model_find(bytes, part, bytes + from, size, (NSDataSearchOptions)options));
            }
    CHECK([data rangeOfData:[NSData data] options:0 range:NSMakeRange(0, length)].location ==
          NSNotFound);
    CHECK(holds([[[NSData alloc] initWithBase64EncodedString:[data base64EncodedStringWithOptions:0]
                                                     options:0] autorelease],
                bytes, length));
}

static void reading(void)
{
    /* On both sides of what an object holds itself. */
    static const NSUInteger lengths[] = {0, 1, 2, 3, 15, 16, 80, 81, 1000, 65536, 65537, 150000};
    static uint8_t bytes[150000];
    uint32_t seed = 3;

    for (size_t i = 0; i < sizeof(bytes); i++)
        bytes[i] = (uint8_t)random_below(&seed, i < 1000 ? 4 : 256);
    for (size_t c = 0; c < COUNT_OF(lengths); c++)
        for (size_t k = 0; k < COUNT_OF(kinds); k++) {
            NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
            int const before = failures;

            reading_one(kinds[k].make(bytes, lengths[c]), bytes, lengths[c], kinds[k].changes);
            if (failures != before)
                printf("data: %s of %lu bytes\n", kinds[k].name, (unsigned long)lengths[c]);
            [pool drain];
        }
}

static void changing(void)
{
    enum { MOST = 4000 };
    static uint8_t model[4 * MOST], some[MOST];

    for (size_t i = 0; i < sizeof(some); i++)
        some[i] = (uint8_t)(i * 7 + 1);
    for (size_t k = 0; k < COUNT_OF(kinds); k++) {
        if (!kinds[k].changes)
            continue;

        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
        uint32_t seed = 21 + (uint32_t)k;
        NSUInteger length = 0;
        NSMutableData *data;
        int wrong = 0;

        data = (NSMutableData *)kinds[k].make(some, 0);
        for (int i = 0; i < 4000 && wrong == 0; i++) {
            NSUInteger const at = random_below(&seed, (uint32_t)length + 1);
            NSUInteger const gone = random_below(&seed, (uint32_t)(length - at) + 1);
            NSUInteger const size = random_below(&seed, 200);
            NSRange const range = NSMakeRange(at, gone);

            switch (length > MOST ? 0 : random_below(&seed, 10)) {
            case 0:
                [data setLength:at];
                length = at;
                break;
            case 1:
                [data setLength:length + size];
                memset(model + length, 0, size);
                length += size;
                break;
            case 2:
                [data increaseLengthBy:size];
                memset(model + length, 0, size);
                length += size;
                break;
            case 3:
                [data appendData:with_bytes(some, size)];
                memcpy(model + length, some, size);
                length += size;
                break;
            case 4:
                /* The bytes are the data's own. */
                if (length == 0 || length > MOST / 2)
                    break;
                [data appendBytes:[data bytes] length:length];
                memcpy(model + length, model, length);
                length *= 2;
                break;
            case 5:
                /* Past the end it grows, as documented. */
                [data replaceBytesInRange:NSMakeRange(at, size) withBytes:some];
                memcpy(model + at, some, size);
                length = at + size > length ? at + size : length;
                break;
            case 6:
                [data replaceBytesInRange:range withBytes:some length:size];
                memmove(model + at + size, model + at + gone, length - at - gone);
                memcpy(model + at, some, size);
                length = length - gone + size;
                break;
            case 7:
                [data resetBytesInRange:NSMakeRange(at, size)];
                memset(model + at, 0, size);
                length = at + size > length ? at + size : length;
                break;
            case 8:
                [data replaceBytesInRange:range withBytes:NULL length:0];
                memmove(model + at, model + at + gone, length - at - gone);
                length -= gone;
                break;
            default:
                if (random_below(&seed, 6) == 0) {
                    [data setData:random_below(&seed, 2) == 0 ? data : with_bytes(some, size)];
                    if ([data length] != length || memcmp([data bytes], model, length) != 0) {
                        memcpy(model, some, size);
                        length = size;
                    }
                }
                else if (length > 0) {
                    ((uint8_t *)[data mutableBytes])[at % length] = 77;
                    model[at % length] = 77;
                }
                break;
            }
            wrong = !holds(data, model, length);
        }
        CHECK(wrong == 0);
        if (wrong)
            printf("data: %s after changes\n", kinds[k].name);
        [pool drain];
    }
}

static void creating(void)
{
    char const text[] = "some bytes";
    int __block freed = 0;
    void (^const done)(void *, NSUInteger) = ^(void *bytes, NSUInteger length) {
      freed += (int)length;
      free(bytes);
    };
    NSData *data;
    void *block;

    /* Measured: the empty one. The other names were measured and when each is used is assumed. */
    CHECK(strcmp(object_getClassName([NSData data]), "_NSZeroData") == 0);
    CHECK([NSData data] == [NSData data] && [[NSData alloc] init] == [NSData data]);
    CHECK(strcmp(object_getClassName(with_bytes((const uint8_t *)text, 4)), "_NSInlineData") == 0);
    CHECK(strcmp(object_getClassName([NSMutableData data]), "NSConcreteMutableData") == 0);
    CHECK(strcmp(object_getClassName(of_cf((const uint8_t *)text, 4)), "__NSCFData") == 0);
    CHECK(class_getSuperclass([NSMutableData class]) == [NSData class]);

    block = strdup(text);
    data = [[NSData alloc] initWithBytesNoCopy:block length:4 deallocator:done];
    CHECK([data bytes] == block && freed == 0);
    [data release];
    CHECK(freed == 4);
    /* Also when the bytes are not kept, and when there are none. */
    data = [[NSMutableData alloc] initWithBytesNoCopy:strdup(text) length:3 deallocator:done];
    CHECK(freed == 7 && holds(data, (const uint8_t *)text, 3));
    [data release];
    data = [[NSData alloc] initWithBytesNoCopy:strdup(text) length:0 deallocator:done];
    CHECK(freed == 7 && [data length] == 0);
    [data release];
    data = [[NSData alloc] initWithBytesNoCopy:(void *)(uintptr_t)text length:5 deallocator:nil];
    CHECK([data bytes] == text);
    [data release];
    data = [NSData dataWithBytesNoCopy:(void *)(uintptr_t)text length:5 freeWhenDone:NO];
    CHECK([data bytes] == text);

    data = with_bytes((const uint8_t *)text, 5);
    CHECK([[data copy] autorelease] == data &&
          holds([NSData dataWithData:data], (const uint8_t *)text, 5));
    CHECK(holds([NSMutableData dataWithData:data], (const uint8_t *)text, 5));
    CHECK([[NSMutableData dataWithCapacity:1000] length] == 0);
    data = [NSMutableData dataWithLength:300];
    CHECK([data length] == 300);
    for (int i = 0; i < 300; i++)
        CHECK(((const uint8_t *)[data bytes])[i] == 0);
    CHECK([[[[NSMutableData alloc] initWithLength:0] autorelease] length] == 0);
    CHECK(object_getClass([ProbeData dataWithBytes:text length:3]) == [ProbeData class]);
    CHECK(object_getClass([ProbeMutableData dataWithLength:3]) == [ProbeMutableData class]);

    /* Assumed: the first 16 and the last 8 of long data. */
    CHECK(same_text([with_bytes((const uint8_t *)text, 5) description],
                    @"{length = 5, bytes = 0x736f6d6520}"));
    CHECK(same_text([[NSData data] description], @"{length = 0, bytes = 0x}"));
}

static void base64(void)
{
    /* RFC 4648, section 10. */
    static const struct {
        const char *plain, *encoded;
    } vectors[] = {{"", ""},
                   {"f", "Zg=="},
                   {"fo", "Zm8="},
                   {"foo", "Zm9v"},
                   {"foob", "Zm9vYg=="},
                   {"fooba", "Zm9vYmE="},
                   {"foobar", "Zm9vYmFy"}};
    /* No Base64: too short, padding inside, too much of it, or another character. */
    static const char *const wrong[] = {"Z",        "Zg",   "Zg=",    "=",     "====", "Z===",
                                        "Zg==Zg==", "Zg=a", "Zm9v\n", "Zm 9v", "Zm9-", "Zm9v="};
    uint8_t bytes[100];
    NSData *data;
    NSString *text;

    for (size_t i = 0; i < COUNT_OF(vectors); i++) {
        NSString *const encoded = [NSString stringWithUTF8String:vectors[i].encoded];
        NSUInteger const length = strlen(vectors[i].plain);

        data = [NSData dataWithBytes:vectors[i].plain length:length];
        CHECK(same_text([data base64EncodedStringWithOptions:0], encoded));
        CHECK(holds([data base64EncodedDataWithOptions:0], (const uint8_t *)vectors[i].encoded,
                    strlen(vectors[i].encoded)));
        CHECK(holds([[[NSData alloc] initWithBase64EncodedString:encoded options:0] autorelease],
                    (const uint8_t *)vectors[i].plain, length));
        CHECK(holds([[[NSMutableData alloc]
                        initWithBase64EncodedData:[NSData dataWithBytes:vectors[i].encoded
                                                                 length:strlen(vectors[i].encoded)]
                                          options:0] autorelease],
                    (const uint8_t *)vectors[i].plain, length));
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        CHECK(same_text([data base64Encoding], encoded));
        CHECK(holds([[[NSData alloc] initWithBase64Encoding:encoded] autorelease],
                    (const uint8_t *)vectors[i].plain, length));
#pragma clang diagnostic pop
    }
    for (size_t i = 0; i < COUNT_OF(wrong); i++) {
        id const made =
            [[NSData alloc] initWithBase64EncodedString:[NSString stringWithUTF8String:wrong[i]]
                                                options:0];

        CHECK(made == nil);
        if (made != nil)
            printf("Base64 of \"%s\" was read\n", wrong[i]);
    }
    CHECK([[NSData alloc] initWithBase64EncodedString:@"Zm9\u00e9" options:0] == nil);
    CHECK(holds(
        [[[NSData alloc] initWithBase64EncodedString:@" Zm\r\n9-v\u00e9"
                                             options:NSDataBase64DecodingIgnoreUnknownCharacters]
            autorelease],
        (const uint8_t *)"foo", 3));

    /* Documented: lines of 64 or 76, and both ends of line if neither is asked for. */
    for (size_t i = 0; i < sizeof(bytes); i++)
        bytes[i] = (uint8_t)(i * 5);
    data = with_bytes(bytes, sizeof(bytes));
    for (int options = 0; options < 12; options++) {
        NSUInteger const line = options % 3 == 0 ? 0 : options % 3 == 1 ? 64 : 76;
        NSString *const ends[] = {@"\r\n", @"\r", @"\n", @"\r\n"};
        NSString *const end = ends[options / 3];
        NSString *const flat = [data base64EncodedStringWithOptions:0];
        NSMutableString *const want = [NSMutableString string];

        for (NSUInteger at = 0; at < [flat length];) {
            NSUInteger const rest = [flat length] - at;
            NSUInteger const size = line == 0 || rest < line ? rest : line;

            if (at > 0)
                [want appendString:end];
            [want appendString:[flat substringWithRange:NSMakeRange(at, size)]];
            at += size;
        }
        text =
            [data base64EncodedStringWithOptions:(NSDataBase64EncodingOptions)((options % 3) |
                                                                               (options / 3) << 4)];
        CHECK(same_text(text, want));
        CHECK(holds([[[NSData alloc]
                        initWithBase64EncodedString:text
                                            options:NSDataBase64DecodingIgnoreUnknownCharacters]
                        autorelease],
                    bytes, sizeof(bytes)));
    }
    /* A last line that is just full has no end. */
    CHECK([[with_bytes(bytes, 48)
              base64EncodedStringWithOptions:NSDataBase64Encoding64CharacterLineLength] length] ==
          64);
}

@interface ProbeBareData : NSData
@end
@implementation ProbeBareData
@end

static void mistakes(void)
{
    NSData *const data = with_bytes((const uint8_t *)"abc", 3);
    NSMutableData *const mutable = [[data mutableCopy] autorelease];
    static uint8_t buffer[8];
    id const nothing = nil;
    /* The names are documented and the texts assumed. */
    CHECK_RAISES(
        "NSRangeException: *** -[_NSInlineData subdataWithRange:]: range {2, 2} exceeds data "
        "length 3",
        (void)[data subdataWithRange:NSMakeRange(2, 2)]);
    CHECK_RAISES(
        "NSRangeException: *** -[_NSInlineData getBytes:range:]: range {1, 18446744073709551615} "
        "exceeds data length 3",
        [data getBytes:buffer range:NSMakeRange(1, NSUIntegerMax)]);
    CHECK_RAISES(
        "NSRangeException: *** -[NSConcreteMutableData replaceBytesInRange:withBytes:]: range {4, "
        "1} exceeds data length 3",
        [mutable replaceBytesInRange:NSMakeRange(4, 1) withBytes:buffer]);
    CHECK_RAISES(
        "NSRangeException: *** -[NSConcreteMutableData resetBytesInRange:]: range {4, 1} exceeds "
        "data length 3",
        [mutable resetBytesInRange:NSMakeRange(4, 1)]);
    CHECK_RAISES(
        "NSRangeException: *** -[NSConcreteMutableData replaceBytesInRange:withBytes:length:]: "
        "range {2, 2} exceeds data length 3",
        [mutable replaceBytesInRange:NSMakeRange(2, 2) withBytes:buffer length:1]);
    CHECK_RAISES(
        "NSInvalidArgumentException: *** -[NSConcreteMutableData setLength:]: absurd length: "
        "18446744073709551615, maximum size: 9223372036854775807 bytes",
        [mutable setLength:NSUIntegerMax]);
    CHECK_RAISES("NSMallocException: *** -[NSConcreteMutableData setLength:]: no memory for "
                 "9223372036854775807 bytes",
                 [mutable setLength:LONG_MAX]);
    CHECK_RAISES("NSInvalidArgumentException: *** -[_NSPlaceholderData "
                 "initWithBase64EncodedString:options:]: nil string argument",
                 (void)[[NSData alloc] initWithBase64EncodedString:nothing options:0]);
    CHECK_RAISES("NSInvalidArgumentException: *** -[_NSInlineData rangeOfData:options:range:]: nil "
                 "argument",
                 (void)[data rangeOfData:nothing options:0 range:NSMakeRange(0, 3)]);
    CHECK_RAISES(
        "NSInvalidArgumentException: *** -[NSData bytes]: method only defined for abstract class. "
        " Define -[ProbeBareData bytes]!",
        (void)[[[[ProbeBareData alloc] init] autorelease] bytes]);
    CHECK([mutable isEqual:data] && ![data isEqual:nothing] && ![data isEqualToData:nothing]);
    CHECK([[NSData dataWithData:nothing] length] == 0);
}

struct tally data_checks(void)
{
    creating();
    reading();
    changing();
    base64();
    mistakes();
    return (struct tally){checks, failures};
}
