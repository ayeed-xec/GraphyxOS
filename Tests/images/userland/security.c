/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Security.framework as a program uses it: certificates, policies, random bytes and error texts.
 * The certificates are those of Tests/probes/security/certificates. Each answer is written as that
 * probe writes it and compared with the line macOS 26.3 gave (security-answers.h).
 *
 * Not compared, as the code is not built yet: the key of a certificate. The text of a policy holds
 * the description of a CFData, which macOS takes from Foundation.
 */

#include <CommonCrypto/CommonDigest.h>
#include <CoreFoundation/CFBundlePriv.h>
#include <CoreFoundation/CoreFoundation.h>
#include <Security/SecBase.h>
#include <Security/SecCertificate.h>
#include <Security/SecCertificateOIDs.h>
#include <Security/SecPolicy.h>
#include <Security/SecRandom.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../probes/security/certificates/vectors.h"
#include "check.h"
#include "security-answers.h"

#define SECURITY_BUNDLE "/System/Library/Frameworks/Security.framework"

static bool answer_seen[sizeof(answers) / sizeof(answers[0])];

static CFMutableStringRef empty(void)
{
    return CFStringCreateMutable(NULL, 0);
}

/* Compares a line with the answers of macOS, where each line stands once. */
static void note(CFStringRef line)
{
    static char bytes[4096];
    bool found = false;

    if (!CFStringGetCString(line, bytes, sizeof(bytes), kCFStringEncodingUTF8))
        bytes[0] = '\0';
    for (size_t i = 0; i < sizeof(answers) / sizeof(answers[0]); i++) {
        if (strcmp(bytes, answers[i]) == 0) {
            found = true;
            answer_seen[i] = true;
        }
    }
    if (!found)
        printf("security: macOS has no line: %s\n", bytes);
    CHECK(found);
}

static void note_format(CFStringRef format, ...) CF_FORMAT_FUNCTION(1, 2);
static void note_format(CFStringRef format, ...)
{
    va_list arguments;

    va_start(arguments, format);
    CFStringRef line = CFStringCreateWithFormatAndArguments(NULL, NULL, format, arguments);
    va_end(arguments);
    note(line);
    CFRelease(line);
}

static void append_hex(CFMutableStringRef out, CFDataRef data)
{
    const UInt8 *bytes = CFDataGetBytePtr(data);

    for (CFIndex i = 0; i < CFDataGetLength(data); i++)
        CFStringAppendFormat(out, NULL, CFSTR("%02x"), bytes[i]);
}

static CFComparisonResult compare_keys(const void *a, const void *b, void *context)
{
    (void)context;
    return CFStringCompare(a, b, 0);
}

/* The length of the data and its bytes, or their hash if they are many. */
static void append_data(CFMutableStringRef out, CFDataRef data)
{
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];

    CFStringAppendFormat(out, NULL, CFSTR("data:%ld:"), (long)CFDataGetLength(data));
    if (CFDataGetLength(data) <= 64) {
        append_hex(out, data);
        return;
    }
    CC_SHA256(CFDataGetBytePtr(data), (CC_LONG)CFDataGetLength(data), digest);
    CFDataRef hash = CFDataCreate(NULL, digest, sizeof(digest));
    CFStringAppend(out, CFSTR("sha256:"));
    append_hex(out, hash);
    CFRelease(hash);
}

/* The probe's way to write a value. */
static void append_value(CFMutableStringRef out, CFTypeRef value)
{
    if (value == NULL) {
        CFStringAppend(out, CFSTR("null"));
        return;
    }
    CFTypeID type = CFGetTypeID(value);
    if (type == CFBooleanGetTypeID()) {
        CFStringAppend(out, CFBooleanGetValue(value) ? CFSTR("true") : CFSTR("false"));
    }
    else if (type == CFStringGetTypeID()) {
        CFStringAppendFormat(out, NULL, CFSTR("\"%@\""), value);
    }
    else if (type == CFDateGetTypeID()) {
        CFStringAppendFormat(out, NULL, CFSTR("date:%.0f"), CFDateGetAbsoluteTime(value));
    }
    else if (type == CFNumberGetTypeID()) {
        double number = 0;

        CHECK(CFNumberGetValue(value, kCFNumberDoubleType, &number));
        CFStringAppendFormat(out, NULL, CFSTR("number:%.0f"), number);
    }
    else if (type == CFDataGetTypeID()) {
        append_data(out, value);
    }
    else if (type == CFURLGetTypeID()) {
        CFStringAppendFormat(out, NULL, CFSTR("url:%@"), CFURLGetString(value));
    }
    else if (type == CFArrayGetTypeID()) {
        CFStringAppend(out, CFSTR("["));
        for (CFIndex i = 0; i < CFArrayGetCount(value); i++) {
            if (i != 0)
                CFStringAppend(out, CFSTR(", "));
            append_value(out, CFArrayGetValueAtIndex(value, i));
        }
        CFStringAppend(out, CFSTR("]"));
    }
    else if (type == CFDictionaryGetTypeID()) {
        const void *keys[16];
        CFIndex count = CFDictionaryGetCount(value);

        if (count > 16)
            abort();
        CFDictionaryGetKeysAndValues(value, keys, NULL);
        CFMutableArrayRef sorted = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
        for (CFIndex i = 0; i < count; i++)
            CFArrayAppendValue(sorted, keys[i]);
        CFArraySortValues(sorted, CFRangeMake(0, count), compare_keys, NULL);
        CFStringAppend(out, CFSTR("{"));
        for (CFIndex i = 0; i < count; i++) {
            CFStringRef key = CFArrayGetValueAtIndex(sorted, i);

            CFStringAppendFormat(out, NULL, i != 0 ? CFSTR(", %@=") : CFSTR("%@="), key);
            append_value(out, CFDictionaryGetValue(value, key));
        }
        CFStringAppend(out, CFSTR("}"));
        CFRelease(sorted);
    }
    else {
        CFStringRef text = CFCopyDescription(value);

        CFStringAppend(out, text);
        CFRelease(text);
    }
}

/* Writes a value that was created, and releases it. */
static CFStringRef taken(CFTypeRef value)
{
    CFMutableStringRef out = empty();

    append_value(out, value);
    if (value != NULL)
        CFRelease(value);
    return CFAutorelease(out);
}

static CFStringRef serial(SecCertificateRef certificate)
{
    CFErrorRef error = NULL;
    CFDataRef data = SecCertificateCopySerialNumberData(certificate, &error);
    CFMutableStringRef out = empty();

    if (data == NULL || error != NULL) {
        CFStringAppend(out, CFSTR("no-serial"));
    }
    else {
        CFStringAppendFormat(out, NULL, CFSTR("%ld:"), (long)CFDataGetLength(data));
        append_hex(out, data);
    }
    if (data != NULL)
        CFRelease(data);
    if (error != NULL)
        CFRelease(error);
    return CFAutorelease(out);
}

static CFStringRef hex_taken(CFDataRef data)
{
    CFMutableStringRef out = empty();

    if (data == NULL) {
        CFStringAppend(out, CFSTR("null"));
    }
    else {
        append_hex(out, data);
        CFRelease(data);
    }
    return CFAutorelease(out);
}

static SecCertificateRef make(const void *bytes, size_t length)
{
    CFDataRef data = CFDataCreate(NULL, bytes, (CFIndex)length);
    SecCertificateRef certificate = SecCertificateCreateWithData(NULL, data);

    CFRelease(data);
    return certificate;
}

/* A certificate that is well formed. Nothing below makes sense without it. */
static SecCertificateRef make_good(const void *bytes, size_t length)
{
    SecCertificateRef certificate = make(bytes, length);

    CHECK(certificate != NULL);
    if (certificate == NULL)
        exit(finish("security"));
    return certificate;
}

/* "<cert(0x...) s: ..." with the address as the probe writes it. */
static CFStringRef description(SecCertificateRef certificate)
{
    CFStringRef text = CFCopyDescription(certificate);
    CFMutableStringRef out = CFStringCreateMutableCopy(NULL, 0, text);
    CFRange open = CFStringFind(out, CFSTR("(0x"), 0);
    CFRange close = CFStringFind(out, CFSTR(")"), 0);

    if (open.location != kCFNotFound && close.location > open.location)
        CFStringReplace(out, CFRangeMake(open.location + 1, close.location - open.location - 1),
                        CFSTR("<address>"));
    CFRelease(text);
    return CFAutorelease(out);
}

static void show(const char *name, const unsigned char *bytes, size_t length)
{
    SecCertificateRef certificate = make_good(bytes, length);
    CFStringRef common = NULL;
    CFArrayRef emails = NULL;
    OSStatus common_status = SecCertificateCopyCommonName(certificate, &common);
    OSStatus email_status = SecCertificateCopyEmailAddresses(certificate, &emails);
    CFDataRef data = SecCertificateCopyData(certificate);

    note_format(CFSTR("certificate case=%s description=%@"), name, description(certificate));
    note_format(CFSTR("names case=%s summary=%@ common-status=%d common=%@ email-status=%d "
                      "emails=%@"),
                name, taken(SecCertificateCopySubjectSummary(certificate)), (int)common_status,
                taken(common), (int)email_status, taken(emails));
    note_format(CFSTR("fields case=%s same-data=%d serial=%@ not-before=%@ not-after=%@"), name,
                data != NULL && (size_t)CFDataGetLength(data) == length &&
                    memcmp(CFDataGetBytePtr(data), bytes, length) == 0,
                serial(certificate), taken(SecCertificateCopyNotValidBeforeDate(certificate)),
                taken(SecCertificateCopyNotValidAfterDate(certificate)));
    note_format(CFSTR("normalized case=%s subject=%@ issuer=%@"), name,
                hex_taken(SecCertificateCopyNormalizedSubjectSequence(certificate)),
                hex_taken(SecCertificateCopyNormalizedIssuerSequence(certificate)));
    if (data != NULL)
        CFRelease(data);
    CFRelease(certificate);
}

static void certificates(void)
{
#define SHOW(name, vector) show(name, vector, sizeof(vector))
    SHOW("root", root_der);
    SHOW("rich", rich_der);
    SHOW("organisation", organisation_der);
    SHOW("unit", unit_der);
    SHOW("town", town_der);
    SHOW("empty-subject", empty_subject_der);
    SHOW("email-subject", email_subject_der);
    SHOW("unicode", unicode_der);
    SHOW("control", control_der);
    SHOW("ec-384", ec_384_der);
    SHOW("weak", weak_der);
#undef SHOW
}

static void identity(void)
{
    SecCertificateRef first = make_good(root_der, sizeof(root_der));
    SecCertificateRef second = make_good(root_der, sizeof(root_der));
    SecCertificateRef other = make_good(rich_der, sizeof(rich_der));
    CFDataRef data = CFDataCreate(NULL, root_der, sizeof(root_der));
    CFStringRef type = CFCopyTypeIDDescription(SecCertificateGetTypeID());

    note_format(CFSTR("type certificate=%@"), type);
    note_format(CFSTR("equal same-object=%d same-data=%d same-hash=%d other=%d data=%d"),
                first == second, CFEqual(first, second), CFHash(first) == CFHash(second),
                CFEqual(first, other), CFEqual(first, data));
    CFRelease(type);
    CFRelease(data);
    CFRelease(other);
    CFRelease(second);
    CFRelease(first);
}

/* root_der with `length` bytes at `offset` in place of `old` bytes. */
static void malformed(const char *name, size_t offset, size_t old, const void *bytes, size_t length)
{
    static unsigned char copy[2 * sizeof(root_der) + 16];
    size_t const size = sizeof(root_der) - old + length;

    memcpy(copy, root_der, offset);
    memcpy(copy + offset, bytes, length);
    memcpy(copy + offset + length, root_der + offset + old, sizeof(root_der) - offset - old);

    SecCertificateRef certificate = make(copy, size);
    if (certificate == NULL) {
        note_format(CFSTR("malformed case=%s made=0"), name);
        return;
    }
    SecCertificateRef good = make_good(root_der, sizeof(root_der));
    CFDataRef back = SecCertificateCopyData(certificate);
    note_format(CFSTR("malformed case=%s made=1 input=%lu kept=%ld equal-to-good=%d summary=%@ "
                      "serial=%@"),
                name, (unsigned long)size, (long)CFDataGetLength(back), CFEqual(certificate, good),
                taken(SecCertificateCopySubjectSummary(certificate)), serial(certificate));
    CFRelease(back);
    CFRelease(good);
    CFRelease(certificate);
}

static void malformed_certificates(void)
{
    static const unsigned char version_field[] = {0xa0, 0x03, 0x02, 0x01, 0x02};
    size_t const whole = sizeof(root_der);
    const unsigned char *version = memmem(root_der, whole, version_field, sizeof(version_field));
    const unsigned char padded[] = {0x30, 0x83, 0x00, root_der[2], root_der[3]};
    const unsigned char one_less = (unsigned char)(root_der[3] - 1);
    static const char text[] = "-----BEGIN CERTIFICATE-----";

    if (version == NULL || root_der[1] != 0x82)
        abort();
    size_t const number = (size_t)(version - root_der) + 4;
    size_t const serial_byte = number + 3;

    malformed("good", 0, 0, "", 0);
    malformed("empty", 0, whole, "", 0);
    malformed("one-byte", 1, whole - 1, "", 0);
    malformed("half", whole / 2, whole - whole / 2, "", 0);
    malformed("one-short", whole - 1, 1, "", 0);
    malformed("trailing-byte", whole, 0, "", 1);
    malformed("two-certificates", whole, 0, root_der, whole);
    malformed("text", 0, whole, text, strlen(text));
    malformed("outer-tag-set", 0, 1, "\x31", 1);
    malformed("outer-length-non-minimal", 0, 4, padded, sizeof(padded));
    malformed("outer-length-indefinite", 0, 4, "\x30\x80", 2);
    malformed("outer-length-ffff", 1, 3, "\x82\xff\xff", 3);
    malformed("outer-length-4-bytes-huge", 0, 4, "\x30\x84\xff\xff\xff\xff", 6);
    malformed("outer-length-8-bytes-huge", 0, 4, "\x30\x88\xff\xff\xff\xff\xff\xff\xff\xff", 10);
    malformed("outer-length-one-less", 3, 1, &one_less, 1);
    malformed("version-0", number, 1, "\x00", 1);
    malformed("version-1", number, 1, "\x01", 1);
    malformed("version-3", number, 1, "\x03", 1);
    malformed("version-255", number, 1, "\xff", 1);
    malformed("serial-zero", serial_byte, 1, "\x00", 1);
    malformed("serial-negative", serial_byte, 1, "\x80", 1);
    malformed("signature-changed", whole - 1, 1, "\x00", 1);
    /* The header says "not null"; macOS answers it all the same. */
    CFDataRef volatile none = NULL;
    note_format(CFSTR("null case=create-with-null made=%d"),
                SecCertificateCreateWithData(NULL, none) != NULL);
}

/* Writes a policy that was created, and releases it. */
static void policy(const char *check, const char *name, SecPolicyRef made)
{
    if (made == NULL) {
        note_format(CFSTR("%s case=%s made=0"), check, name);
        return;
    }
    note_format(CFSTR("%s case=%s made=1 properties=%@"), check, name,
                taken(SecPolicyCopyProperties(made)));
    CFRelease(made);
}

static SecPolicyRef with_name(CFStringRef identifier, CFStringRef name, bool client)
{
    CFMutableDictionaryRef properties = CFDictionaryCreateMutable(
        NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

    if (name != NULL)
        CFDictionarySetValue(properties, kSecPolicyName, name);
    if (client)
        CFDictionarySetValue(properties, kSecPolicyClient, kCFBooleanTrue);
    SecPolicyRef made = SecPolicyCreateWithProperties(identifier, properties);
    CFRelease(properties);
    return made;
}

static void policies(void)
{
    CFStringRef const host = CFSTR("host.example.test");
    SecPolicyRef basic = SecPolicyCreateBasicX509();
    SecPolicyRef server = SecPolicyCreateSSL(true, host);
    SecPolicyRef again = SecPolicyCreateSSL(true, host);
    SecPolicyRef elsewhere = SecPolicyCreateSSL(true, CFSTR("other.example.test"));
    CFStringRef type = CFCopyTypeIDDescription(SecPolicyGetTypeID());

    note_format(CFSTR("type policy=%@"), type);
    note_format(CFSTR("policy-equal same=%d same-hash=%d other-host=%d other-policy=%d"),
                CFEqual(server, again), CFHash(server) == CFHash(again), CFEqual(server, elsewhere),
                CFEqual(server, basic));
    policy("policy", "basic", basic);
    policy("policy", "ssl-server", server);
    CFRelease(type);
    CFRelease(again);
    CFRelease(elsewhere);
    policy("policy", "ssl-server-no-name", SecPolicyCreateSSL(true, NULL));
    policy("policy", "ssl-server-empty-name", SecPolicyCreateSSL(true, CFSTR("")));
    policy("policy", "ssl-server-trailing-dot",
           SecPolicyCreateSSL(true, CFSTR("host.example.test.")));
    policy("policy", "ssl-client", SecPolicyCreateSSL(false, host));
    policy("policy", "properties-ssl",
           with_name(kSecPolicyAppleSSL, CFSTR("a.example.test"), false));
    policy("policy", "properties-ssl-client",
           with_name(kSecPolicyAppleSSL, CFSTR("a.example.test"), true));

    const struct {
        const char *name;
        CFStringRef identifier;
        bool built;
    } identifiers[] = {
        {"basic", kSecPolicyAppleX509Basic, true},
        {"ssl", kSecPolicyAppleSSL, true},
        {"eap", kSecPolicyAppleEAP, true},
        {"ipsec", kSecPolicyAppleIPsec, true},
        {"code-signing", kSecPolicyAppleCodeSigning, true},
        {"time-stamping", kSecPolicyAppleTimeStamping, true},
        {"passbook", kSecPolicyApplePassbookSigning, true},
        {"unknown", CFSTR("9.9.9.9"), true},
        /* macOS makes these. Here they are refused until they work (ADR-520, ADR-526). */
        {"smime", kSecPolicyAppleSMIME, false},
        {"app-store-receipt", kSecPolicyMacAppStoreReceipt, false},
        {"id-validation", kSecPolicyAppleIDValidation, false},
        {"revocation", kSecPolicyAppleRevocation, false},
        {"pay-issuer", kSecPolicyApplePayIssuerEncryption, false},
    };
    for (size_t i = 0; i < sizeof(identifiers) / sizeof(identifiers[0]); i++) {
        SecPolicyRef made = SecPolicyCreateWithProperties(identifiers[i].identifier, NULL);

        note_format(CFSTR("policy-identifier case=%s value=%@"), identifiers[i].name,
                    identifiers[i].identifier);
        if (identifiers[i].built)
            policy("policy-from-identifier", identifiers[i].name, made);
        else
            CHECK(made == NULL);
    }
}

/* One property of a certificate, and those below it. */
static void property(const char *name, CFStringRef path, CFDictionaryRef entry)
{
    CFTypeRef value = CFDictionaryGetValue(entry, kSecPropertyKeyValue);
    CFStringRef type = CFDictionaryGetValue(entry, kSecPropertyKeyType);
    bool section = type != NULL && CFEqual(type, kSecPropertyTypeSection) && value != NULL &&
                   CFGetTypeID(value) == CFArrayGetTypeID();
    CFMutableStringRef text = empty();

    if (section)
        CFStringAppendFormat(text, NULL, CFSTR("%ld-items"), (long)CFArrayGetCount(value));
    else
        append_value(text, value);
    note_format(CFSTR("value case=%s path=%@ type=%@ label=\"%@\" localized=\"%@\" value=%@"), name,
                path, type, CFDictionaryGetValue(entry, kSecPropertyKeyLabel),
                CFDictionaryGetValue(entry, kSecPropertyKeyLocalizedLabel), text);
    CFRelease(text);
    for (CFIndex i = 0; section && i < CFArrayGetCount(value); i++) {
        CFStringRef next = CFStringCreateWithFormat(NULL, NULL, CFSTR("%@/%ld"), path, (long)i);

        property(name, next, CFArrayGetValueAtIndex(value, i));
        CFRelease(next);
    }
}

static CFArrayRef copy_sorted_keys(CFDictionaryRef values)
{
    const void *keys[64];
    CFIndex count = CFDictionaryGetCount(values);
    CFMutableArrayRef sorted = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);

    if (count > 64)
        abort();
    CFDictionaryGetKeysAndValues(values, keys, NULL);
    for (CFIndex i = 0; i < count; i++)
        CFArrayAppendValue(sorted, keys[i]);
    CFArraySortValues(sorted, CFRangeMake(0, count), compare_keys, NULL);
    return sorted;
}

/*
 * macOS answered while the certificates were valid. After the last day of one, the entry
 * "Expires" is called "Expired" and has no identifier (SecCertificateCopySummaryProperties).
 * That is checked here, and gives the values as they were before.
 */
static CFDictionaryRef copy_as_while_valid(SecCertificateRef certificate, CFDictionaryRef values)
{
    CFDateRef end = SecCertificateCopyNotValidAfterDate(certificate);
    CFMutableDictionaryRef before = CFDictionaryCreateMutableCopy(NULL, 0, values);
    bool over = CFDateGetAbsoluteTime(end) < CFAbsoluteTimeGetCurrent();
    CFDictionaryRef entry = CFDictionaryGetValue(values, CFSTR("Expired"));

    CHECK((entry != NULL) == over);
    CHECK(CFDictionaryContainsKey(values, kSecOIDInvalidityDate) != over);
    if (entry != NULL) {
        CFMutableDictionaryRef renamed = CFDictionaryCreateMutableCopy(NULL, 0, entry);

        CHECK(CFEqual(CFDictionaryGetValue(entry, kSecPropertyKeyLabel), CFSTR("Expired")));
        CHECK(CFEqual(CFDictionaryGetValue(entry, kSecPropertyKeyValue), end));
        CFDictionarySetValue(renamed, kSecPropertyKeyLabel, CFSTR("Expires"));
        CFDictionarySetValue(renamed, kSecPropertyKeyLocalizedLabel, CFSTR("Expires"));
        CFDictionaryRemoveValue(before, CFSTR("Expired"));
        CFDictionarySetValue(before, kSecOIDInvalidityDate, renamed);
        CFRelease(renamed);
    }
    CFRelease(end);
    return before;
}

static void values_of(const char *name, const void *bytes, size_t length)
{
    SecCertificateRef certificate = make_good(bytes, length);
    CFErrorRef error = NULL;
    CFDictionaryRef given = SecCertificateCopyValues(certificate, NULL, &error);

    CHECK(given != NULL && error == NULL);
    if (given != NULL) {
        CFDictionaryRef values = copy_as_while_valid(certificate, given);
        CFArrayRef keys = copy_sorted_keys(values);

        note_format(CFSTR("values case=%s count=%ld error=none"), name,
                    (long)CFDictionaryGetCount(values));
        for (CFIndex i = 0; i < CFArrayGetCount(keys); i++) {
            CFStringRef key = CFArrayGetValueAtIndex(keys, i);

            property(name, key, CFDictionaryGetValue(values, key));
        }
        CFRelease(keys);
        CFRelease(values);
        CFRelease(given);
    }
    CFRelease(certificate);
}

static void selected(const char *name, CFDictionaryRef values, CFErrorRef error)
{
    CHECK(values != NULL && error == NULL);
    if (values == NULL)
        return;
    CFArrayRef keys = copy_sorted_keys(values);
    CFStringRef joined = CFStringCreateByCombiningStrings(NULL, keys, CFSTR(","));

    note_format(CFSTR("select case=%s%@ error=none"), name, joined);
    CFRelease(joined);
    CFRelease(keys);
    CFRelease(values);
}

static void certificate_values(void)
{
    const void *wanted[] = {kSecOIDX509V1SerialNumber, kSecOIDCommonName, CFSTR("9.9.9.9")};
    CFErrorRef error = NULL;

    values_of("root", root_der, sizeof(root_der));
    values_of("rich", rich_der, sizeof(rich_der));
    values_of("empty-subject", empty_subject_der, sizeof(empty_subject_der));

    SecCertificateRef rich = make_good(rich_der, sizeof(rich_der));
    CFArrayRef asked = CFArrayCreate(NULL, wanted, 3, &kCFTypeArrayCallBacks);
    CFArrayRef none = CFArrayCreate(NULL, NULL, 0, &kCFTypeArrayCallBacks);
    selected("three-asked keys=", SecCertificateCopyValues(rich, asked, &error), error);
    selected("empty-list present=1 keys=", SecCertificateCopyValues(rich, none, &error), error);
    CFRelease(asked);
    CFRelease(none);

    CFStringRef brief = SecCertificateCopyShortDescription(NULL, rich, &error);
    CFStringRef full = SecCertificateCopyLongDescription(NULL, rich, &error);
    CHECK(brief != NULL && full != NULL && error == NULL && CFEqual(brief, full));
    note_format(CFSTR("short-description value=\"%@\" error=none"), brief);
    CFRelease(brief);
    CFRelease(full);

    /* The older names give what the newer ones give. */
    CFDataRef older = SecCertificateCopyNormalizedIssuerContent(rich, &error);
    CFDataRef newer = SecCertificateCopyNormalizedIssuerSequence(rich);
    CHECK(older != NULL && newer != NULL && error == NULL && CFEqual(older, newer));
    CFRelease(older);
    CFRelease(newer);
    older = SecCertificateCopyNormalizedSubjectContent(rich, &error);
    newer = SecCertificateCopyNormalizedSubjectSequence(rich);
    CHECK(older != NULL && newer != NULL && error == NULL && CFEqual(older, newer));
    CFRelease(older);
    CFRelease(newer);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    older = SecCertificateCopySerialNumber(rich, &error);
#pragma clang diagnostic pop
    newer = SecCertificateCopySerialNumberData(rich, NULL);
    CHECK(older != NULL && newer != NULL && error == NULL && CFEqual(older, newer));
    CFRelease(older);
    CFRelease(newer);
    CFRelease(rich);
}

/* The label of a certificate without a common name comes from another component, or from an
   email address. macOS was not asked; these follow Certificate::inferLabel(). */
static void labels(void)
{
#define LABEL(vector, expected)                                                                    \
    do {                                                                                           \
        SecCertificateRef certificate = make_good(vector, sizeof(vector));                         \
        CFStringRef label = SecCertificateCopyShortDescription(NULL, certificate, NULL);           \
        CHECK(label != NULL && CFEqual(label, CFSTR(expected)));                                   \
        CFRelease(label);                                                                          \
        CFRelease(certificate);                                                                    \
    } while (0)
    LABEL(organisation_der, "Only Unit");
    LABEL(unit_der, "Only Unit");
    LABEL(town_der, "XX");
    LABEL(empty_subject_der, "first@example.test");
    LABEL(email_subject_der, "only@example.test");
#undef LABEL
}

/* The texts that Apple's headers have beside the numbers, read from the framework's bundle. */
static void error_texts(void)
{
    static const struct {
        OSStatus status;
        const char *text;
    } known[] = {
        {errSecSuccess, "No error."},
        {errSecParam, "One or more parameters passed to a function were not valid."},
        {errSecItemNotFound, "The specified item could not be found in the keychain."},
        {errSecDecode, "Unable to decode the provided data."},
        {-67050, "code failed to satisfy specified code requirement(s)"},
        {errSecInternalComponent, "errSecInternalComponent"},
        {100002, "UNIX[No such file or directory]"},
        {12345, "OSStatus 12345"},
    };

    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
        CFStringRef text = SecCopyErrorMessageString(known[i].status, NULL);
        CFStringRef expected =
            CFStringCreateWithCString(NULL, known[i].text, kCFStringEncodingUTF8);
        char got[256] = "";

        if (text != NULL)
            CFStringGetCString(text, got, sizeof(got), kCFStringEncodingUTF8);
        if (text == NULL || !CFEqual(text, expected))
            printf("security: text of %d: %s\n", (int)known[i].status, got);
        CHECK(text != NULL && CFEqual(text, expected));
        if (text != NULL)
            CFRelease(text);
        CFRelease(expected);
    }

    CFURLRef url =
        CFURLCreateWithFileSystemPath(NULL, CFSTR(SECURITY_BUNDLE), kCFURLPOSIXPathStyle, true);
    CFBundleRef bundle = CFBundleCreate(NULL, url);
    CFRelease(url);
    CHECK(bundle != NULL);
    if (bundle == NULL)
        return;
    CHECK(CFBundleGetIdentifier(bundle) != NULL &&
          CFEqual(CFBundleGetIdentifier(bundle), CFSTR("com.apple.security")));
    /* By its name: this system has no preferred language, and the bundle's own is "English". */
    CFStringRef name = CFBundleCopyLocalizedStringForLocalization(bundle, CFSTR("06 03 55 04 03"),
                                                                  NULL, CFSTR("OID"), CFSTR("en"));
    CHECK(name != NULL && CFEqual(name, CFSTR("Common Name")));
    if (name != NULL)
        CFRelease(name);
    CFRelease(bundle);
}

/* How many X.509 certificates start in these bytes: two sequences and version 3. */
static size_t certificates_in(const unsigned char *bytes, size_t length)
{
    size_t found = 0;

    for (size_t i = 0; i + 13 <= length; i++)
        if (bytes[i] == 0x30 && bytes[i + 1] == 0x82 && bytes[i + 4] == 0x30 &&
            bytes[i + 5] == 0x82 && memcmp(&bytes[i + 8], "\xA0\x03\x02\x01\x02", 5) == 0)
            found++;
    return found;
}

/* No certificate is compiled into the framework (Docs/spec/Security-inventory.md). */
static void nothing_compiled_in(void)
{
    FILE *file = fopen(SECURITY_BUNDLE "/Versions/A/Security", "rb");
    unsigned char *bytes = malloc(16 << 20);
    size_t length = 0;

    CHECK(file != NULL && bytes != NULL);
    if (file != NULL && bytes != NULL)
        length = fread(bytes, 1, 16 << 20, file);
    CHECK(length > 100000 && length < 16 << 20);
    CHECK(certificates_in(root_der, sizeof(root_der)) == 1);
    CHECK(certificates_in(bytes, length) == 0);
    free(bytes);
    if (file != NULL)
        fclose(file);
}

static void random_bytes(void)
{
    unsigned char first[64] = {0};
    unsigned char second[64] = {0};
    unsigned char zero[64] = {0};

    CHECK(SecRandomCopyBytes(kSecRandomDefault, sizeof(first), first) == errSecSuccess);
    CHECK(SecRandomCopyBytes(kSecRandomDefault, sizeof(second), second) == errSecSuccess);
    CHECK(memcmp(first, second, sizeof(first)) != 0);
    CHECK(memcmp(first, zero, sizeof(first)) != 0);
    CHECK(SecRandomCopyBytes(kSecRandomDefault, 0, zero) == errSecSuccess);
}

int main(void)
{
    certificates();
    identity();
    malformed_certificates();
    policies();
    certificate_values();
    labels();
    error_texts();
    nothing_compiled_in();
    random_bytes();
    for (size_t i = 0; i < sizeof(answers) / sizeof(answers[0]); i++) {
        if (!answer_seen[i])
            printf("security: only macOS has: %s\n", answers[i]);
        CHECK(answer_seen[i]);
    }
    return finish("security");
}
