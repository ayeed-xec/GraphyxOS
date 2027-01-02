/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * libDER against X.690 and against its own headers: every form of a length and a tag,
 * integers, sequences against their templates, objects and buffers that are too small,
 * sums that do not fit, a certificate, and the value of every identifier.
 *
 * check seeds <folder> writes what fuzz.c starts from instead.
 */

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libDER/DER_CertCrl.h>
#include <libDER/DER_Decode.h>
#include <libDER/DER_Digest.h>
#include <libDER/DER_Encode.h>
#include <libDER/DER_Keys.h>
#include <libDER/asn1Types.h>
#include <libDER/oids.h>

#include "reference.h"

static unsigned long checks, failures;

#define CHECK(condition) check((condition), __LINE__, #condition)

static void check(bool good, int line, const char *what)
{
    checks++;
    if (!good) {
        failures++;
        if (failures <= 20)
            fprintf(stderr, "FAIL check.c:%d: %s\n", line, what);
    }
}

#if __BLOCKS__
/* What a block refers to. Linux has no blocks runtime, so none here is copied. */
void *_NSConcreteStackBlock[32], *_NSConcreteGlobalBlock[32];
#endif

#define ITEM(bytes)                                                                                \
    {                                                                                              \
        (DERByte *)(bytes), sizeof(bytes) - 1                                                      \
    }

/* A block of just this size, so that ASan sees one byte too many. */
static DERItem exact(const void *bytes, size_t size)
{
    DERItem item = {malloc(size > 0 ? size : 1), size};

    if (item.data == NULL)
        abort();
    if (size > 0)
        memcpy(item.data, bytes, size);
    return item;
}

static DERReturn decode(const void *bytes, size_t size, DERDecodedInfo *info)
{
    DERItem item = exact(bytes, size);
    DERReturn result = DERDecodeItem(&item, info);

    info->content.data = NULL; /* it goes with the block */
    free(item.data);
    return result;
}

/* Every length up to 70000 in every form of up to four bytes: one is right. */
static void check_lengths(void)
{
    static uint8_t bytes[2 + 8 + 70000];
    DERDecodedInfo info;

    for (size_t length = 0; length <= 70000; length += length < 600 ? 1 : 997) {
        size_t right = 0;

        for (size_t form = 0; form <= 8; form++) { /* 0: the short one */
            DERItem item = {bytes, 2 + form + length};
            struct reference expected;
            bool good;

            bytes[0] = 0x04;
            if (form == 0) {
                if (length > 127)
                    continue;
                bytes[1] = (uint8_t)length;
            }
            else {
                if (form < 8 && length >> (8 * form) != 0)
                    continue;
                bytes[1] = (uint8_t)(0x80 + form);
                for (size_t i = 0; i < form; i++)
                    bytes[1 + form - i] = (uint8_t)(length >> (8 * i));
            }
            good = DERDecodeItem(&item, &info) == DR_Success;
            CHECK(good == reference_read(item.data, item.length, &expected));
            if (good) {
                right++;
                CHECK(info.content.length == length);
                CHECK(info.content.data == bytes + 2 + form);
                CHECK(DERLengthOfLength(length) == 1 + form);
                item.length--;
                CHECK(DERDecodeItem(&item, &info) == DR_DecodeError);
            }
        }
        CHECK(right == 1);
    }

    /* Without an end, too long for a DERSize, too long for the data, and cut short. */
    CHECK(decode("\x30\x80\x00\x00", 4, &info) == DR_DecodeError);
    CHECK(decode("\x04\x89\x01\x00\x00\x00\x00\x00\x00\x00\x00", 11, &info) == DR_DecodeError);
    CHECK(decode("\x04\x88\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF", 10, &info) == DR_DecodeError);
    CHECK(decode("\x04\x82\x01", 3, &info) == DR_DecodeError);
    CHECK(decode("\x04\x81", 2, &info) == DR_DecodeError);
    CHECK(decode("\x04", 1, &info) == DR_DecodeError);
    CHECK(decode("", 0, &info) == DR_DecodeError);
}

static void check_partial(void)
{
    static const uint8_t bytes[] = {0x04, 0x81, 0x80, 1, 2, 3};
    static const uint8_t loose[] = {0x04, 0x81, 0x03, 1, 2, 3};
    DERItem item = {(DERByte *)bytes, sizeof(bytes)};
    DERDecodedInfo info;
    DERSize length = 0;

    CHECK(DERDecodeItemPartialBufferGetLength(&item, &info, NULL) == DR_DecodeError);
    CHECK(DERDecodeItemPartialBufferGetLength(&item, &info, &length) == DR_Success);
    CHECK(length == 128 && info.content.length == 3 && info.content.data == bytes + 3);
    CHECK(DERDecodeItemPartialBuffer(&item, &info, false) == DR_DecodeError);
    CHECK(DERDecodeItemPartialBuffer(&item, &info, true) == DR_Success);
    CHECK(info.content.length == 128);
    item = (DERItem){(DERByte *)loose, sizeof(loose)};
    CHECK(DERDecodeItemPartialBufferGetLength(&item, &info, &length) == DR_DecodeError);
    CHECK(DERDecodeItemPartialBuffer(&item, &info, true) == DR_DecodeError);
}

/* Each class and form with tag numbers on both sides of every step in size. */
static void check_tags(void)
{
    for (unsigned top = 0; top < 8; top++) {
        for (unsigned bit = 0; bit <= 61; bit++) {
            for (int step = -1; step <= 1; step++) {
                const uint64_t number = ((uint64_t)1 << bit) + (uint64_t)(int64_t)step;
                const DERTag tag = (DERTag)top << 61 | number;
                uint8_t bytes[16];
                DERSize size = sizeof(bytes);
                struct reference expected;
                DERDecodedInfo info;

                if (number >> 61 != 0)
                    continue;
                CHECK(DEREncodeItem(tag, 0, NULL, bytes, &size) == DR_Success);
                CHECK(size == DERLengthOfItem(tag, 0));
                CHECK(reference_read(bytes, size, &expected));
                CHECK(expected.number == number && expected.class_and_form == top << 5);
                CHECK(decode(bytes, size, &info) == DR_Success);
                CHECK(info.tag == tag && info.content.length == 0);
                CHECK(decode(bytes, size - 1, &info) == DR_DecodeError);
            }
        }
    }

    DERDecodedInfo info;
    CHECK(decode("\x1F\x1E\x00", 3, &info) == DR_DecodeError);     /* 30 is short */
    CHECK(decode("\x1F\x80\x1F\x00", 4, &info) == DR_DecodeError); /* a leading zero */
    CHECK(decode("\x1F\xA0\x80\x80\x80\x80\x80\x80\x80\x00\x00", 11, &info) == DR_DecodeError);
    CHECK(decode("\x1F\x90\x80\x80\x80\x80\x80\x80\x80\x00\x00", 11, &info) == DR_Success);
    CHECK(info.tag == (DERTag)1 << 60);
}

/* What the bytes are worth as an integer of X.690 8.3, or false if they are none. */
static bool integer_of(const uint8_t *bytes, size_t size, __int128 *value)
{
    if (size == 0)
        return false;
    if (size > 1 && (bytes[0] == 0 || bytes[0] == 0xFF) && bytes[0] >> 7 == bytes[1] >> 7)
        return false;
    *value = bytes[0] >= 128 ? (__int128)bytes[0] - 256 : bytes[0];
    for (size_t i = 1; i < size; i++)
        *value = *value * 256 + bytes[i];
    return true;
}

static void check_integer(const uint8_t *bytes, size_t size)
{
    DERItem item = {(DERByte *)bytes, size};
    DERSignedLong wide_signed = 0;
    DERSignedInt narrow_signed = 0;
    DERLong wide = 0;
    DERInt narrow = 0;
    __int128 value = 0;
    const bool good = integer_of(bytes, size, &value);
    DERReturn result;

#define EXPECT(call, low, high, got)                                                               \
    do {                                                                                           \
        result = call;                                                                             \
        if (good && value >= (low) && value <= (high))                                             \
            CHECK(result == DR_Success && (got) == value);                                         \
        else if (good && value > (high))                                                           \
            CHECK(result == DR_BufOverflow);                                                       \
        else                                                                                       \
            CHECK(result != DR_Success);                                                           \
    } while (0)

    EXPECT(DERParseInteger64(&item, &wide), 0, UINT64_MAX, wide);
    EXPECT(DERParseInteger(&item, &narrow), 0, UINT32_MAX, narrow);
    EXPECT(DERParseInteger64Signed(&item, &wide_signed), INT64_MIN, INT64_MAX, wide_signed);
    EXPECT(DERParseIntegerSigned(&item, &narrow_signed), INT32_MIN, INT32_MAX, narrow_signed);
#undef EXPECT
    if (!good)
        CHECK(result == DR_DecodeError);
}

static void check_values(void)
{
    static const uint8_t edges[] = {0x00, 0x01, 0x7F, 0x80, 0x81, 0xFE, 0xFF};
    uint8_t bytes[10];
    DERBool truth;
    DERItem bits;
    DERByte unused;

    check_integer(bytes, 0);
    for (unsigned a = 0; a < 256; a++) {
        bytes[0] = (uint8_t)a;
        check_integer(bytes, 1);
        for (unsigned b = 0; b < 256; b++) {
            bytes[1] = (uint8_t)b;
            check_integer(bytes, 2);
        }
    }
    for (size_t size = 3; size <= sizeof(bytes); size++) {
        for (size_t mix = 0; mix < 7 * 7 * 7; mix++) {
            memset(bytes, edges[mix / 49], sizeof(bytes));
            bytes[0] = edges[mix % 7];
            bytes[1] = edges[mix / 7 % 7];
            check_integer(bytes, size);
        }
    }

    for (unsigned a = 0; a < 256; a++) {
        DERItem item = {bytes, 1};

        bytes[0] = (uint8_t)a;
        truth = a == 0;
        CHECK((DERParseBoolean(&item, &truth) == DR_Success) == (a == 0 || a == 255));
        if (a == 0 || a == 255)
            CHECK(truth == (a == 255));
    }
    DERItem none = {bytes, 0};
    CHECK(DERParseBoolean(&none, &truth) == DR_DecodeError);
    CHECK(DERParseBooleanWithDefault(&none, true, &truth) == DR_Success && truth);
    CHECK(DERParseBooleanWithDefault(&none, false, &truth) == DR_Success && !truth);
    DERItem two = {bytes, 2};
    CHECK(DERParseBooleanWithDefault(&two, true, &truth) == DR_DecodeError);

    DERItem string = ITEM("\x03\xA8\x18");
    CHECK(DERParseBitString(&string, &bits, &unused) == DR_Success);
    CHECK(unused == 3 && bits.length == 2 && bits.data == string.data + 1);
}

struct pair {
    DERItem first, second, third;
};

static const DERItemSpec pair_specs[] = {
    {DER_OFFSET(struct pair, first), ASN1_INTEGER, DER_DEC_NO_OPTS | DER_ENC_SIGNED_INT},
    {DER_OFFSET(struct pair, second), ASN1_BOOLEAN, DER_DEC_OPTIONAL},
    {DER_OFFSET(struct pair, third), ASN1_OCTET_STRING, DER_DEC_SAVE_DER | DER_ENC_WRITE_DER},
};

static DERReturn parse_pair(const char *bytes, size_t size, struct pair *pair)
{
    const DERItem item = {(DERByte *)bytes, size};

    memset(pair, 0xA5, sizeof(*pair));
    return DERParseSequenceToObject(&item, 3, pair_specs, pair, sizeof(*pair), sizeof(*pair));
}
#define PARSE(bytes, pair) parse_pair((bytes), sizeof(bytes) - 1, (pair))

static void check_sequences(void)
{
    static const char full[] = "\x30\x0A\x02\x01\x05\x01\x01\xFF\x04\x02\xAA\xBB";
    const DERItem whole = ITEM(full);
    const DERItem content = {whole.data + 2, whole.length - 2};
    struct pair pair, other;

    CHECK(PARSE(full, &pair) == DR_Success);
    CHECK(pair.first.length == 1 && pair.first.data == whole.data + 4);
    CHECK(pair.second.length == 1 && pair.second.data == whole.data + 7);
    CHECK(pair.third.length == 4 && pair.third.data == whole.data + 8);
    memset(&other, 0, sizeof(other));
    CHECK(DERParseSequence(&whole, 3, pair_specs, &other, sizeof(other)) == DR_Success);
    CHECK(memcmp(&pair, &other, sizeof(pair)) == 0);
    memset(&other, 0, sizeof(other));
    CHECK(DERParseSequenceContent(&content, 3, pair_specs, &other, 0) == DR_Success);
    CHECK(memcmp(&pair, &other, sizeof(pair)) == 0);

    CHECK(PARSE("\x30\x07\x02\x01\x05\x04\x02\xAA\xBB", &pair) == DR_Success);
    CHECK(pair.second.data == NULL && pair.second.length == 0);
    CHECK(PARSE("\x31\x07\x02\x01\x05\x04\x02\xAA\xBB", &pair) == DR_UnexpectedTag);
    CHECK(PARSE("\x30\x03\x02\x01\x05", &pair) == DR_IncompleteSeq);
    CHECK(PARSE("\x30\x06\x02\x01\x05\x02\x01\x05", &pair) == DR_UnexpectedTag);
    CHECK(PARSE("\x30\x09\x02\x01\x05\x04\x02\xAA\xBB\x05\x00", &pair) == DR_DecodeError);
    CHECK(PARSE("\x30\x08\x02\x81\x01\x05\x04\x02\xAA\xBB", &pair) == DR_DecodeError);
    CHECK(PARSE("\x30\x00", &pair) == DR_IncompleteSeq);

    /* Every size of the object: an item that does not fit is refused, not written. */
    for (size_t size = 0; size <= sizeof(pair); size++) {
        void *object = malloc(size > 0 ? size : 1);

        CHECK(DERParseSequenceToObject(&whole, 3, pair_specs, object, size, size) ==
              (size == sizeof(pair) ? DR_Success : DR_ParamErr));
        CHECK(DERParseSequenceContentToObject(&content, 3, pair_specs, object, size, size + 1) ==
              DR_ParamErr);
        free(object);
    }
    const DERItemSpec far = {~(DERSize)0 - 7, ASN1_INTEGER, DER_DEC_NO_OPTS};
    const DERItem one = ITEM("\x02\x01\x05");
    CHECK(DERParseSequenceContentToObject(&one, 1, &far, &pair, sizeof(pair), 0) == DR_ParamErr);

#if __BLOCKS__
    unsigned seen = 0, *const tags = &seen;
    CHECK(DERDecodeSequenceWithBlock(&whole, ^(DERDecodedInfo *item, bool *stop) {
            *tags = *tags * 10 + (unsigned)item->tag;
            (void)stop;
            return DR_Success;
          }) == DR_Success);
    CHECK(seen == 214);
    seen = 0;
    CHECK(DERDecodeSequenceContentWithBlock(&content, ^(DERDecodedInfo *item, bool *stop) {
            *tags = *tags * 10 + (unsigned)item->tag;
            *stop = *tags == 21;
            return DR_Success;
          }) == DR_Success);
    CHECK(seen == 21);
    seen = 0;
    CHECK(DERDecodeSequenceContentWithBlock(&content, ^(DERDecodedInfo *item, bool *stop) {
            *tags += item->tag > 0;
            (void)stop;
            return DR_Unimplemented;
          }) == DR_Unimplemented);
    CHECK(seen == 1);
    const DERItem set = ITEM("\x31\x03\x02\x01\x05");
    const DERItem string = ITEM("\x04\x03\x02\x01\x05");
    const DERItem bad = ITEM("\x30\x05\x02\x01\x05\x04\x02");
    DERReturn (^nothing)(DERDecodedInfo *, bool *) = ^(DERDecodedInfo *item, bool *stop) {
      (void)item;
      (void)stop;
      return DR_Success;
    };
    CHECK(DERDecodeSequenceWithBlock(&set, nothing) == DR_Success);
    CHECK(DERDecodeSequenceWithBlock(&string, nothing) == DR_UnexpectedTag);
    CHECK(DERDecodeSequenceWithBlock(&bad, nothing) == DR_DecodeError);
#endif
}

static void check_encoding(void)
{
    static const char expected[] = "\x30\x0B\x02\x02\x00\x85\x01\x01\xFF\x04\x02\xAA\xBB";
    const DERSize whole = sizeof(expected) - 1;
    struct pair pair = {ITEM("\x85"), ITEM("\xFF"), ITEM("\x04\x02\xAA\xBB")};
    DERSize size = 0;

    CHECK(DERLengthOfEncodedSequence(ASN1_CONSTR_SEQUENCE, &pair, 3, pair_specs) == whole);
    CHECK(DERLengthOfEncodedSequenceFromObject(ASN1_CONSTR_SEQUENCE, &pair, sizeof(pair), 3,
                                               pair_specs, &size) == DR_Success &&
          size == whole);
    for (size_t room = 0; room <= whole + 1; room++) {
        DERByte *out = malloc(room > 0 ? room : 1);

        size = 99;
        CHECK(DEREncodeSequenceFromObject(ASN1_CONSTR_SEQUENCE, &pair, sizeof(pair), 3, pair_specs,
                                          out, room,
                                          &size) == (room >= whole ? DR_Success : DR_BufOverflow));
        if (room >= whole)
            CHECK(size == whole && memcmp(out, expected, whole) == 0);
        size = room;
        CHECK(DEREncodeSequence(ASN1_CONSTR_SEQUENCE, &pair, 3, pair_specs, out, &size) ==
              (room >= whole ? DR_Success : DR_BufOverflow));
        if (room >= whole)
            CHECK(size == whole && memcmp(out, expected, whole) == 0);
        free(out);
    }
    for (size_t room = 0; room < sizeof(pair); room++) {
        DERByte out[32];

        CHECK(DEREncodeSequenceFromObject(ASN1_CONSTR_SEQUENCE, &pair, room, 3, pair_specs, out,
                                          sizeof(out), &size) == DR_ParamErr);
        CHECK(DERLengthOfEncodedSequenceFromObject(ASN1_CONSTR_SEQUENCE, &pair, room, 3, pair_specs,
                                                   &size) == DR_ParamErr);
    }

    /* An optional item that is not there, and items of no bytes at no address. */
    pair.second = (DERItem){NULL, 0};
    pair.third = (DERItem){NULL, 0};
    DERByte out[32];
    size = sizeof(out);
    CHECK(DEREncodeSequence(ASN1_CONSTR_SEQUENCE, &pair, 3, pair_specs, out, &size) == DR_Success);
    CHECK(size == 6 && memcmp(out, "\x30\x04\x02\x02\x00\x85", 6) == 0);

    /* Sums that do not fit in a DERSize. */
    for (unsigned less = 0; less < 24; less++) {
        const DERSize huge = ~(DERSize)0 - less;

        pair.third.length = huge;
        CHECK(DERLengthOfEncodedSequenceFromObject(ASN1_CONSTR_SEQUENCE, &pair, sizeof(pair), 3,
                                                   pair_specs, &size) ==
              (less < 4 + 10 ? DR_BufOverflow : DR_Success));
        CHECK((DERLengthOfEncodedSequence(ASN1_CONSTR_SEQUENCE, &pair, 3, pair_specs) == 0) ==
              (less < 4 + 10));
        size = sizeof(out);
        CHECK(DEREncodeSequence(ASN1_CONSTR_SEQUENCE, &pair, 3, pair_specs, out, &size) ==
              DR_BufOverflow);
        size = sizeof(out);
        CHECK(DEREncodeItem(ASN1_OCTET_STRING, huge, out, out, &size) == DR_BufOverflow);
    }

    CHECK(DEREncodeLengthSized(300, out, 3, &size) == DR_Success && size == 3);
    CHECK(memcmp(out, "\x82\x01\x2C", 3) == 0);
    CHECK(DEREncodeLengthSized(300, out, 2, &size) == DR_BufOverflow);
    CHECK(DEREncodeItemSized(ASN1_OCTET_STRING, 2, (const DERByte *)"ab", out, 4, &size) ==
              DR_Success &&
          size == 4 &&
          memcmp(out,
                 "\x04\x02"
                 "ab",
                 4) == 0);
    CHECK(DEREncodeItemSized(ASN1_OCTET_STRING, 2, (const DERByte *)"ab", out, 3, &size) ==
          DR_BufOverflow);
}

static void check_digests(void)
{
    DERByte digest[32], out[DER_SHA256_DIGEST_INFO_LEN];
    DERDecodedInfo info;
    DERSize size;

    memset(digest, 0x5A, sizeof(digest));
    CHECK(DEREncodeSHA1DigestInfoSized(digest, 20, out, 35, &size) == DR_Success && size == 35);
    CHECK(memcmp(out, "\x30\x21\x30\x09\x06\x05\x2B\x0E\x03\x02\x1A\x05\x00\x04\x14", 15) == 0);
    CHECK(decode(out, size, &info) == DR_Success);
    CHECK(DEREncodeSHA1DigestInfoSized(digest, 20, out, 34, &size) == DR_BufOverflow);
    CHECK(DEREncodeSHA1DigestInfoSized(digest, 19, out, 35, &size) == DR_ParamErr);
    CHECK(DEREncodeSHA1DigestInfoSized(digest, 20, out, 35, NULL) == DR_ParamErr);
    CHECK(DEREncodeSHA256DigestInfoSized(digest, 32, out, 51, &size) == DR_Success && size == 51);
    CHECK(memcmp(out + 6, oidSha256.data, oidSha256.length) == 0);
    CHECK(memcmp(out + 19, digest, 32) == 0);
    CHECK(DEREncodeSHA256DigestInfoSized(digest, 32, out, 50, &size) == DR_BufOverflow);
    CHECK(DEREncodeSHA256DigestInfoSized(digest, 32, out, 51, NULL) == DR_ParamErr);
    CHECK(DEREncodeMDDigestInfoSized(WD_MD5, digest, 16, out, 34, &size) == DR_Success);
    CHECK(size == 34 && memcmp(out + 6, oidMd5.data, oidMd5.length) == 0);
    CHECK(DEREncodeMDDigestInfoSized(WD_MD2, digest, 16, out, 33, &size) == DR_BufOverflow);
    CHECK(DEREncodeMDDigestInfoSized(WD_MD2, digest, 16, out, 34, NULL) == DR_ParamErr);
}

/* The dotted form of an identifier, X.690 8.19; empty if it is not one. */
static void dotted(const DERItem *oid, char *text, size_t room)
{
    uint64_t arc = 0;
    size_t used = 0;
    bool first = true, open = true;

    text[0] = '\0';
    for (size_t i = 0; i < oid->length; i++) {
        if (arc == 0 && open && oid->data[i] == 0x80)
            goto bad;
        open = false;
        arc = arc * 128 + oid->data[i] % 128;
        if (oid->data[i] >= 128)
            continue;
        if (first) {
            const uint64_t top = arc < 80 ? arc / 40 : 2;

            used += (size_t)snprintf(text, room, "%llu.%llu", (unsigned long long)top,
                                     (unsigned long long)(arc - top * 40));
        }
        else {
            used += (size_t)snprintf(text + used, room - used, ".%llu", (unsigned long long)arc);
        }
        first = false;
        open = true;
        arc = 0;
    }
    if (open && !first)
        return;
bad:
    text[0] = '\0';
}

/*
 * All that oids.h declares and libDER has, read one by one against RFC 5280, 5758, 6960,
 * 8017, 8410 and 8702, SEC 2, X.520, ETSI EN 319 412 and, for Apple's own, the comments
 * of the published sources. The published oidApplePushServiceClient has the bytes of
 * oidAppleIntmMarkerAppleID2 and not those written for it; nothing uses it, and what
 * macOS has is not known, so it is as published.
 */
#define APPLE "1.2.840.113635.100."
#define PKIX "1.3.6.1.5.5.7."
static const struct {
    const char *name;
    const DERItem *oid;
    const char *value;
} identifiers[] = {
#define OID(name, value)                                                                           \
    {                                                                                              \
        #name, &name, value                                                                        \
    }
    OID(oidQCCompliance, "0.4.0.1862.1.1"),
    OID(oidQCLimitValue, "0.4.0.1862.1.2"),
    OID(oidQCEuRetentionPeriod, "0.4.0.1862.1.3"),
    OID(oidQCDisclosures, "0.4.0.1862.1.5"),
    OID(oidQCType, "0.4.0.1862.1.6"),
    OID(oidQCTypeEsign, "0.4.0.1862.1.6.1"),
    OID(oidQCTypeEseal, "0.4.0.1862.1.6.2"),
    OID(oidQCTypeWeb, "0.4.0.1862.1.6.3"),
    OID(oidSemanticsIdNatural, "0.4.0.194121.1.1"),
    OID(oidSemanticsIdLegal, "0.4.0.194121.1.2"),
    OID(oidSemanticsIdEidasNatural, "0.4.0.194121.1.3"),
    OID(oidSemanticsIdEidasLegal, "0.4.0.194121.1.4"),
    OID(oidUserId, "0.9.2342.19200300.100.1.1"),
    OID(oidSha1Dsa, "1.2.840.10040.4.3"),
    OID(oidEcPubKey, "1.2.840.10045.2.1"),
    OID(oidEcPrime192v1, "1.2.840.10045.3.1.1"),
    OID(oidEcPrime256v1, "1.2.840.10045.3.1.7"),
    OID(oidSha1Ecdsa, "1.2.840.10045.4.1"),
    OID(oidSha224Ecdsa, "1.2.840.10045.4.3.1"),
    OID(oidSha256Ecdsa, "1.2.840.10045.4.3.2"),
    OID(oidSha384Ecdsa, "1.2.840.10045.4.3.3"),
    OID(oidSha512Ecdsa, "1.2.840.10045.4.3.4"),
    OID(oidEntrustVersInfo, "1.2.840.113533.7.65.0"),
    OID(oidRsa, "1.2.840.113549.1.1.1"),
    OID(oidMd2Rsa, "1.2.840.113549.1.1.2"),
    OID(oidMd4Rsa, "1.2.840.113549.1.1.3"),
    OID(oidMd5Rsa, "1.2.840.113549.1.1.4"),
    OID(oidSha1Rsa, "1.2.840.113549.1.1.5"),
    OID(oidMfg1, "1.2.840.113549.1.1.8"),
    OID(oidPSSRsa, "1.2.840.113549.1.1.10"),
    OID(oidSha256Rsa, "1.2.840.113549.1.1.11"),
    OID(oidSha384Rsa, "1.2.840.113549.1.1.12"),
    OID(oidSha512Rsa, "1.2.840.113549.1.1.13"),
    OID(oidSha224Rsa, "1.2.840.113549.1.1.14"),
    OID(oidPkcs7SignedData, "1.2.840.113549.1.7.2"),
    OID(oidEmailAddress, "1.2.840.113549.1.9.1"),
    OID(oidContentType, "1.2.840.113549.1.9.3"),
    OID(oidMessageDigest, "1.2.840.113549.1.9.4"),
    OID(oidFriendlyName, "1.2.840.113549.1.9.20"),
    OID(oidLocalKeyId, "1.2.840.113549.1.9.21"),
    OID(oidMd2, "1.2.840.113549.2.2"),
    OID(oidMd4, "1.2.840.113549.2.4"),
    OID(oidMd5, "1.2.840.113549.2.5"),
    OID(oidFee, APPLE "2.1"),
    OID(oidMd5Fee, APPLE "2.3"),
    OID(oidSha1Fee, APPLE "2.4"),
    OID(oidAppleExtendedKeyUsageCodeSigning, APPLE "4.1"),
    OID(oidAppleExtendedKeyUsageCodeSigningDev, APPLE "4.1.1"),
    OID(oidAppleExtendedKeyUsageAppleID, APPLE "4.7"),
    OID(oidAppleCertExtOSXProvisioningProfileSigning, APPLE "4.11"),
    OID(oidAppleExtendedKeyUsagePassbook, APPLE "4.14"),
    OID(oidAppleExtendedKeyUsageProfileSigning, APPLE "4.16"),
    OID(oidAppleExtendedKeyUsageQAProfileSigning, APPLE "4.17"),
    OID(oidApplePolicyMobileStore, APPLE "5.12"),
    OID(oidApplePolicyMobileStoreProdQA, APPLE "5.12.1"),
    OID(oidAppleSecureBootCertSpec, APPLE "6.1.1"),
    OID(oidAppleApplicationSigning, APPLE "6.1.3"),
    OID(oidAppleSecureBootTicketCertSpec, APPLE "6.1.11"),
    OID(oidAppleImg4ManifestCertSpec, APPLE "6.1.15"),
    OID(oidAppleInstallerPackagingSigningExternal, APPLE "6.1.16"),
    OID(oidAppleCertExtATVAppSigningProd, APPLE "6.1.24"),
    OID(oidAppleTVOSApplicationSigningProd, APPLE "6.1.24"),
    OID(oidAppleCertExtATVAppSigningProdQA, APPLE "6.1.24.1"),
    OID(oidAppleTVOSApplicationSigningProdQA, APPLE "6.1.24.1"),
    OID(oidAppleXROSApplicationSigningProd, APPLE "6.1.36"),
    OID(oidAppleXROSApplicationSigningProdQA, APPLE "6.1.36.1"),
    OID(oidAppleIntmMarkerAppleWWDR, APPLE "6.2.1"),
    OID(oidAppleProvisioningProfile, APPLE "6.2.1"),
    OID(oidAppleIntmMarkerAppleID, APPLE "6.2.3"),
    OID(oidAppleIntmMarkerAppleID2, APPLE "6.2.7"),
    OID(oidApplePushServiceClient, APPLE "6.2.7"),
    OID(oidAppleIntmMarkerAppleSystemIntg2, APPLE "6.2.10"),
    OID(oidAppleIntmMarkerAppleServerAuthentication, APPLE "6.2.12"),
    OID(oidAppleIntmMarkerAppleSystemIntgG3, APPLE "6.2.13"),
    OID(oidAppleIntmMarkerAppleHomeKitServerCA, APPLE "6.2.16"),
    OID(oidApplePolicyEscrowService, APPLE "6.23.1"),
    OID(oidAppleCertExtensionAppleIDRecordValidationSigning, APPLE "6.25"),
    OID(oidAppleCertExtAppleServerAuthentication, APPLE "6.27.1"),
    OID(oidAppleCertExtAppleServerAuthenticationGS, APPLE "6.27.2"),
    OID(oidAppleCertExtAppleServerAuthenticationPPQProdQA, APPLE "6.27.3.1"),
    OID(oidAppleCertExtAppleServerAuthenticationPPQProd, APPLE "6.27.3.2"),
    OID(oidAppleCertExtAppleServerAuthenticationIDSProdQA, APPLE "6.27.4.1"),
    OID(oidAppleCertExtAppleServerAuthenticationIDSProd, APPLE "6.27.4.2"),
    OID(oidAppleCertExtAppleServerAuthenticationAPNProdQA, APPLE "6.27.5.1"),
    OID(oidAppleCertExtAppleServerAuthenticationAPNProd, APPLE "6.27.5.2"),
    OID(oidAppleCertExtFMiPServerAuthProdQA, APPLE "6.27.6.1"),
    OID(oidAppleCertExtFMiPServerAuthProd, APPLE "6.27.6.2"),
    OID(oidAppleCertExtEscrowProxyServerAuthProdQA, APPLE "6.27.7.1"),
    OID(oidAppleCertExtEscrowProxyServerAuthProd, APPLE "6.27.7.2"),
    OID(oidAppleCertExtAST2DiagnosticsServerAuthProdQA, APPLE "6.27.8.1"),
    OID(oidAppleCertExtAST2DiagnosticsServerAuthProd, APPLE "6.27.8.2"),
    OID(oidAppleCertExtHomeKitServerAuth, APPLE "6.27.9"),
    OID(oidAppleCertExtAppleServerAuthenticationMMCSProdQA, APPLE "6.27.11.1"),
    OID(oidAppleCertExtAppleServerAuthenticationMMCSProd, APPLE "6.27.11.2"),
    OID(oidAppleCertExtAppleServerAuthenticationiCloudSetupProdQA, APPLE "6.27.15.1"),
    OID(oidAppleCertExtAppleServerAuthenticationiCloudSetupProd, APPLE "6.27.15.2"),
    OID(oidAppleCertExtAppleSMPEncryption, APPLE "6.30"),
    OID(oidAppleCertExtApplePPQSigningProdQA, APPLE "6.38.1"),
    OID(oidAppleCertExtApplePPQSigningProd, APPLE "6.38.2"),
    OID(oidAppleCertExtCryptoServicesExtEncryption, APPLE "6.39"),
    OID(oidAppleCertExtATVVPNProfileSigning, APPLE "6.43"),
    OID(oidMicrosoftSpcIndirectDataContext, "1.3.6.1.4.1.311.2.1.4"),
    OID(oidMicrosoftSpcSpOpusInfo, "1.3.6.1.4.1.311.2.1.12"),
    OID(oidMicrosoftSpcPEImageData, "1.3.6.1.4.1.311.2.1.15"),
    OID(oidExtendedKeyUsageMicrosoftSGC, "1.3.6.1.4.1.311.10.3.3"),
    OID(oidMSNTPrincipalName, "1.3.6.1.4.1.311.20.2.3"),
    OID(oidGoogleEmbeddedSignedCertificateTimestamp, "1.3.6.1.4.1.11129.2.4.2"),
    OID(oidGoogleOCSPSignedCertificateTimestamp, "1.3.6.1.4.1.11129.2.4.5"),
    OID(oidAuthorityInfoAccess, PKIX "1.1"),
    OID(oidQCStatements, PKIX "1.3"),
    OID(oidSubjectInfoAccess, PKIX "1.11"),
    OID(oidQtCps, PKIX "2.1"),
    OID(oidQtUNotice, PKIX "2.2"),
    OID(oidExtendedKeyUsageServerAuth, PKIX "3.1"),
    OID(oidExtendedKeyUsageClientAuth, PKIX "3.2"),
    OID(oidExtendedKeyUsageCodeSigning, PKIX "3.3"),
    OID(oidExtendedKeyUsageEmailProtection, PKIX "3.4"),
    OID(oidExtendedKeyUsageTimeStamping, PKIX "3.8"),
    OID(oidExtendedKeyUsageOCSPSigning, PKIX "3.9"),
    OID(oidQCSyntaxv1, PKIX "11.1"),
    OID(oidQCSyntaxv2, PKIX "11.2"),
    OID(oidAdOCSP, PKIX "48.1"),
    OID(oidOCSPNoCheck, PKIX "48.1.5"),
    OID(oidAdCAIssuer, PKIX "48.2"),
    OID(oidExtendedKeyUsageIPSec, "1.3.6.1.5.5.8.2.2"),
    OID(oidSha1, "1.3.14.3.2.26"),
    OID(oidSha1DsaOIW, "1.3.14.3.2.27"),
    OID(oidSha1DsaCommonOIW, "1.3.14.3.2.28"),
    OID(oidSha1RsaOIW, "1.3.14.3.2.29"),
    OID(oidX25519, "1.3.101.110"),
    OID(oidX448, "1.3.101.111"),
    OID(oidEd25519, "1.3.101.112"),
    OID(oidEd448, "1.3.101.113"),
    OID(oidAnsip224r1, "1.3.132.0.33"),
    OID(oidAnsip384r1, "1.3.132.0.34"),
    OID(oidAnsip521r1, "1.3.132.0.35"),
    OID(oidCommonName, "2.5.4.3"),
    OID(oidCountryName, "2.5.4.6"),
    OID(oidLocalityName, "2.5.4.7"),
    OID(oidStateOrProvinceName, "2.5.4.8"),
    OID(oidCollectiveStateOrProvinceName, "2.5.4.8.1"),
    OID(oidStreetAddress, "2.5.4.9"),
    OID(oidCollectiveStreetAddress, "2.5.4.9.1"),
    OID(oidOrganizationName, "2.5.4.10"),
    OID(oidCollectiveOrganizationName, "2.5.4.10.1"),
    OID(oidOrganizationalUnitName, "2.5.4.11"),
    OID(oidCollectiveOrganizationalUnitName, "2.5.4.11.1"),
    OID(oidDescription, "2.5.4.13"),
    OID(oidSubjectKeyIdentifier, "2.5.29.14"),
    OID(oidKeyUsage, "2.5.29.15"),
    OID(oidPrivateKeyUsagePeriod, "2.5.29.16"),
    OID(oidSubjectAltName, "2.5.29.17"),
    OID(oidIssuerAltName, "2.5.29.18"),
    OID(oidBasicConstraints, "2.5.29.19"),
    OID(oidNameConstraints, "2.5.29.30"),
    OID(oidCrlDistributionPoints, "2.5.29.31"),
    OID(oidCertificatePolicies, "2.5.29.32"),
    OID(oidAnyPolicy, "2.5.29.32.0"),
    OID(oidPolicyMappings, "2.5.29.33"),
    OID(oidAuthorityKeyIdentifier, "2.5.29.35"),
    OID(oidPolicyConstraints, "2.5.29.36"),
    OID(oidExtendedKeyUsage, "2.5.29.37"),
    OID(oidAnyExtendedKeyUsage, "2.5.29.37.0"),
    OID(oidInhibitAnyPolicy, "2.5.29.54"),
    OID(oidSha256, "2.16.840.1.101.3.4.2.1"),
    OID(oidSha384, "2.16.840.1.101.3.4.2.2"),
    OID(oidSha512, "2.16.840.1.101.3.4.2.3"),
    OID(oidSha224, "2.16.840.1.101.3.4.2.4"),
    OID(oidSHAKE256, "2.16.840.1.101.3.4.2.12"),
    OID(oidNetscapeCertType, "2.16.840.1.113730.1.1"),
    OID(oidExtendedKeyUsageNetscapeSGC, "2.16.840.1.113730.4.1"),
};

static void check_identifiers(void)
{
    const size_t count = sizeof(identifiers) / sizeof(identifiers[0]);

    for (size_t i = 0; i < count; i++) {
        char text[128];

        dotted(identifiers[i].oid, text, sizeof(text));
        check(strcmp(text, identifiers[i].value) == 0, __LINE__, identifiers[i].name);
        for (size_t j = 0; j < count; j++)
            CHECK(DEROidCompare(identifiers[i].oid, identifiers[j].oid) ==
                  (strcmp(identifiers[i].value, identifiers[j].value) == 0));
    }
    CHECK(!DEROidCompare(NULL, &oidRsa) && !DEROidCompare(&oidRsa, NULL));
}

/* Something written from the end to the front, which needs no lengths beforehand. */
struct writer {
    uint8_t bytes[2048];
    size_t at;
};

static void put(struct writer *writer, const void *bytes, size_t size)
{
    writer->at -= size;
    memcpy(writer->bytes + writer->at, bytes, size);
}

/* Closes the item whose content ends at "end". */
static void wrap(struct writer *writer, uint8_t tag, size_t end)
{
    const size_t length = end - writer->at;
    uint8_t head[4] = {tag, (uint8_t)length};
    size_t size = 2;

    if (length >= 256) {
        head[1] = 0x82;
        head[2] = (uint8_t)(length >> 8);
        head[3] = (uint8_t)length;
        size = 4;
    }
    else if (length >= 128) {
        head[1] = 0x81;
        head[2] = (uint8_t)length;
        size = 3;
    }
    put(writer, head, size);
}

static void put_item(struct writer *writer, uint8_t tag, const void *bytes, size_t size)
{
    const size_t end = writer->at;

    put(writer, bytes, size);
    wrap(writer, tag, end);
}

static void put_name(struct writer *writer, const char *name)
{
    const size_t end = writer->at;

    put_item(writer, ASN1_UTF8_STRING, name, strlen(name));
    put_item(writer, ASN1_OBJECT_ID, oidCommonName.data, oidCommonName.length);
    wrap(writer, 0x30, end);
    wrap(writer, 0x31, end);
    wrap(writer, 0x30, end);
}

static void put_extension(struct writer *writer, const DERItem *oid, bool critical,
                          const void *value, size_t size)
{
    const size_t end = writer->at;

    put_item(writer, ASN1_OCTET_STRING, value, size);
    if (critical)
        put_item(writer, ASN1_BOOLEAN, "\xFF", 1);
    put_item(writer, ASN1_OBJECT_ID, oid->data, oid->length);
    wrap(writer, 0x30, end);
}

static void put_algorithm(struct writer *writer, const DERItem *oid, const DERItem *parameter)
{
    const size_t end = writer->at;

    if (parameter != NULL)
        put_item(writer, ASN1_OBJECT_ID, parameter->data, parameter->length);
    put_item(writer, ASN1_OBJECT_ID, oid->data, oid->length);
    wrap(writer, 0x30, end);
}

/* A version 3 certificate. Nobody signed it: its key and signature are filler. */
static DERItem certificate(struct writer *writer)
{
    static const uint8_t constraints[] = {0x30, 0x06, 0x01, 0x01, 0xFF, 0x02, 0x01, 0x03};
    static const uint8_t names[] = "\x30\x0D\x82\x0B"
                                   "example.com";
    uint8_t filler[72] = {0};
    const size_t end = writer->at = sizeof(writer->bytes);
    size_t inner;

    memset(filler + 1, 0x42, sizeof(filler) - 1);
    put_item(writer, ASN1_BIT_STRING, filler, sizeof(filler));
    put_algorithm(writer, &oidSha256Ecdsa, NULL);
    const size_t body = writer->at;
    put_extension(writer, &oidSubjectAltName, false, names, sizeof(names) - 1);
    put_extension(writer, &oidBasicConstraints, true, constraints, sizeof(constraints));
    wrap(writer, 0x30, body);
    wrap(writer, 0xA3, body);
    inner = writer->at;
    filler[1] = 4;
    put_item(writer, ASN1_BIT_STRING, filler, 66);
    put_algorithm(writer, &oidEcPubKey, &oidEcPrime256v1);
    wrap(writer, 0x30, inner);
    put_name(writer, "Leaf");
    inner = writer->at;
    put_item(writer, ASN1_GENERALIZED_TIME, "20500101000000Z", 15);
    put_item(writer, ASN1_UTC_TIME, "260101000000Z", 13);
    wrap(writer, 0x30, inner);
    put_name(writer, "Root");
    put_algorithm(writer, &oidSha256Ecdsa, NULL);
    put_item(writer, ASN1_INTEGER, "\x01\x02", 2);
    inner = writer->at;
    put_item(writer, ASN1_INTEGER, "\x02", 1);
    wrap(writer, 0xA0, inner);
    wrap(writer, 0x30, body);
    wrap(writer, 0x30, end);
    return (DERItem){writer->bytes + writer->at, end - writer->at};
}

#define PARSE_AS(type, base, item, object)                                                         \
    DERParseSequenceToObject((item), (DERShort)DERNum##base##ItemSpecs, DER##base##ItemSpecs,      \
                             (object), sizeof(type), sizeof(type))
#define PARSE_CONTENT_AS(type, base, item, object)                                                 \
    DERParseSequenceContentToObject((item), (DERShort)DERNum##base##ItemSpecs,                     \
                                    DER##base##ItemSpecs, (object), sizeof(type), sizeof(type))

static void check_certificate(void)
{
    struct writer writer;
    const DERItem whole = certificate(&writer);
    DERSignedCertCrl outer;
    DERTBSCert body;
    DERValidity validity;
    DERSubjPubKeyInfo key;
    DERAlgorithmId algorithm;
    DERExtension extension;
    DERBasicConstraints constraints;
    DERSequence sequence;
    DERDecodedInfo item;
    DERTag tag;
    DERInt number = 0;
    DERBool truth = false;

    CHECK(PARSE_AS(DERSignedCertCrl, SignedCertCrl, &whole, &outer) == DR_Success);
    CHECK(PARSE_AS(DERTBSCert, TBSCert, &outer.tbs, &body) == DR_Success);
    CHECK(body.serialNum.length == 2 && memcmp(body.serialNum.data, "\x01\x02", 2) == 0);
    CHECK(body.issuer.length > 0 && body.subject.length > 0 && body.issuerID.data == NULL);
    CHECK(PARSE_CONTENT_AS(DERValidity, Validity, &body.validity, &validity) == DR_Success);
    CHECK(validity.notBefore.length == 15 && validity.notAfter.length == 17);
    CHECK(PARSE_CONTENT_AS(DERSubjPubKeyInfo, SubjPubKeyInfo, &body.subjectPubKey, &key) ==
          DR_Success);
    CHECK(PARSE_CONTENT_AS(DERAlgorithmId, AlgorithmId, &key.algId, &algorithm) == DR_Success);
    CHECK(DEROidCompare(&algorithm.oid, &oidEcPubKey));
    CHECK(algorithm.params.length == oidEcPrime256v1.length + 2);
    CHECK(DERDecodeSeqInit(&body.extensions, &tag, &sequence) == DR_Success);
    CHECK(tag == ASN1_CONSTR_SEQUENCE);
    CHECK(DERDecodeSeqNext(&sequence, &item) == DR_Success);
    CHECK(PARSE_CONTENT_AS(DERExtension, Extension, &item.content, &extension) == DR_Success);
    CHECK(DEROidCompare(&extension.extnID, &oidBasicConstraints));
    CHECK(DERParseBooleanWithDefault(&extension.critical, false, &truth) == DR_Success && truth);
    CHECK(PARSE_AS(DERBasicConstraints, BasicConstraints, &extension.extnValue, &constraints) ==
          DR_Success);
    CHECK(DERParseInteger(&constraints.pathLenConstraint, &number) == DR_Success && number == 3);
    CHECK(DERDecodeSeqNext(&sequence, &item) == DR_Success);
    CHECK(PARSE_CONTENT_AS(DERExtension, Extension, &item.content, &extension) == DR_Success);
    CHECK(DEROidCompare(&extension.extnID, &oidSubjectAltName) && extension.critical.data == NULL);
    CHECK(DERDecodeSeqNext(&sequence, &item) == DR_EndOfSequence);

    /* Cut anywhere, it is no certificate. */
    for (size_t size = 0; size < whole.length; size++) {
        DERItem cut = exact(whole.data, size);

        CHECK(PARSE_AS(DERSignedCertCrl, SignedCertCrl, &cut, &outer) == DR_DecodeError);
        free(cut.data);
    }
}

static bool write_seed(const char *folder, const char *name, const void *bytes, size_t size)
{
    char path[PATH_MAX];
    FILE *file;
    bool good;

    snprintf(path, sizeof(path), "%s/%s", folder, name);
    file = fopen(path, "wbx");
    if (file == NULL) {
        perror(path);
        return false;
    }
    good = fwrite(bytes, 1, size, file) == size;
    return fclose(file) == 0 && good;
}

static int write_seeds(const char *folder)
{
    static const char values[] = "\x02\x01\x05\x02\x09\x00\xFF\x01\x02\x03\x04\x05\x06\x07\x01\x01"
                                 "\xFF\x03\x02\x03\xA8\x1F\x81\x01\x00\x05\x00";
    static const char revoked[] = "\x30\x29\x02\x01\x01\x30\x00\x30\x00\x17\x01\x30\x17\x01\x31"
                                  "\x30\x14\x30\x12\x02\x01\x07\x17\x0D"
                                  "260101000000Z\xA0\x04\x30\x02\x30\x00";
    static const uint8_t filler[300] = {1};
    struct writer writer;
    const DERItem whole = certificate(&writer);
    bool good = write_seed(folder, "certificate", whole.data, whole.length);
    size_t end;

    good = write_seed(folder, "values", values, sizeof(values) - 1) && good;
    good = write_seed(folder, "revoked", revoked, sizeof(revoked) - 1) && good;
    end = writer.at = sizeof(writer.bytes);
    put_item(&writer, ASN1_INTEGER, "\x01\x00\x01", 3);
    put_item(&writer, ASN1_INTEGER, filler, 257);
    wrap(&writer, 0x30, end);
    good = write_seed(folder, "rsa", writer.bytes + writer.at, end - writer.at) && good;
    return good ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc == 3 && strcmp(argv[1], "seeds") == 0)
        return write_seeds(argv[2]);
    check_lengths();
    check_partial();
    check_tags();
    check_values();
    check_sequences();
    check_encoding();
    check_digests();
    check_identifiers();
    check_certificate();
    printf("libDER: %lu checks, %lu failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
