/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Security.framework as a program uses it: certificates, policies, random bytes and error texts.
 * The certificates are those of Tests/probes/security/certificates. Each answer is written as that
 * probe writes it and compared with the line macOS 26.3 gave (security-answers.h).
 *
 * Not compared, as the code is not built yet: the key of a certificate, SecCertificateCopyValues
 * and the short description. The text of a policy holds the description of a CFData, which macOS
 * takes from Foundation.
 */

#include <CoreFoundation/CoreFoundation.h>
#include <Security/SecBase.h>
#include <Security/SecCertificate.h>
#include <Security/SecPolicy.h>
#include <Security/SecRandom.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../../probes/security/certificates/vectors.h"
#include "check.h"
#include "security-answers.h"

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

static void random_and_errors(void)
{
    unsigned char first[64] = {0};
    unsigned char second[64] = {0};
    unsigned char zero[64] = {0};

    CHECK(SecRandomCopyBytes(kSecRandomDefault, sizeof(first), first) == errSecSuccess);
    CHECK(SecRandomCopyBytes(kSecRandomDefault, sizeof(second), second) == errSecSuccess);
    CHECK(memcmp(first, second, sizeof(first)) != 0);
    CHECK(memcmp(first, zero, sizeof(first)) != 0);
    CHECK(SecRandomCopyBytes(kSecRandomDefault, 0, zero) == errSecSuccess);

    CFStringRef text = SecCopyErrorMessageString(errSecParam, NULL);
    CHECK(text != NULL && CFStringGetLength(text) > 0);
    if (text != NULL)
        CFRelease(text);
}

int main(void)
{
    certificates();
    identity();
    malformed_certificates();
    policies();
    random_and_errors();
    for (size_t i = 0; i < sizeof(answers) / sizeof(answers[0]); i++) {
        if (!answer_seen[i])
            printf("security: only macOS has: %s\n", answers[i]);
        CHECK(answer_seen[i]);
    }
    return finish("security");
}
