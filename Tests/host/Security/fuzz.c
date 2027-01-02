/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Any bytes as a certificate, and every function of Security that reads one. What holds
 * for each certificate that is made: its bytes are the input's, it makes the same
 * certificate again from its bytes and from its PEM form, and a question gets the same
 * answer twice. The input is a block of its own size, so ASan sees a step past it, and
 * LeakSanitizer sees what a function forgets to release.
 *
 * With libFuzzer, or alone: FUZZ_ROUNDS changed copies of each seed from FUZZ_SEED.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <CoreFoundation/CoreFoundation.h>
#include <Security/SecBase64.h>
#include <Security/SecCertificateInternal.h>
#include <Security/SecCertificatePriv.h>
#include <Security/SecFramework.h>
#include <Security/SecPolicyPriv.h>

#define MUST(condition)                                                                            \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            fprintf(stderr, "Security fuzz: %s:%d: %s\n", __FILE__, __LINE__, #condition);         \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

/*
 * The header declares these for macOS only, where it leaves out the structures of the
 * extensions, which SecCertificateInternal.h gives.
 */
CFStringRef SecCertificateCopyLongDescription(CFAllocatorRef, SecCertificateRef, CFErrorRef *);
CFStringRef SecCertificateCopyShortDescription(CFAllocatorRef, SecCertificateRef, CFErrorRef *);
CFDataRef SecCertificateCopyNormalizedIssuerContent(SecCertificateRef, CFErrorRef *);
CFDataRef SecCertificateCopyNormalizedSubjectContent(SecCertificateRef, CFErrorRef *);
CFDictionaryRef SecCertificateCopyValues(SecCertificateRef, CFArrayRef, CFErrorRef *);

static void drop(CFTypeRef value)
{
    if (value != NULL) {
        CFRelease(value);
    }
}

typedef CFTypeRef (*copy_function)(SecCertificateRef);

/* Each gives its caller one reference. */
static const copy_function copies[] = {
#define COPY(name) (copy_function) SecCertificateCopy##name
    COPY(Data),
    COPY(SubjectSummary),
    COPY(NormalizedIssuerSequence),
    COPY(NormalizedSubjectSequence),
    COPY(NotValidBeforeDate),
    COPY(NotValidAfterDate),
    COPY(AttributeDictionary),
    COPY(PEMRepresentation),
    COPY(RFC822NamesFromSubject),
    COPY(RFC822NamesFromSAN),
    COPY(DNSNamesFromSAN),
    COPY(IPAddressDatas),
    COPY(QualifiedCertificateStatements),
    COPY(AnchorLookupKey),
    COPY(SHA1Digest),
    COPY(IssuerSHA1Digest),
    COPY(IssuerSHA256Digest),
    COPY(SHA256Digest),
    COPY(PublicKeySHA1Digest),
    COPY(PublicKeySHA256Digest),
    COPY(SubjectPublicKeyInfoSHA1Digest),
    COPY(SubjectPublicKeyInfoSHA256Digest),
    COPY(DNSNames),
    COPY(NTPrincipalNames),
    COPY(KeychainItem),
    COPY(IssuerSummary),
    COPY(SubjectString),
    COPY(IssuerSequence),
    COPY(SubjectSequence),
    COPY(IPAddresses),
    COPY(RFC822Names),
    COPY(URIs),
    COPY(CommonNames),
    COPY(Organization),
    COPY(OrganizationalUnit),
    COPY(Country),
    COPY(CompanyName),
    COPY(ExtendedKeyUsage),
    COPY(SignedCertificateTimestamps),
    COPY(PrecertTBS),
    COPY(iAPAuthCapabilities),
    COPY(ComponentType),
    COPY(ComponentAttributes),
#undef COPY
};

/* Each gives a reference that the certificate keeps. */
static const copy_function gets[] = {
#define GET(name) (copy_function) SecCertificateGet##name
    GET(CRLDistributionPoints),    GET(CAIssuers),    GET(PermittedSubtrees),
    GET(ExcludedSubtrees),         GET(SHA1Digest),   GET(NormalizedIssuerContent),
    GET(NormalizedSubjectContent), GET(SubjectKeyID), GET(AuthorityKeyID),
    GET(OCSPResponders),
#undef GET
};

static CFStringRef const extensions[] = {
    CFSTR("2.5.29.14"),
    CFSTR("2.5.29.15"),
    CFSTR("2.5.29.17"),
    CFSTR("2.5.29.19"),
    CFSTR("2.5.29.35"),
    CFSTR("1.3.6.1.5.5.7.1.1"),
    CFSTR("1.2.840.113635.100.6.1.13"),
    CFSTR("1.2.840.113635.100.6.71.1"),
};

static OSStatus general_name(void *context, SecCEGeneralNameType type, const DERItem *name)
{
    unsigned *sum = context;

    *sum += (unsigned)type;
    for (DERSize i = 0; i < name->length; i++) {
        *sum += name->data[i];
    }
    return errSecSuccess;
}

static void item(const DERItem *value, unsigned *sum)
{
    if (value != NULL && value->data != NULL) {
        for (DERSize i = 0; i < value->length; i++) {
            *sum += value->data[i];
        }
    }
}

static void plain_questions(SecCertificateRef certificate)
{
    unsigned sum = 0;
    const SecCECertificatePolicies *policies;
    const SecCEPolicyMappings *mappings;
    const SecCEBasicConstraints *basic;
    const SecCEPolicyConstraints *constraints;
    const SecCEInhibitAnyPolicy *inhibit;
    const DERAlgorithmId *algorithm;
    CFAbsoluteTime before = SecCertificateNotValidBefore(certificate);
    CFAbsoluteTime after = SecCertificateNotValidAfter(certificate);
    CFAbsoluteTime date = 0;
    CFErrorRef error = NULL;

    MUST(SecCertificateIsValid(certificate, before) == (before <= after));
    sum += SecCertificateHasSubject(certificate);
    sum += SecCertificateHasCriticalSubjectAltName(certificate);
    sum += SecCertificateHasUnknownCriticalExtension(certificate);
    sum += SecCertificateHasOCSPNoCheckMarkerExtension(certificate);
    sum += SecCertificateIsWeakHash(certificate);
    sum += (unsigned)SecCertificateVersion(certificate);
    sum += SecCertificateGetKeyUsage(certificate);
    sum += (unsigned)SecCertificateGetSignatureHashAlgorithm(certificate);
    sum += (unsigned)SecCertificateGetiAuthVersion(certificate);
    sum += (unsigned)SecCertificateGetUnparseableKnownExtension(certificate);
    sum += (unsigned)SecCertificateGetDuplicateExtension(certificate);
    sum += SecCertificateGetDeveloperIDDate(certificate, &date, &error);
    drop(error);

    item(SecCertificateGetPublicKeyData(certificate), &sum);
    algorithm = SecCertificateGetPublicKeyAlgorithm(certificate);
    if (algorithm != NULL) {
        item(&algorithm->oid, &sum);
        item(&algorithm->params, &sum);
    }
    if (SecCertificateGetSubjectAltName(certificate) != NULL) {
        item(SecCertificateGetSubjectAltName(certificate), &sum);
        (void)SecCertificateParseGeneralNames(SecCertificateGetSubjectAltName(certificate), &sum,
                                              general_name);
    }
    basic = SecCertificateGetBasicConstraints(certificate);
    if (basic != NULL) {
        sum += basic->present + basic->critical + basic->isCA + basic->pathLenConstraint;
    }
    constraints = SecCertificateGetPolicyConstraints(certificate);
    if (constraints != NULL) {
        sum += constraints->requireExplicitPolicy + constraints->inhibitPolicyMapping;
    }
    inhibit = SecCertificateGetInhibitAnyPolicySkipCerts(certificate);
    if (inhibit != NULL) {
        sum += inhibit->skipCerts;
    }
    policies = SecCertificateGetCertificatePolicies(certificate);
    if (policies != NULL && policies->present) {
        for (size_t i = 0; i < policies->numPolicies; i++) {
            item(&policies->policies[i].policyIdentifier, &sum);
            item(&policies->policies[i].policyQualifiers, &sum);
        }
    }
    mappings = SecCertificateGetPolicyMappings(certificate);
    if (mappings != NULL && mappings->present) {
        for (size_t i = 0; i < mappings->numMappings; i++) {
            item(&mappings->mappings[i].issuerDomainPolicy, &sum);
            item(&mappings->mappings[i].subjectDomainPolicy, &sum);
        }
    }
    *(volatile unsigned *)&sum;
}

static void questions_with_arguments(SecCertificateRef certificate)
{
    CFTypeRef value = NULL;
    CFErrorRef error = NULL;

    (void)SecCertificateCopyCommonName(certificate, (CFStringRef *)&value);
    drop(value);
    value = NULL;
    (void)SecCertificateCopyEmailAddresses(certificate, (CFArrayRef *)&value);
    drop(value);

#define ASK(call)                                                                                  \
    do {                                                                                           \
        error = NULL;                                                                              \
        value = call;                                                                              \
        drop(value);                                                                               \
        drop(error);                                                                               \
    } while (0)
    ASK(SecCertificateCopySerialNumberData(certificate, &error));
    ASK(SecCertificateCopyNormalizedIssuerContent(certificate, &error));
    ASK(SecCertificateCopyNormalizedSubjectContent(certificate, &error));
    ASK(SecCertificateCopyLongDescription(NULL, certificate, &error));
    ASK(SecCertificateCopyShortDescription(NULL, certificate, &error));
    ASK(SecCertificateCopyValues(certificate, NULL, &error));
#undef ASK
    drop(SecCertificateCopySummaryProperties(certificate, 0));
    drop(SecCertificateCopySummaryProperties(certificate, 1e9));
    for (int type = 0; type < 4; type++) {
        drop(SecCertificateCopyiAPSWAuthCapabilities(certificate,
                                                     (SeciAPSWAuthCapabilitiesType)type));
    }
    for (size_t i = 0; i < sizeof(extensions) / sizeof(extensions[0]); i++) {
        bool critical = false;

        drop(SecCertificateCopyExtensionValue(certificate, extensions[i], &critical));
        (void)SecCertificateHasMarkerExtension(certificate, extensions[i]);
        (void)SecCertificateGetExtensionValue(certificate, extensions[i]);
    }
}

/* A marker with a value of each type that a caller can expect, and the texts of a name. */
static void markers_and_names(SecCertificateRef certificate)
{
    static const uint8_t bytes[] = {1, 2, 3};
    static uint8_t common_name[] = {0x55, 0x04, 0x03};
    DERItem attribute = {common_name, sizeof(common_name)};
    CFDataRef data = CFDataCreate(NULL, bytes, sizeof(bytes));
    CFTypeRef expected[] = {CFSTR("3"), CFSTR("prod"), data, kCFBooleanTrue};

    for (size_t i = 0; i < sizeof(extensions) / sizeof(extensions[0]); i++)
        for (size_t j = 0; j < sizeof(expected) / sizeof(expected[0]); j++) {
            CFDictionaryRef marker = CFDictionaryCreate(
                NULL, (const void **)&extensions[i], &expected[j], 1,
                &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

            (void)SecCertificateHasMarkerExtension(certificate, marker);
            CFRelease(marker);
        }
    CFRelease(data);
    drop(SecCertificateCopySubjectAttributeValue(certificate, &attribute));
    drop(CFCopyDescription(certificate));
}

static void again(SecCertificateRef certificate, const uint8_t *bytes)
{
    CFIndex length = SecCertificateGetLength(certificate);
    CFDataRef data = SecCertificateCopyData(certificate);
    CFStringRef pem = SecCertificateCopyPEMRepresentation(certificate);
    SecCertificateRef second;
    CFDataRef text;
    CFDictionaryRef attributes;

    MUST(memcmp(SecCertificateGetBytePtr(certificate), bytes, (size_t)length) == 0);
    MUST(data != NULL && CFDataGetLength(data) == length);
    second = SecCertificateCreateWithData(NULL, data);
    MUST(second != NULL && CFEqual(second, certificate));
    MUST(CFHash(second) == CFHash(certificate));
    CFRelease(second);
    CFRelease(data);

    MUST(pem != NULL);
    text = CFStringCreateExternalRepresentation(NULL, pem, kCFStringEncodingASCII, 0);
    MUST(text != NULL);
    second = SecCertificateCreateWithPEM(NULL, text);
    MUST(second != NULL && CFEqual(second, certificate));
    CFRelease(second);
    CFRelease(text);
    CFRelease(pem);

    attributes = SecCertificateCopyAttributeDictionary(certificate);
    if (attributes != NULL) {
        second = SecCertificateCreateFromAttributeDictionary(attributes);
        MUST(second != NULL && CFEqual(second, certificate));
        CFRelease(second);
        CFRelease(attributes);
    }
}

static void one_certificate(const uint8_t *bytes, size_t size)
{
    SecCertificateRef certificate = SecCertificateCreateWithBytes(NULL, bytes, (CFIndex)size);

    if (certificate == NULL) {
        return;
    }
    MUST(SecCertificateGetLength(certificate) <= (CFIndex)size);
    again(certificate, bytes);
    for (size_t i = 0; i < sizeof(copies) / sizeof(copies[0]); i++) {
        CFTypeRef first = copies[i](certificate);
        CFTypeRef second = copies[i](certificate);

        MUST((first == NULL) == (second == NULL));
        MUST(first == NULL || CFEqual(first, second));
        drop(first);
        drop(second);
    }
    for (size_t i = 0; i < sizeof(gets) / sizeof(gets[0]); i++) {
        MUST(gets[i](certificate) == gets[i](certificate));
    }
    plain_questions(certificate);
    markers_and_names(certificate);
    questions_with_arguments(certificate);
    CFRelease(certificate);
}

/* The same bytes as the text that other functions of the framework read. */
static void one_text(const uint8_t *bytes, size_t size)
{
    CFDataRef data = CFDataCreate(NULL, bytes, (CFIndex)size);
    CFStringRef text =
        CFStringCreateWithBytes(NULL, bytes, (CFIndex)size, kCFStringEncodingUTF8, false);
    SecCertificateRef certificate = SecCertificateCreateWithPEM(NULL, data);
    DERItem name = {(DERByte *)(uintptr_t)bytes, size};

    drop(certificate);
    drop(SecDistinguishedNameCopyNormalizedContent(data));
    drop(SecDistinguishedNameCopyNormalizedSequence(data));
    drop(SecCertificateCopyOrganizationFromX501NameContent(&name));
    drop(SecDERItemCopyOIDDecimalRepresentation(NULL, &name));
    if (text != NULL) {
        CFDataRef oid = SecCertificateCreateOidDataFromString(NULL, text);

        (void)SecCertificateIsOidString(text);
        (void)SecFrameworkIsIPAddress(text);
        (void)SecFrameworkIsDNSName(text);
        drop(SecFrameworkCopyIPAddressData(text));
        drop(oid);
        CFRelease(text);
    }
    CFRelease(data);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    uint8_t *bytes = malloc(size != 0 ? size : 1);

    MUST(bytes != NULL);
    memcpy(bytes, data, size);
    one_certificate(bytes, size);
    one_text(bytes, size);
    free(bytes);
    return 0;
}

#ifdef FUZZ_ALONE
static uint64_t state;

static uint64_t next(void)
{
    uint64_t z = state += 0x9E3779B97F4A7C15u;

    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9u;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBu;
    return z ^ (z >> 31);
}

/*
 * A string of a certificate starts where the one before it ends, and a caller's buffer is
 * bytes, so CoreFoundation has to read and write UTF-16 and UTF-32 at every address; UBSan
 * sees an access that claims to be aligned. The text is longer than the pieces it is written in.
 */
static void text_at_any_address(void)
{
    static const UniChar plain[] = {'G', 'r', 'a', 'p', 'h'};
    static const UniChar wide[] = {'G', 0x00E9, 0x4E2D, 0xD83D, 0xDE00};
    static const CFStringEncoding encodings[] = {
        kCFStringEncodingUTF16, kCFStringEncodingUTF16BE, kCFStringEncodingUTF16LE,
        kCFStringEncodingUTF32, kCFStringEncodingUTF32BE, kCFStringEncodingUTF32LE,
    };
    UniChar characters[700];
    const CFIndex length = sizeof(characters) / sizeof(characters[0]);

    for (size_t i = 0; i < 2 * sizeof(encodings) / sizeof(encodings[0]); i++) {
        CFStringEncoding encoding = encodings[i / 2];
        CFStringRef text;
        CFDataRef bytes;
        size_t size;

        for (CFIndex c = 0; c < length; c++) {
            characters[c] = (i % 2 == 0 ? plain : wide)[c % 5];
        }
        text = CFStringCreateWithCharacters(NULL, characters, length);
        bytes = CFStringCreateExternalRepresentation(NULL, text, encoding, 0);
        size = (size_t)CFDataGetLength(bytes);
        for (size_t offset = 0; offset < 4; offset++) {
            _Alignas(4) uint8_t room[4 * (700 + 1) + 4];
            CFIndex used = 0;
            CFStringRef read;

            MUST(offset + size <= sizeof(room));
            MUST(CFStringGetBytes(text, CFRangeMake(0, length), encoding, 0, true, room + offset,
                                  (CFIndex)(sizeof(room) - offset), &used) == length);
            MUST((size_t)used == size && memcmp(room + offset, CFDataGetBytePtr(bytes), size) == 0);
            read = CFStringCreateWithBytes(NULL, room + offset, (CFIndex)size, encoding, true);
            MUST(read != NULL && CFEqual(read, text));
            CFRelease(read);
        }
        CFRelease(bytes);
        CFRelease(text);
    }
}

int main(int argc, char **argv)
{
    static const uint8_t telling[] = {0x00, 0x01, 0x1F, 0x30, 0x7F, 0x80, 0x81, 0x82, 0x88, 0xFF};
    const char *rounds_text = getenv("FUZZ_ROUNDS");
    const char *seed_text = getenv("FUZZ_SEED");
    unsigned long rounds = rounds_text != NULL ? strtoul(rounds_text, NULL, 10) : 1000;
    unsigned long inputs = 0;

    text_at_any_address();
    state = seed_text != NULL ? strtoull(seed_text, NULL, 10) : 1;
    for (int i = 1; i < argc; i++) {
        uint8_t seed[8192], changed[8192];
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
            memcpy(changed, seed, size);
            for (uint64_t n = next() % 4 + 1; n > 0; n--) {
                uint64_t r = next();

                changed[r % size] =
                    (r >> 32) % 2 == 0 ? telling[(r >> 40) % sizeof(telling)] : (uint8_t)(r >> 48);
            }
            LLVMFuzzerTestOneInput(changed, next() % 8 == 0 ? next() % (size + 1) : size);
            inputs++;
        }
    }
    printf("Security fuzz: %d seeds, %lu changed inputs\n", argc - 1, inputs);
    return 0;
}
#endif
