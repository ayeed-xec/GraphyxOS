// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "../security.h"
#include "vectors.h"

struct certificate_case {
    const char *name;
    NSData *data;
};

static id make(NSData *data)
{
    return CFBridgingRelease(SecCertificateCreateWithData(NULL, (__bridge CFDataRef)data));
}

static NSData *patched(NSData *data, NSUInteger offset, const void *bytes, NSUInteger length)
{
    NSMutableData *copy = [data mutableCopy];
    [copy replaceBytesInRange:NSMakeRange(offset, length) withBytes:bytes];
    return copy;
}

static NSData *replaced(NSData *data, NSUInteger old_length, const void *bytes, NSUInteger length)
{
    NSMutableData *copy = [data mutableCopy];
    [copy replaceBytesInRange:NSMakeRange(0, old_length) withBytes:bytes length:length];
    return copy;
}

static NSString *key_text(id certificate)
{
    SecKeyRef key = SecCertificateCopyKey((__bridge SecCertificateRef)certificate);
    if (key == NULL)
        return @"null";
    NSString *result = [NSString stringWithFormat:@"block-size:%zu", SecKeyGetBlockSize(key)];
    CFRelease(key);
    return result;
}

static NSString *serial_text(id certificate)
{
    CFErrorRef error = NULL;
    NSData *serial = take_data(
        SecCertificateCopySerialNumberData((__bridge SecCertificateRef)certificate, &error));
    NSError *problem = take_error(error);
    return problem == nil ? bytes_text(serial) : error_text(problem);
}

static NSString *summary_text(id certificate)
{
    return value_text(CFBridgingRelease(
        SecCertificateCopySubjectSummary((__bridge SecCertificateRef)certificate)));
}

static void show(const char *name, NSData *data)
{
    id const certificate = make(data);
    SecCertificateRef const ref = (__bridge SecCertificateRef)certificate;
    CFStringRef common = NULL;
    CFArrayRef emails = NULL;
    OSStatus const common_status = SecCertificateCopyCommonName(ref, &common);
    OSStatus const email_status = SecCertificateCopyEmailAddresses(ref, &emails);
    probe_note("certificate", "case=%s description=%s", name, text(value_text(certificate)));
    probe_note("names", "case=%s summary=%s common-status=%d common=%s email-status=%d emails=%s",
               name, text(summary_text(certificate)), (int)common_status,
               text(value_text(CFBridgingRelease(common))), (int)email_status,
               text(value_text(CFBridgingRelease(emails))));
    probe_note("fields", "case=%s same-data=%d serial=%s key=%s not-before=%s not-after=%s", name,
               [take_data(SecCertificateCopyData(ref)) isEqualToData:data],
               text(serial_text(certificate)), text(key_text(certificate)),
               text(value_text(CFBridgingRelease(SecCertificateCopyNotValidBeforeDate(ref)))),
               text(value_text(CFBridgingRelease(SecCertificateCopyNotValidAfterDate(ref)))));
    NSData *const subject = take_data(SecCertificateCopyNormalizedSubjectSequence(ref));
    NSData *const issuer = take_data(SecCertificateCopyNormalizedIssuerSequence(ref));
    probe_note("normalized", "case=%s subject=%s issuer=%s", name,
               subject != nil ? text(hex(subject)) : "null",
               issuer != nil ? text(hex(issuer)) : "null");
}

static void entry(const char *name, NSString *path, NSDictionary *property)
{
    id const value = property[(__bridge NSString *)kSecPropertyKeyValue];
    NSString *const type = property[(__bridge NSString *)kSecPropertyKeyType];
    NSString *const label = property[(__bridge NSString *)kSecPropertyKeyLabel];
    NSString *const local = property[(__bridge NSString *)kSecPropertyKeyLocalizedLabel];
    BOOL const section = [type isEqual:(__bridge NSString *)kSecPropertyTypeSection] &&
                         [value isKindOfClass:[NSArray class]];
    probe_note("value", "case=%s path=%s type=%s label=\"%s\" localized=\"%s\" value=%s", name,
               text(path), text(type), text(label), text(local),
               section
                   ? text([NSString stringWithFormat:@"%lu-items", (unsigned long)[value count]])
                   : text(value_text(value)));
    if (!section)
        return;
    NSUInteger index = 0;
    for (id item in value) {
        NSString *const next = [path stringByAppendingFormat:@"/%lu", (unsigned long)index++];
        if ([item isKindOfClass:[NSDictionary class]])
            entry(name, next, item);
        else
            probe_note("value", "case=%s path=%s bare=%s", name, text(next),
                       text(value_text(item)));
    }
}

static void show_values(const char *name, NSData *data)
{
    CFErrorRef error = NULL;
    NSDictionary *const values = CFBridgingRelease(
        SecCertificateCopyValues((__bridge SecCertificateRef)make(data), NULL, &error));
    probe_note("values", "case=%s count=%lu %s", name, (unsigned long)values.count,
               text(error_text(take_error(error))));
    for (NSString *key in sorted_keys(values))
        entry(name, key, values[key]);
}

static void probe_value_selection(void)
{
    SecCertificateRef const ref = (__bridge SecCertificateRef)make(VECTOR(rich_der));
    NSArray *const asked = @[
        (__bridge NSString *)kSecOIDX509V1SerialNumber, (__bridge NSString *)kSecOIDCommonName,
        @"9.9.9.9"
    ];
    CFErrorRef error = NULL;
    NSDictionary *values =
        CFBridgingRelease(SecCertificateCopyValues(ref, (__bridge CFArrayRef)asked, &error));
    probe_note("select", "case=three-asked keys=%s %s",
               text([sorted_keys(values) componentsJoinedByString:@","]),
               text(error_text(take_error(error))));
    error = NULL;
    values = CFBridgingRelease(SecCertificateCopyValues(ref, (__bridge CFArrayRef) @[], &error));
    probe_note("select", "case=empty-list present=%d keys=%s %s", values != nil,
               text([sorted_keys(values) componentsJoinedByString:@","]),
               text(error_text(take_error(error))));
    error = NULL;
    NSString *const brief =
        CFBridgingRelease(SecCertificateCopyShortDescription(NULL, ref, &error));
    probe_note("short-description", "value=%s %s", text(value_text(brief)),
               text(error_text(take_error(error))));
}

static void probe_malformed(void)
{
    NSData *const good = VECTOR(root_der);
    const unsigned char *const b = good.bytes;
    static const unsigned char version_field[] = {0xa0, 0x03, 0x02, 0x01, 0x02};
    NSRange const version = [good rangeOfData:VECTOR(version_field)
                                      options:0
                                        range:NSMakeRange(0, good.length)];
    must(version.location != NSNotFound && b[1] == 0x82, "certificate layout");
    NSUInteger const number = version.location + 4;
    NSUInteger const serial = version.location + 7;
    NSMutableData *const trailing = [good mutableCopy];
    [trailing appendBytes:"" length:1];
    NSMutableData *const trailing_many = [good mutableCopy];
    [trailing_many appendData:good];
    unsigned char const padded_length[] = {0x30, 0x83, 0x00, b[2], b[3]};
    struct certificate_case const cases[] = {
        {"good", good},
        {"empty", [NSData data]},
        {"one-byte", [good subdataWithRange:NSMakeRange(0, 1)]},
        {"half", [good subdataWithRange:NSMakeRange(0, good.length / 2)]},
        {"one-short", [good subdataWithRange:NSMakeRange(0, good.length - 1)]},
        {"trailing-byte", trailing},
        {"two-certificates", trailing_many},
        {"text", [@"-----BEGIN CERTIFICATE-----" dataUsingEncoding:NSUTF8StringEncoding]},
        {"outer-tag-set", patched(good, 0, "\x31", 1)},
        {"outer-length-non-minimal", replaced(good, 4, padded_length, 5)},
        {"outer-length-indefinite", replaced(good, 4, "\x30\x80", 2)},
        {"outer-length-ffff", patched(good, 1, "\x82\xff\xff", 3)},
        {"outer-length-4-bytes-huge", replaced(good, 4, "\x30\x84\xff\xff\xff\xff", 6)},
        {"outer-length-8-bytes-huge",
         replaced(good, 4, "\x30\x88\xff\xff\xff\xff\xff\xff\xff\xff", 10)},
        {"outer-length-one-less",
         patched(good, 3, (unsigned char[]){(unsigned char)(b[3] - 1)}, 1)},
        {"version-0", patched(good, number, "\x00", 1)},
        {"version-1", patched(good, number, "\x01", 1)},
        {"version-3", patched(good, number, "\x03", 1)},
        {"version-255", patched(good, number, "\xff", 1)},
        {"serial-zero", patched(good, serial, "\x00", 1)},
        {"serial-negative", patched(good, serial, "\x80", 1)},
        {"signature-changed", patched(good, good.length - 1, "\x00", 1)},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        id const certificate = make(cases[i].data);
        if (certificate == nil) {
            probe_note("malformed", "case=%s made=0", cases[i].name);
            continue;
        }
        NSData *const back =
            take_data(SecCertificateCopyData((__bridge SecCertificateRef)certificate));
        probe_note("malformed",
                   "case=%s made=1 input=%lu kept=%lu equal-to-good=%d summary=%s serial=%s key=%s",
                   cases[i].name, (unsigned long)cases[i].data.length, (unsigned long)back.length,
                   [certificate isEqual:make(good)], text(summary_text(certificate)),
                   text(serial_text(certificate)), text(key_text(certificate)));
    }
}

static void probe_identity(void)
{
    id const first = make(VECTOR(root_der));
    id const second = make(VECTOR(root_der));
    id const other = make(VECTOR(rich_der));
    NSString *type = CFBridgingRelease(CFCopyTypeIDDescription(SecCertificateGetTypeID()));
    probe_note("type", "certificate=%s runtime-class=%s", text(type), object_getClassName(first));
    probe_note("equal", "same-object=%d same-data=%d same-hash=%d other=%d data=%d",
               first == second, [first isEqual:second], [first hash] == [second hash],
               [first isEqual:other], [first isEqual:VECTOR(root_der)]);
}

static void policy_line(const char *check, const char *name, id policy)
{
    if (policy == nil) {
        probe_note(check, "case=%s made=0", name);
        return;
    }
    NSDictionary *const properties =
        CFBridgingRelease(SecPolicyCopyProperties((__bridge SecPolicyRef)policy));
    probe_note(check, "case=%s made=1 properties=%s", name, text(value_text(properties)));
}

static void policy_note(const char *name, id policy)
{
    policy_line("policy", name, policy);
}

static id with_properties(CFStringRef identifier, NSDictionary *properties)
{
    return CFBridgingRelease(
        SecPolicyCreateWithProperties(identifier, (__bridge CFDictionaryRef)properties));
}

static void probe_policies(void)
{
    NSString *const name = (__bridge NSString *)kSecPolicyName;
    NSString *const client = (__bridge NSString *)kSecPolicyClient;
    NSString *const flags = (__bridge NSString *)kSecPolicyRevocationFlags;
    id const basic = CFBridgingRelease(SecPolicyCreateBasicX509());
    id const server = CFBridgingRelease(SecPolicyCreateSSL(true, CFSTR("host.example.test")));
    id const again = CFBridgingRelease(SecPolicyCreateSSL(true, CFSTR("host.example.test")));
    id const elsewhere = CFBridgingRelease(SecPolicyCreateSSL(true, CFSTR("other.example.test")));
    NSString *type = CFBridgingRelease(CFCopyTypeIDDescription(SecPolicyGetTypeID()));
    probe_note("type", "policy=%s runtime-class=%s", text(type), object_getClassName(basic));
    probe_note("policy-description", "case=basic value=%s", text(value_text(basic)));
    probe_note("policy-description", "case=ssl-server value=%s", text(value_text(server)));
    probe_note("policy-equal", "same=%d same-hash=%d other-host=%d other-policy=%d",
               [server isEqual:again], [server hash] == [again hash], [server isEqual:elsewhere],
               [server isEqual:basic]);
    policy_note("basic", basic);
    policy_note("ssl-server", server);
    policy_note("ssl-server-no-name", CFBridgingRelease(SecPolicyCreateSSL(true, NULL)));
    policy_note("ssl-server-empty-name", CFBridgingRelease(SecPolicyCreateSSL(true, CFSTR(""))));
    policy_note("ssl-server-trailing-dot",
                CFBridgingRelease(SecPolicyCreateSSL(true, CFSTR("host.example.test."))));
    policy_note("ssl-client",
                CFBridgingRelease(SecPolicyCreateSSL(false, CFSTR("host.example.test"))));
    policy_note("revocation-any",
                CFBridgingRelease(SecPolicyCreateRevocation(kSecRevocationUseAnyAvailableMethod)));
    policy_note("revocation-ocsp",
                CFBridgingRelease(SecPolicyCreateRevocation(kSecRevocationOCSPMethod)));
    policy_note("revocation-crl",
                CFBridgingRelease(SecPolicyCreateRevocation(kSecRevocationCRLMethod)));
    policy_note("revocation-none", CFBridgingRelease(SecPolicyCreateRevocation(0)));
    policy_note("revocation-network-disabled",
                CFBridgingRelease(SecPolicyCreateRevocation(kSecRevocationNetworkAccessDisabled)));
    policy_note("properties-ssl", with_properties(kSecPolicyAppleSSL, @{name : @"a.example.test"}));
    policy_note("properties-ssl-client", with_properties(
                                             kSecPolicyAppleSSL,
                                             @{name : @"a.example.test",
                                               client : @YES}));
    policy_note("properties-smime",
                with_properties(kSecPolicyAppleSMIME, @{name : @"a@example.test"}));
    policy_note("properties-revocation", with_properties(
                                             kSecPolicyAppleRevocation,
                                             @{flags : @(kSecRevocationOCSPMethod)}));
    struct {
        const char *name;
        CFStringRef identifier;
    } const identifiers[] = {
        {"basic", kSecPolicyAppleX509Basic},
        {"ssl", kSecPolicyAppleSSL},
        {"smime", kSecPolicyAppleSMIME},
        {"eap", kSecPolicyAppleEAP},
        {"ipsec", kSecPolicyAppleIPsec},
        {"code-signing", kSecPolicyAppleCodeSigning},
        {"app-store-receipt", kSecPolicyMacAppStoreReceipt},
        {"id-validation", kSecPolicyAppleIDValidation},
        {"time-stamping", kSecPolicyAppleTimeStamping},
        {"revocation", kSecPolicyAppleRevocation},
        {"passbook", kSecPolicyApplePassbookSigning},
        {"pay-issuer", kSecPolicyApplePayIssuerEncryption},
        {"unknown", CFSTR("9.9.9.9")},
    };
    for (size_t i = 0; i < sizeof(identifiers) / sizeof(identifiers[0]); i++) {
        probe_note("policy-identifier", "case=%s value=%s", identifiers[i].name,
                   text((__bridge NSString *)identifiers[i].identifier));
        policy_line("policy-from-identifier", identifiers[i].name,
                    with_properties(identifiers[i].identifier, nil));
    }
}

static void child_cases(void)
{
    in_child("null", "create-with-null", ^{
      CFDataRef volatile none = NULL;
      SecCertificateRef made = SecCertificateCreateWithData(NULL, none);
      return [NSString stringWithFormat:@"made=%d", made != NULL];
    });
    in_child("null", "create-with-string", ^{
      CFTypeRef volatile wrong = CFSTR("not data");
      SecCertificateRef made = SecCertificateCreateWithData(NULL, (CFDataRef)wrong);
      return [NSString stringWithFormat:@"made=%d", made != NULL];
    });
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    @autoreleasepool {
        if (child_name() != NULL) {
            child_cases();
            return 0;
        }
        struct certificate_case const cases[] = {
            {"root", VECTOR(root_der)},
            {"rich", VECTOR(rich_der)},
            {"organisation", VECTOR(organisation_der)},
            {"unit", VECTOR(unit_der)},
            {"town", VECTOR(town_der)},
            {"empty-subject", VECTOR(empty_subject_der)},
            {"email-subject", VECTOR(email_subject_der)},
            {"unicode", VECTOR(unicode_der)},
            {"control", VECTOR(control_der)},
            {"ec-384", VECTOR(ec_384_der)},
            {"weak", VECTOR(weak_der)},
        };
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
            show(cases[i].name, cases[i].data);
        show_values("root", VECTOR(root_der));
        show_values("rich", VECTOR(rich_der));
        show_values("empty-subject", VECTOR(empty_subject_der));
        probe_value_selection();
        probe_identity();
        probe_malformed();
        probe_policies();
        child_cases();
    }
    return 0;
}
