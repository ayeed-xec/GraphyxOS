// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "../security.h"
#include "vectors.h"

static double const verify_time = 802000000;

static id root;
static id intermediate;
static id leaf;
static id rsa_leaf;
static id self_signed;
static id unrelated;

static id certificate(NSData *data)
{
    id const made = CFBridgingRelease(SecCertificateCreateWithData(NULL, (__bridge CFDataRef)data));
    must(made != nil, "certificate");
    return made;
}

static NSString *summaries(NSArray *certificates)
{
    if (certificates == nil)
        return @"null";
    NSMutableArray *names = [NSMutableArray array];
    for (id item in certificates)
        [names addObject:CFBridgingRelease(
                             SecCertificateCopySubjectSummary((__bridge SecCertificateRef)item))];
    return [NSString stringWithFormat:@"[%@]", [names componentsJoinedByString:@", "]];
}

static id basic(void)
{
    return CFBridgingRelease(SecPolicyCreateBasicX509());
}

static id server(NSString *host)
{
    return CFBridgingRelease(SecPolicyCreateSSL(true, (__bridge CFStringRef)host));
}

static id new_trust(id certificates, id policies, NSArray *anchors)
{
    SecTrustRef trust = NULL;
    must(SecTrustCreateWithCertificates((__bridge CFTypeRef)certificates,
                                        (__bridge CFTypeRef)policies, &trust) == errSecSuccess,
         "trust");
    NSDate *const date = [NSDate dateWithTimeIntervalSinceReferenceDate:verify_time];
    must(SecTrustSetNetworkFetchAllowed(trust, false) == errSecSuccess, "network");
    must(SecTrustSetAnchorCertificates(trust, (__bridge CFArrayRef)anchors) == errSecSuccess,
         "anchors");
    must(SecTrustSetAnchorCertificatesOnly(trust, true) == errSecSuccess, "anchors only");
    must(SecTrustSetVerifyDate(trust, (__bridge CFDateRef)date) == errSecSuccess, "date");
    return CFBridgingRelease(trust);
}

static NSString *result_text(id trust)
{
    SecTrustResultType result = kSecTrustResultInvalid;
    OSStatus const status = SecTrustGetTrustResult((__bridge SecTrustRef)trust, &result);
    return [NSString stringWithFormat:@"status:%d result:%u", (int)status, result];
}

static BOOL accepted(id trust, NSError **error)
{
    CFErrorRef cf_error = NULL;
    BOOL const result = SecTrustEvaluateWithError((__bridge SecTrustRef)trust, &cf_error);
    *error = take_error(cf_error);
    return result;
}

static void stop_unless(BOOL ok, const char *name, NSError *error)
{
    if (ok)
        return;
    probe_note("stopped", "case=%s %s", name, text(error_text(error)));
    exit(1);
}

static id evaluate(const char *name, id certificates, id policies, NSArray *anchors)
{
    id const trust = new_trust(certificates, policies, anchors);
    NSString *const implicit = result_text(trust);
    NSError *error = nil;
    BOOL const ok = accepted(trust, &error);
    stop_unless(ok, name, error);
    SecTrustRef const ref = (__bridge SecTrustRef)trust;
    id const key = CFBridgingRelease(SecTrustCopyKey(ref));
    probe_note("evaluate", "case=%s implicit=(%s) accepted=%d after=(%s) %s chain=%s key-size=%zu",
               name, text(implicit), ok, text(result_text(trust)), text(error_text(error)),
               text(summaries(CFBridgingRelease(SecTrustCopyCertificateChain(ref)))),
               key != nil ? SecKeyGetBlockSize((__bridge SecKeyRef)key) : 0);
    return trust;
}

static void probe_creation(void)
{
    struct {
        const char *name;
        id certificates;
        id policies;
    } const cases[] = {
        {"one-certificate", leaf, basic()},
        {"array", @[ leaf, intermediate ], basic()},
        {"policy-array", leaf, @[ basic(), server(@"host.example.test") ]},
        {"no-policy", leaf, nil},
        {"empty-policy-array", leaf, @[]},
        {"empty-array", @[], basic()},
        {"array-of-strings", @[ @"text" ], basic()},
        {"string", @"text", basic()},
        {"policy-is-string", leaf, @"text"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        SecTrustRef trust = NULL;
        OSStatus const status =
            SecTrustCreateWithCertificates((__bridge CFTypeRef)cases[i].certificates,
                                           (__bridge CFTypeRef)cases[i].policies, &trust);
        CFArrayRef policies = NULL;
        if (trust != NULL)
            SecTrustCopyPolicies(trust, &policies);
        NSArray *const copied = CFBridgingRelease(policies);
        probe_note("create", "case=%s status=%d made=%d policies=%lu", cases[i].name, (int)status,
                   trust != NULL, (unsigned long)copied.count);
        if (trust != NULL)
            CFRelease(trust);
    }
}

static void probe_settings(void)
{
    SecTrustRef trust = NULL;
    must(SecTrustCreateWithCertificates((__bridge CFTypeRef)leaf, (__bridge CFTypeRef)basic(),
                                        &trust) == errSecSuccess,
         "trust");
    id const owner = CFBridgingRelease(trust);
    Boolean network = 2;
    CFArrayRef anchors = NULL;
    NSString *type = CFBridgingRelease(CFCopyTypeIDDescription(SecTrustGetTypeID()));
    probe_note("type", "trust=%s runtime-class=%s description=%s", text(type),
               object_getClassName(owner), text(value_text(owner)));
    OSStatus status = SecTrustGetNetworkFetchAllowed(trust, &network);
    probe_note("setting", "case=network-default status=%d value=%d", (int)status, network);
    status = SecTrustSetNetworkFetchAllowed(trust, false);
    OSStatus const again = SecTrustGetNetworkFetchAllowed(trust, &network);
    probe_note("setting", "case=network-off status=%d get-status=%d value=%d", (int)status,
               (int)again, network);
    status = SecTrustCopyCustomAnchorCertificates(trust, &anchors);
    probe_note("setting", "case=anchors-default status=%d value=%s", (int)status,
               text(summaries(CFBridgingRelease(anchors))));
    anchors = NULL;
    status = SecTrustSetAnchorCertificates(trust, (__bridge CFArrayRef) @[ root ]);
    SecTrustCopyCustomAnchorCertificates(trust, &anchors);
    probe_note("setting", "case=anchors-set status=%d value=%s", (int)status,
               text(summaries(CFBridgingRelease(anchors))));
    anchors = NULL;
    status = SecTrustSetAnchorCertificates(trust, NULL);
    SecTrustCopyCustomAnchorCertificates(trust, &anchors);
    probe_note("setting", "case=anchors-cleared status=%d value=%s", (int)status,
               text(summaries(CFBridgingRelease(anchors))));
    NSDate *const date = [NSDate dateWithTimeIntervalSinceReferenceDate:verify_time];
    status = SecTrustSetVerifyDate(trust, (__bridge CFDateRef)date);
    probe_note("setting", "case=verify-date status=%d value=%.0f", (int)status,
               SecTrustGetVerifyTime(trust));
}

static void probe_accepted(void)
{
    NSArray *const pair = @[ leaf, intermediate ];
    NSArray *const anchors = @[ root ];
    id const host = server(@"host.example.test");
    evaluate("basic", pair, basic(), anchors);
    evaluate("ssl-host", pair, host, anchors);
    evaluate("ssl-host-upper-case", pair, server(@"HOST.Example.TEST"), anchors);
    evaluate("ssl-wildcard", pair, server(@"one.wild.example.test"), anchors);
    evaluate("ssl-ipv4", pair, server(@"192.0.2.1"), anchors);
    evaluate("ssl-ipv6", pair, server(@"2001:db8::1"), anchors);
    evaluate("ssl-ipv6-long", pair, server(@"2001:0db8:0:0:0:0:0:1"), anchors);
    evaluate("ssl-no-host", pair, server(nil), anchors);
    evaluate("two-policies", pair, @[ basic(), host ], anchors);
    evaluate("rsa-leaf", @[ rsa_leaf, intermediate ], server(@"rsa.example.test"), anchors);
    evaluate("root-sent-too", @[ leaf, intermediate, root ], host, anchors);
    evaluate("reordered", @[ leaf, root, intermediate ], host, anchors);
    evaluate("intermediate-twice", @[ leaf, intermediate, intermediate ], host, anchors);
    evaluate("leaf-twice", @[ leaf, leaf, intermediate ], host, anchors);
    evaluate("unrelated-between", @[ leaf, unrelated, intermediate ], host, anchors);
    evaluate("intermediate-is-anchor", @[ leaf ], host, @[ intermediate ]);
    evaluate("both-are-anchors", @[ leaf ], host, @[ intermediate, root ]);
    evaluate("both-are-anchors-reversed", @[ leaf ], host, @[ root, intermediate ]);
    evaluate("intermediate-sent-and-anchor", pair, host, @[ intermediate, root ]);
    evaluate("self-signed-anchor", @[ self_signed ], server(@"self.example.test"),
             @[ self_signed ]);
    evaluate("self-signed-basic", @[ self_signed ], basic(), @[ self_signed ]);
}

static NSString *shape(id value)
{
    if ([value isKindOfClass:[NSDictionary class]]) {
        NSMutableArray *parts = [NSMutableArray array];
        for (id key in sorted_keys(value))
            [parts addObject:[NSString
                                 stringWithFormat:@"%@:%@", key, shape([value objectForKey:key])]];
        return [NSString stringWithFormat:@"{%@}", [parts componentsJoinedByString:@", "]];
    }
    if ([value isKindOfClass:[NSArray class]]) {
        NSMutableArray *parts = [NSMutableArray array];
        for (id item in value)
            [parts addObject:shape(item)];
        return [NSString stringWithFormat:@"[%@]", [parts componentsJoinedByString:@", "]];
    }
    return CFBridgingRelease(CFCopyTypeIDDescription(CFGetTypeID((__bridge CFTypeRef)value)));
}

static void probe_results(void)
{
    NSArray *const pair = @[ leaf, intermediate ];
    id const trust = evaluate("for-results", pair, server(@"host.example.test"), @[ root ]);
    SecTrustRef const ref = (__bridge SecTrustRef)trust;
    NSDictionary *const result = CFBridgingRelease(SecTrustCopyResult(ref));
    for (id key in sorted_keys(result)) {
        id const value = result[key];
        BOOL const date = [value isKindOfClass:[NSDate class]];
        probe_note("result", "key=%s shape=%s value=%s", text([key description]),
                   text(shape(value)),
                   !date                                                   ? text(value_text(value))
                   : [value timeIntervalSinceReferenceDate] == verify_time ? "verify-date"
                                                                           : "another-date");
    }
    NSData *const exceptions = take_data(SecTrustCopyExceptions(ref));
    id const plist = exceptions != nil
                         ? [NSPropertyListSerialization propertyListWithData:exceptions
                                                                     options:0
                                                                      format:NULL
                                                                       error:NULL]
                         : nil;
    probe_note("exceptions", "case=copy present=%d plist=%d shape=%s", exceptions != nil,
               plist != nil, plist != nil ? text(shape(plist)) : "none");
    bool const set = SecTrustSetExceptions(ref, (__bridge CFDataRef)exceptions);
    probe_note("exceptions", "case=set result=%d state=(%s)", set, text(result_text(trust)));
    NSError *error = nil;
    BOOL const ok = accepted(trust, &error);
    stop_unless(ok, "with-exceptions", error);
    probe_note("exceptions", "case=evaluate-again accepted=%d state=(%s)", ok,
               text(result_text(trust)));
}

static void probe_threads(void)
{
    static char marker;
    dispatch_queue_t const queue = dispatch_queue_create("probe.trust", DISPATCH_QUEUE_SERIAL);
    dispatch_queue_set_specific(queue, &marker, &marker, NULL);
    dispatch_semaphore_t const done = dispatch_semaphore_create(0);
    NSArray *const pair = @[ leaf, intermediate ];
    id const trust = new_trust(pair, server(@"host.example.test"), @[ root ]);
    __block OSStatus status = errSecSuccess;
    __block BOOL returned = NO;
    dispatch_async(queue, ^{
      status = SecTrustEvaluateAsyncWithError(
          (__bridge SecTrustRef)trust, queue, ^(SecTrustRef t, bool ok, CFErrorRef error) {
            probe_note("async",
                       "case=callback accepted=%d same-trust=%d on-queue=%d error=%d "
                       "after-return=%d state=(%s)",
                       ok, t == (__bridge SecTrustRef)trust,
                       dispatch_get_specific(&marker) == &marker, error != NULL, returned,
                       text(result_text((__bridge id)t)));
            dispatch_semaphore_signal(done);
          });
      returned = YES;
    });
    must(dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC)) == 0,
         "callback");
    dispatch_sync(queue, ^{
                  });
    probe_note("async", "case=start status=%d", (int)status);

    size_t const count = 8;
    int shared_accepted[8] = {0};
    int own_accepted[8] = {0};
    int *const shared_results = shared_accepted;
    int *const own_results = own_accepted;
    id const shared = new_trust(pair, server(@"host.example.test"), @[ root ]);
    dispatch_apply(count, dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^(size_t i) {
      NSError *error = nil;
      shared_results[i] = accepted(shared, &error);
      own_results[i] = accepted(new_trust(pair, server(@"host.example.test"), @[ root ]), &error);
    });
    int shared_total = 0;
    int own_total = 0;
    for (size_t i = 0; i < count; i++) {
        shared_total += shared_accepted[i];
        own_total += own_accepted[i];
    }
    probe_note("threads", "threads=%zu one-trust-accepted=%d own-trust-accepted=%d", count,
               shared_total, own_total);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    @autoreleasepool {
        root = certificate(VECTOR(root_der));
        intermediate = certificate(VECTOR(intermediate_der));
        leaf = certificate(VECTOR(leaf_der));
        rsa_leaf = certificate(VECTOR(rsa_leaf_der));
        self_signed = certificate(VECTOR(self_signed_der));
        unrelated = certificate(VECTOR(unrelated_der));
        probe_creation();
        probe_settings();
        probe_accepted();
        probe_results();
        probe_threads();
    }
    return 0;
}
