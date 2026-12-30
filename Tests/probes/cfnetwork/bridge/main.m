// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "../cfnetwork.h"

#pragma clang diagnostic ignored "-Wdeprecated-declarations"

static NSURL *address;

@interface Sender : NSObject <NSURLAuthenticationChallengeSender>
@end

@implementation Sender
- (void)useCredential:(NSURLCredential *)credential
    forAuthenticationChallenge:(NSURLAuthenticationChallenge *)challenge
{
    (void)credential;
    (void)challenge;
}
- (void)continueWithoutCredentialForAuthenticationChallenge:
    (NSURLAuthenticationChallenge *)challenge
{
    (void)challenge;
}
- (void)cancelAuthenticationChallenge:(NSURLAuthenticationChallenge *)challenge
{
    (void)challenge;
}
@end

static NSString *type_name(CFTypeRef object)
{
    return CFBridgingRelease(CFCopyTypeIDDescription(CFGetTypeID(object)));
}

static NSString *ancestry(id object)
{
    NSMutableArray *names = [NSMutableArray array];
    for (Class class = object_getClass(object); class != Nil; class = class_getSuperclass(class))
        [names addObject:@(class_getName(class))];
    return [names componentsJoinedByString:@"<"];
}

static void describe(NSString *name, id object)
{
    static CFTypeID plain;
    if (plain == 0)
        plain = CFGetTypeID((__bridge CFTypeRef)[NSObject new]);
    if (object == nil) {
        say("object", @"name=%@ nil", name);
        return;
    }
    CFTypeRef const cf = (__bridge CFTypeRef)object;
    say("object", @"name=%@ classes=%@", name, ancestry(object));
    say("type", @"name=%@ cf-type=%@ same-as-nsobject=%d", name, type_name(cf),
        CFGetTypeID(cf) == plain);
    say("description", @"name=%@ description=%@ cf-description=%@", name,
        show(scrubbed([object description])),
        show(scrubbed(CFBridgingRelease(CFCopyDescription(cf)))));
}

static void copying(NSString *name, id object)
{
    id copy = [object conformsToProtocol:@protocol(NSCopying)] ? [object copy] : nil;
    id mutable =
        [object conformsToProtocol:@protocol(NSMutableCopying)] ? [object mutableCopy] : nil;
    say("copy", @"name=%@ copy=%s same=%d equal=%d hash-equal=%d mutable-copy=%s", name,
        copy ? object_getClassName(copy) : "no", copy == object, copy ? [object isEqual:copy] : 0,
        copy ? [object hash] == [copy hash] : 0, mutable ? object_getClassName(mutable) : "no");
}

static void compare(NSString *name, id first, id second)
{
    say("equal", @"case=%@ is-equal=%d reverse=%d cf-equal=%d hash-equal=%d", name,
        [first isEqual:second], [second isEqual:first],
        CFEqual((__bridge CFTypeRef)first, (__bridge CFTypeRef)second),
        [first hash] == [second hash]);
}

static void archive(NSString *name, id object)
{
    attempt("archive", name, ^{
      BOOL secure = [[object class] respondsToSelector:@selector(supportsSecureCoding)] &&
                    [[object class] supportsSecureCoding];
      if (!secure)
          return @"not-secure-coding";
      NSError *error = nil;
      NSData *data = [NSKeyedArchiver archivedDataWithRootObject:object
                                           requiringSecureCoding:YES
                                                           error:&error];
      if (data == nil)
          return [NSString
              stringWithFormat:@"encode-error domain=%@ code=%ld", error.domain, (long)error.code];
      id back = [NSKeyedUnarchiver unarchivedObjectOfClass:[object class]
                                                  fromData:data
                                                     error:&error];
      if (back == nil)
          return [NSString
              stringWithFormat:@"decode-error domain=%@ code=%ld", error.domain, (long)error.code];
      return [NSString
          stringWithFormat:@"class=%s equal=%d", object_getClassName(back), [object isEqual:back]];
    });
}

static NSMutableURLRequest *request(void)
{
    NSMutableURLRequest *result = [NSMutableURLRequest requestWithURL:address];
    [result setValue:@"one" forHTTPHeaderField:@"X-Probe"];
    return result;
}

static NSHTTPURLResponse *response(NSInteger status, NSString *value)
{
    return [[NSHTTPURLResponse alloc]
         initWithURL:address
          statusCode:status
         HTTPVersion:@"HTTP/1.1"
        headerFields:@{@"X-Probe" : value, @"Content-Type" : @"text/plain"}];
}

static NSHTTPCookie *cookie(NSString *value)
{
    return [NSHTTPCookie cookieWithProperties:@{
        NSHTTPCookieName : @"name",
        NSHTTPCookieValue : value,
        NSHTTPCookieDomain : @"probe.example",
        NSHTTPCookiePath : @"/",
    }];
}

static NSURLCredential *credential(NSString *password)
{
    return [NSURLCredential credentialWithUser:@"probe"
                                      password:password
                                   persistence:NSURLCredentialPersistenceNone];
}

static NSURLProtectionSpace *space(NSString *realm)
{
    return [[NSURLProtectionSpace alloc] initWithHost:@"probe.example"
                                                 port:80
                                             protocol:NSURLProtectionSpaceHTTP
                                                realm:realm
                                 authenticationMethod:NSURLAuthenticationMethodHTTPBasic];
}

@interface Closing : NSObject <NSURLSessionDelegate>
@property(readonly) dispatch_semaphore_t closed;
@end

@implementation Closing
- (instancetype)init
{
    self = [super init];
    _closed = dispatch_semaphore_create(0);
    return self;
}
- (void)URLSession:(NSURLSession *)session didBecomeInvalidWithError:(NSError *)error
{
    (void)session;
    (void)error;
    dispatch_semaphore_signal(_closed);
}
@end

static void foundation_objects(void)
{
    NSURLRequest *fixed = [NSURLRequest requestWithURL:address];
    NSURLResponse *plain = [[NSURLResponse alloc] initWithURL:address
                                                     MIMEType:@"text/plain"
                                        expectedContentLength:5
                                             textEncodingName:@"utf-8"];
    NSCachedURLResponse *cached =
        [[NSCachedURLResponse alloc] initWithResponse:plain
                                                 data:[NSData dataWithBytes:"hello" length:5]];
    NSURLSessionConfiguration *configuration =
        NSURLSessionConfiguration.ephemeralSessionConfiguration;
    configuration.connectionProxyDictionary = @{};
    NSURLAuthenticationChallenge *challenge =
        [[NSURLAuthenticationChallenge alloc] initWithProtectionSpace:space(@"realm")
                                                   proposedCredential:nil
                                                 previousFailureCount:0
                                                      failureResponse:nil
                                                                error:nil
                                                               sender:[Sender new]];
    NSDictionary *objects = @{
        @"NSURL" : address,
        @"NSURLRequest" : fixed,
        @"NSMutableURLRequest" : request(),
        @"NSURLResponse" : plain,
        @"NSHTTPURLResponse" : response(200, @"one"),
        @"NSCachedURLResponse" : cached,
        @"NSHTTPCookie" : cookie(@"one"),
        @"NSHTTPCookieStorage" : configuration.HTTPCookieStorage,
        @"NSURLCredential" : credential(@"made-up"),
        @"NSURLCredentialStorage" : configuration.URLCredentialStorage,
        @"NSURLProtectionSpace" : space(@"realm"),
        @"NSURLAuthenticationChallenge" : challenge,
        @"NSURLCache" : [[NSURLCache alloc] initWithMemoryCapacity:65536
                                                      diskCapacity:0
                                                      directoryURL:nil],
        @"NSHost" : [NSHost hostWithAddress:@"127.0.0.1"],
        @"NSNetService" : [[NSNetService alloc] initWithDomain:@"local."
                                                          type:@"_probe._tcp."
                                                          name:@"probe"],
        @"NSNetServiceBrowser" : [NSNetServiceBrowser new],
        @"NSURLSessionConfiguration" : configuration,
        @"NSInputStream" : [NSInputStream inputStreamWithData:[NSData data]],
    };
    NSSet *noisy =
        [NSSet setWithObjects:@"NSHTTPCookieStorage", @"NSURLCredentialStorage", @"NSHost", nil];
    for (NSString *name in [objects.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        id object = objects[name];
        if ([noisy containsObject:name]) {
            say("object", @"name=%@ classes=%@", name, ancestry(object));
            say("type", @"name=%@ cf-type=%@", name, type_name((__bridge CFTypeRef)object));
        }
        else {
            describe(name, object);
        }
        copying(name, object);
        archive(name, object);
    }

    Closing *closing = [Closing new];
    NSURLSession *session = [NSURLSession sessionWithConfiguration:configuration
                                                          delegate:closing
                                                     delegateQueue:nil];
    NSDictionary *tasks = @{
        @"data" : [session dataTaskWithURL:address],
        @"upload" : [session uploadTaskWithRequest:request() fromData:[NSData data]],
        @"download" : [session downloadTaskWithURL:address],
        @"stream" : [session streamTaskWithHostName:@"127.0.0.1" port:1],
        @"websocket" : [session webSocketTaskWithURL:[NSURL URLWithString:@"ws://127.0.0.1:1/"]],
    };
    for (NSString *name in [tasks.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        describe([@"task-" stringByAppendingString:name], tasks[name]);
        copying([@"task-" stringByAppendingString:name], tasks[name]);
    }
    say("object", @"name=NSURLSession classes=%@", ancestry(session));
    say("type", @"name=NSURLSession cf-type=%@", type_name((__bridge CFTypeRef)session));
    copying(@"NSURLSession", session);
    say("session-configuration", @"same=%d fresh-each-time=%d",
        session.configuration == configuration, session.configuration != session.configuration);
    [session invalidateAndCancel];
    must(dispatch_semaphore_wait(closing.closed,
                                 dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC)) == 0,
         "session did not close");
}

static void equality(void)
{
    compare(@"request-same", request(), request());
    compare(@"request-immutable-copy", request(), [request() copy]);
    NSMutableURLRequest *other = request();
    other.HTTPMethod = @"POST";
    compare(@"request-method", request(), other);
    other = request();
    [other setValue:@"two" forHTTPHeaderField:@"X-Probe"];
    compare(@"request-header", request(), other);
    other = request();
    other.HTTPBody = [NSData dataWithBytes:"a" length:1];
    compare(@"request-body", request(), other);
    other = request();
    other.timeoutInterval = 5;
    compare(@"request-timeout", request(), other);
    other = request();
    other.cachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
    compare(@"request-policy", request(), other);
    other = request();
    other.HTTPShouldHandleCookies = NO;
    compare(@"request-cookies", request(), other);
    other = request();
    other.mainDocumentURL = [NSURL URLWithString:@"http://main.example/"];
    compare(@"request-main-document", request(), other);

    NSMutableURLRequest *original = request();
    NSURLRequest *snapshot = [original copy];
    [original setValue:@"changed" forHTTPHeaderField:@"X-Probe"];
    say("copy-independent", @"original=%@ copy=%@", [original valueForHTTPHeaderField:@"X-Probe"],
        [snapshot valueForHTTPHeaderField:@"X-Probe"]);

    compare(@"response-same", response(200, @"one"), response(200, @"one"));
    compare(@"response-status", response(200, @"one"), response(404, @"one"));
    compare(@"response-header", response(200, @"one"), response(200, @"two"));
    compare(@"cookie-same", cookie(@"one"), cookie(@"one"));
    compare(@"cookie-value", cookie(@"one"), cookie(@"two"));
    compare(@"credential-same", credential(@"a"), credential(@"a"));
    compare(@"credential-password", credential(@"a"), credential(@"b"));
    compare(@"space-same", space(@"a"), space(@"a"));
    compare(@"space-realm", space(@"a"), space(@"b"));
    compare(@"host-same", [NSHost hostWithAddress:@"127.0.0.1"],
            [NSHost hostWithAddress:@"127.0.0.1"]);
    say("host", @"same-object=%d",
        [NSHost hostWithAddress:@"127.0.0.1"] == [NSHost hostWithAddress:@"127.0.0.1"]);
}

static void browsed(CFNetServiceBrowserRef browser, CFOptionFlags flags, CFTypeRef found,
                    CFStreamError *error, void *info)
{
    (void)browser;
    (void)flags;
    (void)found;
    (void)error;
    (void)info;
}

static void monitored(CFNetServiceMonitorRef monitor, CFNetServiceRef service,
                      CFNetServiceMonitorType type, CFDataRef data, CFStreamError *error,
                      void *info)
{
    (void)monitor;
    (void)service;
    (void)type;
    (void)data;
    (void)error;
    (void)info;
}

static void core_object(NSString *name, CFTypeRef object, CFTypeID type)
{
    say("cf-type-id", @"name=%@ matches=%d", name, CFGetTypeID(object) == type);
    describe(name, (__bridge id)object);
    NSMutableArray *kinds = [NSMutableArray array];
    for (Class class in @[
             [NSURLRequest class], [NSURLResponse class], [NSHost class], [NSNetService class],
             [NSNetServiceBrowser class], [NSStream class], [NSURLProtectionSpace class]
         ]) {
        if ([(__bridge id)object isKindOfClass:class])
            [kinds addObject:NSStringFromClass(class)];
    }
    say("cf-kind", @"name=%@ kind-of=%@", name, show(kinds));
}

static CFHTTPMessageRef message(NSString *value)
{
    CFHTTPMessageRef result = CFHTTPMessageCreateRequest(
        NULL, CFSTR("GET"), (__bridge CFURLRef)address, kCFHTTPVersion1_1);
    CFHTTPMessageSetHeaderFieldValue(result, CFSTR("X-Probe"), (__bridge CFStringRef)value);
    return result;
}

static void core_objects(void)
{
    CFHTTPMessageRef first = message(@"one");
    CFHTTPMessageRef second = message(@"one");
    CFHTTPMessageRef third = message(@"two");
    CFHTTPMessageRef copy = CFHTTPMessageCreateCopy(NULL, first);
    CFHTTPMessageRef empty = CFHTTPMessageCreateEmpty(NULL, false);
    CFHTTPMessageRef refusal = CFHTTPMessageCreateResponse(NULL, 401, NULL, kCFHTTPVersion1_1);
    CFHTTPMessageSetHeaderFieldValue(refusal, CFSTR("WWW-Authenticate"),
                                     CFSTR("Basic realm=\"realm\""));
    CFHTTPAuthenticationRef authentication = CFHTTPAuthenticationCreateFromResponse(NULL, refusal);
    core_object(@"CFHTTPMessage-request", first, CFHTTPMessageGetTypeID());
    core_object(@"CFHTTPMessage-response", refusal, CFHTTPMessageGetTypeID());
    core_object(@"CFHTTPMessage-empty", empty, CFHTTPMessageGetTypeID());
    core_object(@"CFHTTPAuthentication", authentication, CFHTTPAuthenticationGetTypeID());
    compare(@"message-same", (__bridge id)first, (__bridge id)second);
    compare(@"message-header", (__bridge id)first, (__bridge id)third);
    compare(@"message-copy", (__bridge id)first, (__bridge id)copy);
    say("cf-copy", @"name=CFHTTPMessage same=%d", copy == first);

    CFHostRef host = CFHostCreateWithName(NULL, CFSTR("probe.example"));
    CFHostRef host_again = CFHostCreateWithName(NULL, CFSTR("probe.example"));
    CFHostRef host_copy = CFHostCreateCopy(NULL, host);
    core_object(@"CFHost", host, CFHostGetTypeID());
    compare(@"cfhost-same", (__bridge id)host, (__bridge id)host_again);
    compare(@"cfhost-copy", (__bridge id)host, (__bridge id)host_copy);
    say("cf-copy", @"name=CFHost same=%d", host_copy == host);

    CFNetServiceRef service =
        CFNetServiceCreate(NULL, CFSTR("local."), CFSTR("_probe._tcp."), CFSTR("probe"), 1);
    CFNetServiceRef service_again =
        CFNetServiceCreate(NULL, CFSTR("local."), CFSTR("_probe._tcp."), CFSTR("probe"), 1);
    CFNetServiceRef service_copy = CFNetServiceCreateCopy(NULL, service);
    CFNetServiceClientContext context = {0, NULL, NULL, NULL, NULL};
    CFNetServiceBrowserRef browser = CFNetServiceBrowserCreate(NULL, browsed, &context);
    CFNetServiceMonitorRef monitor = CFNetServiceMonitorCreate(NULL, service, monitored, &context);
    core_object(@"CFNetService", service, CFNetServiceGetTypeID());
    core_object(@"CFNetServiceBrowser", browser, CFNetServiceBrowserGetTypeID());
    core_object(@"CFNetServiceMonitor", monitor, CFNetServiceMonitorGetTypeID());
    compare(@"cfnetservice-same", (__bridge id)service, (__bridge id)service_again);
    compare(@"cfnetservice-copy", (__bridge id)service, (__bridge id)service_copy);
    say("cf-copy", @"name=CFNetService same=%d", service_copy == service);

    CFReadStreamRef stream = CFReadStreamCreateForHTTPRequest(NULL, first);
    core_object(@"CFReadStream-http", stream, CFReadStreamGetTypeID());
    say("cf-bridge",
        @"nsnetservice-is-cfnetservice=%d nshost-is-cfhost=%d "
        @"nsurlrequest-is-cfhttpmessage=%d nshttpurlresponse-is-cfhttpmessage=%d",
        CFGetTypeID((__bridge CFTypeRef)[[NSNetService alloc] initWithDomain:@"local."
                                                                        type:@"_probe._tcp."
                                                                        name:@"probe"]) ==
            CFNetServiceGetTypeID(),
        CFGetTypeID((__bridge CFTypeRef)[NSHost hostWithAddress:@"127.0.0.1"]) == CFHostGetTypeID(),
        CFGetTypeID((__bridge CFTypeRef)request()) == CFHTTPMessageGetTypeID(),
        CFGetTypeID((__bridge CFTypeRef)response(200, @"one")) == CFHTTPMessageGetTypeID());
    CFRelease(stream);
    CFRelease(monitor);
    CFRelease(browser);
    CFRelease(service_copy);
    CFRelease(service_again);
    CFRelease(service);
    CFRelease(host_copy);
    CFRelease(host_again);
    CFRelease(host);
    CFRelease(authentication);
    CFRelease(refusal);
    CFRelease(empty);
    CFRelease(copy);
    CFRelease(third);
    CFRelease(second);
    CFRelease(first);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    @autoreleasepool {
        address = [NSURL URLWithString:@"http://probe.example/path"];
        foundation_objects();
        equality();
        core_objects();
    }
    return 0;
}
