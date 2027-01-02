/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Any bytes, read by every function of libDER that reads. What holds for each item:
 * libDER and reference.h agree on whether it is one, on its tag and on its content; what
 * was read encodes to the same bytes again; and nothing a template fills in points
 * outside the input. The input is a block of its own size, so ASan sees a step past it.
 *
 * With libFuzzer, or alone: FUZZ_ROUNDS changed copies of each seed from FUZZ_SEED.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libDER/DER_CertCrl.h>
#include <libDER/DER_Decode.h>
#include <libDER/DER_Encode.h>
#include <libDER/DER_Keys.h>
#include <libDER/asn1Types.h>
#include <libDER/oids.h>

#include "reference.h"

#define DEPTH 12

#define MUST(condition)                                                                            \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            fprintf(stderr, "libDER fuzz: %s:%d: %s\n", __FILE__, __LINE__, #condition);           \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

#if __BLOCKS__
/* What a block refers to. Linux has no blocks runtime, so none here is copied. */
void *_NSConcreteStackBlock[32];
#endif

struct template
{
    const DERItemSpec *specs;
    const DERSize *count;
    size_t size;
};

#define T(type, base)                                                                              \
    {                                                                                              \
        DER##base##ItemSpecs, &DERNum##base##ItemSpecs, sizeof(type)                               \
    }

static const struct template templates[] = {
    T(DERSignedCertCrl, SignedCertCrl),
    T(DERTBSCert, TBSCert),
    T(DERValidity, Validity),
    T(DERAttributeTypeAndValue, AttributeTypeAndValue),
    T(DERExtension, Extension),
    T(DERBasicConstraints, BasicConstraints),
    T(DERNameConstraints, NameConstraints),
    T(DERGeneralSubtree, GeneralSubtree),
    T(DERPrivateKeyUsagePeriod, PrivateKeyUsagePeriod),
    T(DERDistributionPoint, DistributionPoint),
    T(DERPolicyInformation, PolicyInformation),
    T(DERPolicyQualifierInfo, PolicyQualifierInfo),
    T(DERUserNotice, UserNotice),
    T(DERNoticeReference, NoticeReference),
    T(DERPolicyMapping, PolicyMapping),
    T(DERAccessDescription, AccessDescription),
    T(DERAuthorityKeyIdentifier, AuthorityKeyIdentifier),
    T(DEROtherName, OtherName),
    T(DERPolicyConstraints, PolicyConstraints),
    T(DERTBSCrl, TBSCrl),
    T(DERRevokedCert, RevokedCert),
    T(DERAlgorithmId, AlgorithmId),
    T(DERSubjPubKeyInfo, SubjPubKeyInfo),
    T(DERRSAPubKeyPKCS1, RSAPubKeyPKCS1),
    T(DERRSAPubKeyApple, RSAPubKeyApple),
    T(DERRSAPrivKeyCRT, RSAPrivKeyCRT),
};

static bool within(const DERItem *inner, const DERItem *outer)
{
    return inner->data >= outer->data && inner->length <= outer->length &&
           (size_t)(inner->data - outer->data) <= outer->length - inner->length;
}

static void read_values(const DERItem *content)
{
    DERSignedLong wide_signed = 0;
    DERSignedInt narrow_signed = 0;
    DERLong wide = 0;
    DERInt narrow = 0;
    DERBool truth = false;
    DERByte unused = 0;
    DERItem bits;
    DERReturn result, other;

    result = DERParseInteger64(content, &wide);
    other = DERParseInteger64Signed(content, &wide_signed);
    if (result == DR_Success && wide <= INT64_MAX)
        MUST(other == DR_Success && (DERLong)wide_signed == wide);
    if (other == DR_Success && wide_signed >= 0)
        MUST(result == DR_Success);
    MUST((DERParseInteger(content, &narrow) == DR_Success) ==
         (result == DR_Success && wide <= UINT32_MAX));
    MUST((DERParseIntegerSigned(content, &narrow_signed) == DR_Success) ==
         (other == DR_Success && wide_signed >= INT32_MIN && wide_signed <= INT32_MAX));

    result = DERParseBoolean(content, &truth);
    MUST((result == DR_Success) ==
         (content->length == 1 && (content->data[0] == 0 || content->data[0] == 0xFF)));
    (void)DERParseBooleanWithDefault(content, true, &truth);
    MUST(DERParseBitString(content, &bits, &unused) == DR_Success);
    MUST(bits.length == 0 || within(&bits, content));
    (void)DEROidCompare(content, &oidCommonName);
}

static void fill_templates(const DERItem *content)
{
    for (size_t t = 0; t < sizeof(templates) / sizeof(templates[0]); t++) {
        const struct template *template = &templates[t];
        const DERShort count = (DERShort) * template->count;
        /* A block of its own size, for ASan. */
        DERItem *object = malloc(template->size);
        DERItem *again = malloc(template->size);
        DERReturn result, other;

        MUST(object != NULL && again != NULL);
        result = DERParseSequenceContentToObject(content, count, template->specs, object,
                                                 template->size, template->size);
        other = DERParseSequenceContent(content, count, template->specs, again, template->size);
        MUST(result == other);
        MUST(memcmp(object, again, template->size) == 0);
        for (size_t i = 0; i < template->size / sizeof(DERItem); i++)
            MUST(object[i].data == NULL || within(&object[i], content));
        free(object);
        free(again);
    }
}

static void read_items(const DERItem *input, unsigned depth);

static void read_one(const DERItem *input, const DERDecodedInfo *item, unsigned depth)
{
    const size_t whole = (size_t)(item->content.data - input->data) + item->content.length;
    DERSize size = DERLengthOfItem(item->tag, item->content.length);
    DERByte *copy;

    MUST(within(&item->content, input));
    MUST(size == whole);
    copy = malloc(whole);
    MUST(copy != NULL);
    size = whole - 1;
    MUST(DEREncodeItem(item->tag, item->content.length, item->content.data, copy, &size) ==
         DR_BufOverflow);
    size = whole;
    MUST(DEREncodeItem(item->tag, item->content.length, item->content.data, copy, &size) ==
         DR_Success);
    MUST(size == whole && memcmp(copy, input->data, whole) == 0);
    free(copy);

    read_values(&item->content);
    fill_templates(&item->content);
    if (depth > 0)
        read_items(&item->content, depth - 1);
}

/* The items one after the other, as in the content of a sequence. */
static void read_items(const DERItem *input, unsigned depth)
{
    DERSequence sequence;
    DERDecodedInfo item;
    DERItem rest = *input;
    DERReturn result;
    size_t count = 0;

    MUST(DERDecodeSeqContentInit(input, &sequence) == DR_Success);
    while ((result = DERDecodeSeqNext(&sequence, &item)) == DR_Success) {
        struct reference expected;

        MUST(reference_read(rest.data, rest.length, &expected));
        MUST(item.tag == ((DERTag)expected.class_and_form << 56 | expected.number));
        MUST(item.content.data == rest.data + expected.header);
        MUST(item.content.length == expected.length);
        read_one(&rest, &item, depth);
        rest.data += expected.header + expected.length;
        rest.length -= expected.header + expected.length;
        count++;
    }
    if (result == DR_EndOfSequence) {
        MUST(rest.length == 0);
    }
    else {
        struct reference expected;

        MUST(!reference_read(rest.data, rest.length, &expected));
    }
#if __BLOCKS__
    size_t seen = 0, *const seen_by_block = &seen;
    DERReturn other = DERDecodeSequenceContentWithBlock(input, ^(DERDecodedInfo *each, bool *stop) {
      MUST(within(&each->content, input));
      ++*seen_by_block;
      *stop = false;
      return DR_Success;
    });
    MUST(seen == count);
    MUST(other == (result == DR_EndOfSequence ? DR_Success : result));
#endif
}

static void read_partly(const DERItem *input)
{
    DERDecodedInfo item, whole;
    DERSize length = 0;
    DERReturn result = DERDecodeItemPartialBufferGetLength(input, &item, &length);
    DERReturn strict = DERDecodeItem(input, &whole);

    if (result == DR_Success) {
        MUST(within(&item.content, input) && item.content.length <= length);
        MUST((strict == DR_Success) == (item.content.length == length));
    }
    else {
        MUST(strict != DR_Success);
    }
    MUST(DERDecodeItemPartialBuffer(input, &item, true) == result);
    MUST(DERDecodeItemPartialBuffer(input, &item, false) == strict);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    DERByte *copy = malloc(size > 0 ? size : 1);
    DERItem input = {copy, size};
    DERSequence sequence;
    DERTag tag;

    if (copy == NULL)
        return 0;
    if (size > 0)
        memcpy(copy, data, size);
    read_partly(&input);
    (void)DERDecodeSeqInit(&input, &tag, &sequence);
    read_items(&input, DEPTH);
    free(copy);
    return 0;
}

#ifdef FUZZ_ALONE
static uint64_t state;

static uint64_t next(void)
{
    state += 0x9E3779B97F4A7C15u;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9u;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBu;
    return z ^ (z >> 31);
}

int main(int argc, char **argv)
{
    static const uint8_t telling[] = {0x00, 0x01, 0x1F, 0x30, 0x7F, 0x80, 0x81, 0x82, 0x88, 0xFF};
    const char *rounds_text = getenv("FUZZ_ROUNDS");
    const char *seed_text = getenv("FUZZ_SEED");
    const unsigned long rounds = rounds_text != NULL ? strtoul(rounds_text, NULL, 10) : 20000;
    unsigned long inputs = 0;

    state = seed_text != NULL ? strtoull(seed_text, NULL, 10) : 1;
    for (int i = 1; i < argc; i++) {
        uint8_t seed[4096], changed[4096];
        FILE *file = fopen(argv[i], "rb");
        size_t size;

        if (file == NULL) {
            perror(argv[i]);
            return 1;
        }
        size = fread(seed, 1, sizeof(seed), file);
        fclose(file);
        LLVMFuzzerTestOneInput(seed, size);
        for (unsigned long round = 0; round < rounds && size > 0; round++) {
            size_t length = size;

            memcpy(changed, seed, size);
            for (uint64_t n = next() % 4 + 1; n > 0; n--) {
                uint64_t r = next();
                changed[r % size] =
                    (r >> 32) % 2 == 0 ? telling[(r >> 40) % sizeof(telling)] : (uint8_t)(r >> 48);
            }
            if (next() % 8 == 0)
                length = next() % (size + 1);
            LLVMFuzzerTestOneInput(changed, length);
            inputs++;
        }
    }
    printf("libDER fuzz: %lu changed inputs\n", inputs);
    return 0;
}
#endif
