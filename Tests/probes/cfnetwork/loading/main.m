// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "../client.h"

#include <compression.h>
#include <limits.h>
#include <zlib.h>

#include <CommonCrypto/CommonDigest.h>

#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#pragma clang diagnostic ignored "-Wobjc-string-concatenation"

__asm__(".linker_option \"-lz\"");
__asm__(".linker_option \"-lcompression\"");

static void heads(void)
{
    const char *const check = "head";
    Script const good = always(ok(@"ok"));
    NSMutableURLRequest *request;

    play(check, @"get", @[ get(@"/") ], nil, good);
    play(check, @"get-no-path", @[ get(@"") ], nil, good);
    play(check, @"get-query-fragment", @[ get(@"/a%20b/c?x=1&y=%26#frag") ], nil, good);
    play(check, @"get-dots", @[ get(@"/a/../b/./c//d") ], nil, good);
    request = get(@"/");
    for (NSString *field in @[ @"X-Zed", @"x-alpha", @"Accept", @"X-Mid", @"Referer" ])
        [request setValue:@"v" forHTTPHeaderField:field];
    play(check, @"get-custom", @[ request ], nil, good);
    NSArray *const fields = @[
        @[ @"Host", @"other.example" ], @[ @"Connection", @"close" ], @[ @"Content-Length", @"99" ],
        @[ @"User-Agent", @"probe/1" ], @[ @"Accept-Encoding", @"identity" ],
        @[ @"Accept-Language", @"xx" ], @[ @"Transfer-Encoding", @"chunked" ],
        @[ @"Range", @"bytes=0-1" ], @[ @"X-Empty", @"" ], @[ @"X-Latin", @"caf\u00e9" ],
        @[ @"X-Wide", @"\u65e5" ], @[ @"X-Fold", @"a\r\n b" ], @[ @"X-A\r\nX-B", @"v" ],
        @[ @"X Space", @"v" ], @[ @"", @"v" ], @[ @"Upgrade", @"foo" ],
        @[ @"Proxy-Authorization", @"Basic made-up" ]
    ];
    for (NSArray *pair in fields) {
        request = get(@"/");
        [request setValue:pair[1] forHTTPHeaderField:pair[0]];
        play(check, [@"field-" stringByAppendingString:replaced(pair[0], @"[^A-Za-z-]+", @"_")],
             @[ request ], nil, good);
    }
    for (NSString *name in @[
             @"DELETE", @"PUT", @"POST", @"OPTIONS", @"TRACE", @"CONNECT", @"custom", @"", @"A B",
             @"G\r\nX: y"
         ])
        play(check, [@"method-" stringByAppendingString:replaced(name, @"[^A-Za-z]+", @"_")],
             @[ method(name, @"/") ], nil, good);
    play(check, @"head", @[ method(@"HEAD", @"/") ], nil,
         always(@"HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n"));
    play(check, @"post-data", @[ post(@"/", @"body") ], nil, good);
    play(check, @"post-empty-data", @[ post(@"/", @"") ], nil, good);
    request = post(@"/", @"body");
    [request setValue:@"text/plain" forHTTPHeaderField:@"Content-Type"];
    [request setValue:@"2" forHTTPHeaderField:@"Content-Length"];
    play(check, @"post-wrong-length", @[ request ], nil, good);
    request = get(@"/");
    request.HTTPBody = bytes_of(@"body");
    play(check, @"get-with-body", @[ request ], nil, good);
    request = method(@"HEAD", @"/");
    request.HTTPBody = bytes_of(@"body");
    play(check, @"head-with-body", @[ request ], nil,
         always(@"HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n"));
    request = method(@"PUT", @"/");
    request.HTTPBodyStream = [NSInputStream inputStreamWithData:bytes_of(@"stream")];
    play(check, @"put-stream", @[ request ], nil, good);
    request = method(@"PUT", @"/");
    request.HTTPBodyStream = [NSInputStream inputStreamWithData:bytes_of(@"stream")];
    [request setValue:@"6" forHTTPHeaderField:@"Content-Length"];
    play(check, @"put-stream-with-length", @[ request ], nil, good);
    play(check, @"user-in-url",
         @[ [NSURLRequest requestWithURL:address(@"probe:made-up@127.0.0.1", here, @"/")
                             cachePolicy:0
                         timeoutInterval:6] ],
         nil, good);
    request = [get(@"/") mutableCopy];
    request.URL = address(@"localhost", here, @"/");
    play(check, @"localhost", @[ request ], nil, good);
    request = get(@"/");
    [request setValue:@"request" forHTTPHeaderField:@"X-Both"];
    play(
        check, @"additional-headers", @[ request ],
        ^(NSURLSessionConfiguration *configuration, Recorder *recorder) {
          (void)recorder;
          configuration.HTTPAdditionalHeaders =
              @{@"X-Session" : @"s", @"X-Both" : @"session", @"Accept" : @"text/x-probe"};
        },
        good);
    for (NSNumber *policy in @[ @1, @4, @5 ]) {
        request = get(@"/");
        request.cachePolicy = policy.unsignedIntegerValue;
        play(check, [NSString stringWithFormat:@"policy-%@", policy], @[ request ], nil, good);
    }
    play_tasks(check, @"upload-data", 1, nil, good, ^(NSURLSession *session, NSUInteger index) {
      (void)index;
      return (NSURLSessionTask *)[session uploadTaskWithRequest:method(@"POST", @"/")
                                                       fromData:bytes_of(@"upload")];
    });
    play_tasks(check, @"upload-file", 1, nil, good, ^(NSURLSession *session, NSUInteger index) {
      (void)index;
      [bytes_of(@"file body") writeToFile:@"upload.txt" atomically:YES];
      return (NSURLSessionTask *)[session
          uploadTaskWithRequest:method(@"PUT", @"/")
                       fromFile:[NSURL fileURLWithPath:@"upload.txt"]];
    });
    play_tasks(
        check, @"upload-stream", 1,
        ^(NSURLSessionConfiguration *configuration, Recorder *recorder) {
          (void)configuration;
          recorder.stream = ^{
            return [NSInputStream inputStreamWithData:bytes_of(@"stream")];
          };
        },
        good,
        ^(NSURLSession *session, NSUInteger index) {
          (void)index;
          return (NSURLSessionTask *)[session uploadTaskWithStreamedRequest:method(@"POST", @"/")];
        });
    play_tasks(check, @"download", 1, nil, good, ^(NSURLSession *session, NSUInteger index) {
      (void)index;
      return (NSURLSessionTask *)[session downloadTaskWithRequest:get(@"/file")];
    });
}

static void connections(void)
{
    const char *const check = "connection";
    NSArray *const three = @[ get(@"/1"), get(@"/2"), get(@"/3") ];
    play(check, @"three-in-turn", three, nil, always(ok(@"ok")));
    play(check, @"server-says-close", @[ get(@"/1"), get(@"/2") ], nil,
         then_close(@[ reply(@"200 OK", @"Connection: close\r\n", @"ok") ]));
    play(check, @"server-says-close-keeps-open", @[ get(@"/1"), get(@"/2") ], nil,
         always(reply(@"200 OK", @"Connection: close\r\n", @"ok")));
    play(check, @"http-1.0", @[ get(@"/1"), get(@"/2") ], nil,
         always(@"HTTP/1.0 200 OK\r\nContent-Length: 2\r\n\r\nok"));
    play(check, @"http-1.0-keep-alive", @[ get(@"/1"), get(@"/2") ], nil,
         always(@"HTTP/1.0 200 OK\r\nConnection: keep-alive\r\nContent-Length: 2\r\n\r\nok"));
    play(check, @"keep-alive-timeout-0", @[ get(@"/1"), get(@"/2") ], nil,
         always(reply(@"200 OK", @"Keep-Alive: timeout=0, max=1\r\n", @"ok")));
    play(check, @"error-status-reuse", @[ get(@"/1"), get(@"/2") ], nil,
         always(reply(@"500 No", @"", @"no")));
    NSArray *const silent = @[ @[ ok(@"ok") ], @[ [NSNull null] ], @[ ok(@"again") ] ];
    play(check, @"stale-get", @[ get(@"/1"), get(@"/2") ], nil, in_turn(silent));
    play(check, @"stale-post", @[ get(@"/1"), post(@"/2", @"body") ], nil, in_turn(silent));
    play(check, @"stale-put", @[ get(@"/1"), method(@"PUT", @"/2") ], nil, in_turn(silent));
    play(check, @"stale-reset", @[ get(@"/1"), get(@"/2") ], nil,
         in_turn(@[ @[ ok(@"ok") ], @[ @-1 ], @[ ok(@"again") ] ]));
    play(check, @"idle-closed", @[ get(@"/1"), post(@"/2", @"body") ], nil,
         in_turn(@[ @[ ok(@"ok"), [NSNull null] ], @[ ok(@"again") ] ]));

    for (NSNumber *limit in @[ @0, @2 ]) {
        [here begin:^(Exchange *exchange, NSUInteger index) {
          (void)exchange;
          (void)index;
          return @[ @0.25, ok(@"ok") ];
        }];
        NSURLSessionConfiguration *configuration = settings();
        if (limit.intValue > 0)
            configuration.HTTPMaximumConnectionsPerHost = limit.integerValue;
        NSURLSession *session = [NSURLSession sessionWithConfiguration:configuration];
        dispatch_group_t group = dispatch_group_create();
        __block int good = 0;
        NSObject *lock = [NSObject new];
        for (int i = 0; i < 12; i++) {
            dispatch_group_enter(group);
            [[session dataTaskWithRequest:get([NSString stringWithFormat:@"/%d", i])
                        completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
                          (void)response;
                          @synchronized(lock) {
                              good += error == nil && data.length == 2;
                          }
                          dispatch_group_leave(group);
                        }] resume];
        }
        dispatch_group_wait(group, dispatch_time(DISPATCH_TIME_NOW, 8 * NSEC_PER_SEC));
        tell(check, @"case=parallel-12 limit=%@ succeeded=%d connections=%d most-open=%d",
             limit.intValue ? limit : @"default", good, here.connections, here.mostOpen);
        [session invalidateAndCancel];
    }
}

static Script redirect_to(NSString *status, NSString *location)
{
    return ^(Exchange *exchange, NSUInteger index) {
      (void)index;
      if (![exchange.head containsString:@" /start"])
          return @[ ok(@"end") ];
      NSString *line = location ? [NSString stringWithFormat:@"Location: %@\r\n", location] : @"";
      return @[ reply(status, line, @"moved") ];
    };
}

static NSMutableURLRequest *decorated(NSMutableURLRequest *request)
{
    [request setValue:@"Basic made-up" forHTTPHeaderField:@"Authorization"];
    [request setValue:@"c=1" forHTTPHeaderField:@"Cookie"];
    [request setValue:@"text/x-probe" forHTTPHeaderField:@"Content-Type"];
    [request setValue:@"kept" forHTTPHeaderField:@"X-Probe"];
    [request setValue:@"http://referer.example/" forHTTPHeaderField:@"Referer"];
    return request;
}

static void redirects(void)
{
    const char *const check = "redirect";
    for (NSString *status in @[ @"301 A", @"302 B", @"303 C", @"307 D", @"308 E" ]) {
        NSString *const code = [status substringToIndex:3];
        for (NSString *name in @[ @"GET", @"HEAD", @"POST", @"PUT", @"DELETE" ]) {
            NSMutableURLRequest *request = method(name, @"/start");
            if ([name hasPrefix:@"P"])
                request.HTTPBody = bytes_of(@"body");
            play(check, [NSString stringWithFormat:@"%@-%@", code, name],
                 @[ decorated(request) ], nil,
                 [name isEqualToString:@"HEAD"]
                     ? ^(Exchange *exchange, NSUInteger index) {
                         (void)index;
                         return @[ [exchange.head containsString:@"/start"]
                                       ? [NSString stringWithFormat:@"HTTP/1.1 %@\r\nLocation: "
                                                                    @"/end\r\nContent-Length: "
                                                                    @"0\r\n\r\n",
                                                                    status]
                                       : @"HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n" ];
                       }
                     : redirect_to(status, @"/end"));
        }
    }
    NSString *const other_name = [NSString stringWithFormat:@"http://localhost:%d/end", here.port];
    NSString *const other_port = [NSString stringWithFormat:@"http://127.0.0.1:%d/end", there.port];
    play(check, @"cross-host-302", @[ decorated(get(@"/start")) ], nil,
         redirect_to(@"302 X", other_name));
    play(check, @"cross-host-307-post", @[ decorated(post(@"/start", @"body")) ], nil,
         redirect_to(@"307 X", other_name));
    play(check, @"cross-port-302", @[ decorated(get(@"/start")) ], nil,
         redirect_to(@"302 X", other_port));
    NSDictionary *const locations = @{
        @"relative" : @"end?x=1",
        @"network-path" : [NSString stringWithFormat:@"//127.0.0.1:%d/end", here.port],
        @"empty" : @"",
        @"fragment" : @"/end#new",
        @"space" : @"/e nd",
        @"latin" : @"/caf\u00e9",
        @"invalid" : @"http://[bad",
        @"file" : @"file:///nonexistent-probe-file",
        @"data" : @"data:text/plain,hello",
        @"foreign-scheme" : @"probe:thing",
        @"javascript" : @"javascript:1",
        @"user" : [NSString stringWithFormat:@"http://u:p@127.0.0.1:%d/end", here.port],
    };
    for (NSString *name in [locations.allKeys sortedArrayUsingSelector:@selector(compare:)])
        play(check, [@"location-" stringByAppendingString:name], @[ get(@"/start#old") ], nil,
             redirect_to(@"302 X", locations[name]));
    play(check, @"location-missing", @[ get(@"/start") ], nil, redirect_to(@"302 X", nil));
    play(check, @"location-twice", @[ get(@"/start") ], nil,
         ^(Exchange *exchange, NSUInteger index) {
           (void)index;
           return @[ [exchange.head containsString:@"/start"]
                         ? reply(@"302 X", @"Location: /one\r\nLocation: /two\r\n", @"")
                         : ok(@"end") ];
         });
    for (NSString *status in @[ @"300 M", @"304 N", @"305 P", @"306 U", @"309 V", @"201 W" ])
        play(check, [@"status-" stringByAppendingString:[status substringToIndex:3]],
             @[ get(@"/start") ], nil, redirect_to(status, @"/end"));
    play(check, @"loop", @[ get(@"/start") ], nil, redirect_to(@"302 X", @"/start"));
    play(check, @"loop-distinct", @[ get(@"/start0") ], nil,
         ^(Exchange *exchange, NSUInteger index) {
           (void)exchange;
           return @[ reply(
               @"302 X",
               [NSString stringWithFormat:@"Location: /start%lu\r\n", (unsigned long)index + 1],
               @"") ];
         });
    play(
        check, @"delegate-refuses", @[ get(@"/start") ],
        ^(NSURLSessionConfiguration *configuration, Recorder *recorder) {
          (void)configuration;
          recorder.redirect = ^(NSHTTPURLResponse *response, NSURLRequest *request) {
            (void)response;
            (void)request;
            return (NSURLRequest *)nil;
          };
        },
        redirect_to(@"302 X", @"/end"));
    play(
        check, @"delegate-changes", @[ get(@"/start") ],
        ^(NSURLSessionConfiguration *configuration, Recorder *recorder) {
          (void)configuration;
          recorder.redirect = ^(NSHTTPURLResponse *response, NSURLRequest *request) {
            (void)response;
            NSMutableURLRequest *changed = [request mutableCopy];
            changed.URL = at(@"/changed");
            [changed setValue:@"Basic again" forHTTPHeaderField:@"Authorization"];
            return (NSURLRequest *)changed;
          };
        },
        redirect_to(@"302 X", @"/end"));
    NSMutableURLRequest *streamed = method(@"POST", @"/start");
    streamed.HTTPBodyStream = [NSInputStream inputStreamWithData:bytes_of(@"stream")];
    play(
        check, @"stream-307", @[ streamed ],
        ^(NSURLSessionConfiguration *configuration, Recorder *recorder) {
          (void)configuration;
          recorder.stream = ^{
            return [NSInputStream inputStreamWithData:bytes_of(@"second")];
          };
        },
        redirect_to(@"307 X", @"/end"));
}

static void cookies(void)
{
    const char *const check = "cookie";
    Script const setting = ^(Exchange *exchange, NSUInteger index) {
      (void)exchange;
      return @[ index == 0 ? reply(@"200 OK",
                                   @"Set-Cookie: a=1; Path=/\r\nSet-Cookie: deep=2; "
                                   @"Path=/dir\r\nSet-Cookie: gone=3; Max-Age=0\r\n"
                                   @"Set-Cookie: s=4; Secure; Path=/\r\nSet-Cookie: e=5; Path=/; "
                                   @"Expires=Wed, 09 Jun 2038 10:18:14 GMT\r\nSet-Cookie: "
                                   @"o=6; Domain=other.example\r\nset-cookie: p=7\r\n",
                                   @"ok")
                           : ok(@"ok") ];
    };
    NSArray *const requests = @[ get(@"/dir/one"), get(@"/dir/two"), get(@"/") ];
    play(check, @"set-and-return", requests, nil, setting);
    play(
        check, @"should-set-no", requests,
        ^(NSURLSessionConfiguration *configuration, Recorder *recorder) {
          (void)recorder;
          configuration.HTTPShouldSetCookies = NO;
        },
        setting);
    play(
        check, @"policy-never", requests,
        ^(NSURLSessionConfiguration *configuration, Recorder *recorder) {
          (void)recorder;
          configuration.HTTPCookieAcceptPolicy = NSHTTPCookieAcceptPolicyNever;
        },
        setting);
    play(
        check, @"no-storage", requests,
        ^(NSURLSessionConfiguration *configuration, Recorder *recorder) {
          (void)recorder;
          configuration.HTTPCookieStorage = nil;
        },
        setting);
    NSMutableURLRequest *manual = get(@"/dir/two");
    [manual setValue:@"manual=1" forHTTPHeaderField:@"Cookie"];
    NSMutableURLRequest *unhandled = get(@"/dir/three");
    unhandled.HTTPShouldHandleCookies = NO;
    play(check, @"manual-and-unhandled", @[ get(@"/dir/one"), manual, unhandled ], nil, setting);
    NSMutableURLRequest *foreign = get(@"/dir/one");
    foreign.mainDocumentURL = [NSURL URLWithString:@"http://main.example/"];
    play(check, @"third-party", @[ foreign, get(@"/dir/two") ], nil, setting);
    play(check, @"set-by-redirect", @[ get(@"/start") ], nil,
         ^(Exchange *exchange, NSUInteger index) {
           (void)exchange;
           return @[ index == 0 ? reply(@"302 X", @"Location: /end\r\nSet-Cookie: r=1\r\n", @"")
                                : ok(@"ok") ];
         });
    NSMutableURLRequest *named = get(@"/");
    named.URL = address(@"localhost", here, @"/");
    NSMutableURLRequest *port = get(@"/");
    port.URL = address(@"127.0.0.1", there, @"/");
    play(check, @"other-host-other-port", @[ get(@"/"), named, port ], nil,
         ^(Exchange *exchange, NSUInteger index) {
           (void)exchange;
           (void)index;
           return @[ reply(@"200 OK", @"Set-Cookie: x=1; Path=/\r\n", @"ok") ];
         });
}

static void caching(void)
{
    const char *const check = "cache";
    NSString *const old = @"Last-Modified: Sat, 01 Jan 2000 00:00:00 GMT\r\n";
    NSDictionary *const cases = @{
        @"max-age" : @"Cache-Control: max-age=1000\r\n",
        @"max-age-0" : @"Cache-Control: max-age=0\r\n",
        @"no-store" : @"Cache-Control: no-store\r\n",
        @"no-store-max-age" : @"Cache-Control: no-store, max-age=1000\r\n",
        @"no-cache" : @"Cache-Control: no-cache\r\nETag: \"e\"\r\n",
        @"private" : @"Cache-Control: private, max-age=1000\r\n",
        @"s-maxage" : @"Cache-Control: s-maxage=1000\r\n",
        @"nothing" : @"",
        @"etag-only" : @"ETag: \"e\"\r\n",
        @"last-modified-only" : old,
        @"etag-max-age-0" : @"Cache-Control: max-age=0\r\nETag: \"e\"\r\n",
        @"weak-etag" : @"Cache-Control: max-age=0\r\nETag: W/\"e\"\r\n",
        @"modified-max-age-0" : [@"Cache-Control: max-age=0\r\n" stringByAppendingString:old],
        @"both-max-age-0" :
            [@"Cache-Control: max-age=0\r\nETag: \"e\"\r\n" stringByAppendingString:old],
        @"expires-future" : @"Expires: Wed, 09 Jun 2038 10:18:14 GMT\r\n",
        @"expires-past" : @"Expires: Thu, 01 Jan 1970 00:00:00 GMT\r\nETag: \"e\"\r\n",
        @"expires-0" : @"Expires: 0\r\nETag: \"e\"\r\n",
        @"expires-past-max-age" :
            @"Expires: Thu, 01 Jan 1970 00:00:00 GMT\r\nCache-Control: max-age=1000\r\n",
        @"age-over" : @"Cache-Control: max-age=1000\r\nAge: 2000\r\nETag: \"e\"\r\n",
        @"pragma" : @"Pragma: no-cache\r\nCache-Control: max-age=1000\r\n",
        @"vary-star" : @"Vary: *\r\nCache-Control: max-age=1000\r\n",
        @"vary-probe" : @"Vary: X-Probe\r\nCache-Control: max-age=1000\r\n",
        @"must-revalidate" : @"Cache-Control: max-age=0, must-revalidate\r\nETag: \"e\"\r\n",
        @"immutable" : @"Cache-Control: max-age=1000, immutable\r\n",
        @"stale-while" :
            @"Cache-Control: max-age=0, stale-while-revalidate=1000\r\nETag: \"e\"\r\n",
        @"upper" : @"CACHE-CONTROL: MAX-AGE=1000\r\n",
        @"set-cookie" : @"Cache-Control: max-age=1000\r\nSet-Cookie: a=b\r\n",
    };
    for (NSString *name in [cases.allKeys sortedArrayUsingSelector:@selector(compare:)])
        play(check, name, @[ get(@"/item"), get(@"/item") ], nil,
             ^(Exchange *exchange, NSUInteger index) {
               NSString *dated =
                   [NSString stringWithFormat:@"Date: %@\r\n%@", today(), cases[name]];
               if (field_of(exchange.head, @"If-None-Match") ||
                   field_of(exchange.head, @"If-Modified-Since"))
                   return @[ [NSString stringWithFormat:@"HTTP/1.1 304 Not Modified\r\nDate: "
                                                        @"%@\r\nX-Fresh: %lu\r\n\r\n",
                                                        today(), (unsigned long)index] ];
               return @[ reply(@"200 OK", dated,
                               [NSString stringWithFormat:@"body%lu", (unsigned long)index]) ];
             });

    Script const counting = ^(Exchange *exchange, NSUInteger index) {
      (void)exchange;
      return
          @[ reply(@"200 OK",
                   [NSString stringWithFormat:@"Date: %@\r\nCache-Control: max-age=1000\r\nETag: "
                                              @"\"e\"\r\n",
                                              today()],
                   [NSString stringWithFormat:@"body%lu", (unsigned long)index]) ];
    };
    for (NSNumber *policy in @[ @0, @1, @2, @3, @4, @5 ]) {
        NSMutableURLRequest *second = get(@"/item");
        second.cachePolicy = policy.unsignedIntegerValue;
        play(check, [NSString stringWithFormat:@"policy-%@-warm", policy],
             @[ get(@"/item"), second ], nil, counting);
    }
    NSMutableURLRequest *only = get(@"/item");
    only.cachePolicy = NSURLRequestReturnCacheDataDontLoad;
    play(check, @"policy-3-cold", @[ only ], nil, counting);
    NSMutableURLRequest *probe = get(@"/item");
    [probe setValue:@"1" forHTTPHeaderField:@"X-Probe"];
    NSMutableURLRequest *range = get(@"/item");
    [range setValue:@"bytes=0-1" forHTTPHeaderField:@"Range"];
    NSMutableURLRequest *conditional = get(@"/item");
    [conditional setValue:@"\"mine\"" forHTTPHeaderField:@"If-None-Match"];
    NSMutableURLRequest *bypass = get(@"/item");
    [bypass setValue:@"no-cache" forHTTPHeaderField:@"Cache-Control"];
    play(check, @"range-after", @[ get(@"/item"), range ], nil, counting);
    play(check, @"own-condition-after", @[ get(@"/item"), conditional ], nil, counting);
    play(check, @"own-no-cache-after", @[ get(@"/item"), bypass ], nil, counting);
    play(check, @"head-after", @[ get(@"/item"), method(@"HEAD", @"/item") ], nil, counting);
    play(check, @"post-then-get", @[ post(@"/item", @"x"), get(@"/item") ], nil, counting);
    play(check, @"post-after", @[ get(@"/item"), post(@"/item", @"x"), get(@"/item") ], nil,
         counting);
    play(check, @"delete-after", @[ get(@"/item"), method(@"DELETE", @"/item"), get(@"/item") ],
         nil, counting);
    play(check, @"fragment-after", @[ get(@"/item"), get(@"/item#x") ], nil, counting);
    play(check, @"vary-different", @[ get(@"/item"), probe ], nil,
         ^(Exchange *exchange, NSUInteger index) {
           (void)exchange;
           return @[ reply(@"200 OK",
                           [NSString stringWithFormat:@"Date: %@\r\nVary: X-Probe\r\n"
                                                      @"Cache-Control: max-age=1000\r\n",
                                                      today()],
                           [NSString stringWithFormat:@"body%lu", (unsigned long)index]) ];
         });
    for (NSString *status in
         @[ @"203 A", @"206 P", @"302 F", @"301 M", @"404 N", @"410 G", @"500 E" ])
        play(check, [@"status-" stringByAppendingString:[status substringToIndex:3]],
             @[ get(@"/item"), get(@"/item") ], nil, ^(Exchange *exchange, NSUInteger index) {
               if ([exchange.head containsString:@"/end"])
                   return @[ reply(@"200 OK", @"Cache-Control: no-store\r\n", @"end") ];
               return @[ reply(status,
                               [NSString stringWithFormat:@"Date: %@\r\nLocation: /end\r\n"
                                                          @"Cache-Control: max-age=1000\r\n",
                                                          today()],
                               [NSString stringWithFormat:@"body%lu", (unsigned long)index]) ];
             });
    play(
        check, @"delegate-refuses", @[ get(@"/item"), get(@"/item") ],
        ^(NSURLSessionConfiguration *configuration, Recorder *recorder) {
          (void)configuration;
          recorder.refusesCaching = YES;
        },
        counting);
    play(
        check, @"no-cache-object", @[ get(@"/item"), get(@"/item") ],
        ^(NSURLSessionConfiguration *configuration, Recorder *recorder) {
          (void)recorder;
          configuration.URLCache = nil;
        },
        counting);
    play(check, @"big-body", @[ get(@"/item"), get(@"/item") ], nil,
         ^(Exchange *exchange, NSUInteger index) {
           (void)exchange;
           (void)index;
           return @[ reply(
               @"200 OK",
               [NSString stringWithFormat:@"Date: %@\r\nCache-Control: max-age=1000\r\n", today()],
               [@"" stringByPaddingToLength:40000 withString:@"b" startingAtIndex:0]) ];
         });
}

static void framing(void)
{
    const char *const check = "framing";
    NSString *const chunked = @"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n";
    NSString *const nul = [NSString stringWithFormat:@"%C", (unichar)0];
    NSArray *const cases = @[
        @[ @"length-too-long", @"HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nabc" ],
        @[ @"length-too-short", @"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nabcdef" ],
        @[ @"length-none", @"HTTP/1.1 200 OK\r\n\r\nabc" ],
        @[ @"length-negative", @"HTTP/1.1 200 OK\r\nContent-Length: -1\r\n\r\nabc" ],
        @[ @"length-text", @"HTTP/1.1 200 OK\r\nContent-Length: abc\r\n\r\nabc" ],
        @[
            @"length-overflow",
            @"HTTP/1.1 200 OK\r\nContent-Length: 99999999999999999999\r\n\r\nabc"
        ],
        @[
            @"length-twice-same",
            @"HTTP/1.1 200 OK\r\nContent-Length: 3\r\nContent-Length: 3\r\n\r\nabc"
        ],
        @[
            @"length-twice-other",
            @"HTTP/1.1 200 OK\r\nContent-Length: 3\r\nContent-Length: 2\r\n\r\nabc"
        ],
        @[ @"length-list", @"HTTP/1.1 200 OK\r\nContent-Length: 3, 3\r\n\r\nabc" ],
        @[
            @"length-and-chunked", @"HTTP/1.1 200 OK\r\nContent-Length: 2\r\nTransfer-Encoding: "
                                   @"chunked\r\n\r\n3\r\nabc\r\n0\r\n\r\n"
        ],
        @[ @"chunked", [chunked stringByAppendingString:@"3\r\nabc\r\n2\r\nde\r\n0\r\n\r\n"] ],
        @[ @"chunk-extension", [chunked stringByAppendingString:@"3;x=y\r\nabc\r\n0\r\n\r\n"] ],
        @[ @"chunk-upper-hex", [chunked stringByAppendingString:@"A\r\nabcdefghij\r\n0\r\n\r\n"] ],
        @[ @"chunk-leading-zero", [chunked stringByAppendingString:@"0003\r\nabc\r\n0\r\n\r\n"] ],
        @[ @"chunk-0x", [chunked stringByAppendingString:@"0x3\r\nabc\r\n0\r\n\r\n"] ],
        @[ @"chunk-bad-size", [chunked stringByAppendingString:@"zz\r\nabc\r\n0\r\n\r\n"] ],
        @[ @"chunk-negative", [chunked stringByAppendingString:@"-3\r\nabc\r\n0\r\n\r\n"] ],
        @[
            @"chunk-huge",
            [chunked stringByAppendingString:@"ffffffffffffffffff\r\nabc\r\n0\r\n\r\n"]
        ],
        @[ @"chunk-missing-crlf", [chunked stringByAppendingString:@"3\r\nabcd\r\n0\r\n\r\n"] ],
        @[ @"chunk-bare-lf", [chunked stringByAppendingString:@"3\nabc\n0\n\n"] ],
        @[ @"chunk-no-end", [chunked stringByAppendingString:@"3\r\nabc\r\n"] ],
        @[ @"chunk-cut", [chunked stringByAppendingString:@"9\r\nabc"] ],
        @[ @"chunk-end-cut", [chunked stringByAppendingString:@"3\r\nabc\r\n0\r\n"] ],
        @[
            @"chunk-trailers",
            [chunked stringByAppendingString:@"3\r\nabc\r\n0\r\nX-Trailer: t\r\n\r\n"]
        ],
        @[
            @"chunked-upper", @"HTTP/1.1 200 OK\r\nTransfer-Encoding: Chunked\r\n\r\n3\r\nabc\r\n"
                              @"0\r\n\r\n"
        ],
        @[ @"chunked-identity", @"HTTP/1.1 200 OK\r\nTransfer-Encoding: identity\r\n\r\nabc" ],
        @[
            @"chunked-gzip-list", @"HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip, "
                                  @"chunked\r\n\r\n3\r\nabc\r\n0\r\n\r\n"
        ],
        @[
            @"chunked-on-1.0", @"HTTP/1.0 200 OK\r\nTransfer-Encoding: "
                               @"chunked\r\n\r\n3\r\nabc\r\n0\r\n\r\n"
        ],
        @[ @"nothing", @"" ],
        @[ @"cut-status", @"HTTP/1.1 2" ],
        @[ @"cut-head", @"HTTP/1.1 200 OK\r\nX: 1\r\n" ],
        @[ @"garbage", @"garbage\r\n\r\n" ],
        @[ @"garbage-long", [@"" stringByPaddingToLength:300 withString:@"g" startingAtIndex:0] ],
        @[ @"status-text", @"HTTP/1.1 abc OK\r\nContent-Length: 1\r\n\r\na" ],
        @[ @"status-long", @"HTTP/1.1 2000 OK\r\nContent-Length: 1\r\n\r\na" ],
        @[ @"status-000", @"HTTP/1.1 000 OK\r\nContent-Length: 1\r\n\r\na" ],
        @[ @"status-999", @"HTTP/1.1 999 OK\r\nContent-Length: 1\r\n\r\na" ],
        @[ @"status-no-reason", @"HTTP/1.1 200\r\nContent-Length: 1\r\n\r\na" ],
        @[ @"status-icy", @"ICY 200 OK\r\nContent-Length: 1\r\n\r\na" ],
        @[ @"status-2.0", @"HTTP/2.0 200 OK\r\nContent-Length: 1\r\n\r\na" ],
        @[ @"status-9.9", @"HTTP/9.9 200 OK\r\nContent-Length: 1\r\n\r\na" ],
        @[ @"status-lower", @"http/1.1 200 OK\r\nContent-Length: 1\r\n\r\na" ],
        @[ @"status-extra-space", @"HTTP/1.1  200  OK\r\nContent-Length: 1\r\n\r\na" ],
        @[ @"leading-crlf", @"\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\na" ],
        @[ @"bare-lf", @"HTTP/1.1 200 OK\nContent-Length: 1\n\na" ],
        @[ @"header-fold", @"HTTP/1.1 200 OK\r\nX-A: 1\r\n 2\r\nContent-Length: 1\r\n\r\na" ],
        @[ @"header-no-colon", @"HTTP/1.1 200 OK\r\nbroken\r\nContent-Length: 1\r\n\r\na" ],
        @[ @"header-space-colon", @"HTTP/1.1 200 OK\r\nContent-Length : 1\r\n\r\na" ],
        @[
            @"header-nul", [NSString stringWithFormat:@"HTTP/1.1 200 OK\r\nX-A: 1%@2\r\n"
                                                      @"Content-Length: 1\r\n\r\na",
                                                      nul]
        ],
        @[ @"header-bare-cr", @"HTTP/1.1 200 OK\r\nX-A: 1\rX-B: 2\r\nContent-Length: 1\r\n\r\na" ],
        @[ @"header-latin", @"HTTP/1.1 200 OK\r\nX-A: caf\u00e9\r\nContent-Length: 1\r\n\r\na" ],
        @[
            @"header-utf8", @"HTTP/1.1 200 OK\r\nX-A: caf\u00c3\u00a9\r\nContent-Length: 1\r\n\r\na"
        ],
        @[
            @"header-duplicate", @"HTTP/1.1 200 OK\r\nX-A: 1\r\nx-a: 2\r\nContent-Length: "
                                 @"1\r\n\r\na"
        ],
        @[ @"no-content-body", @"HTTP/1.1 204 No\r\nContent-Length: 3\r\n\r\nabc" ],
        @[ @"not-modified-body", @"HTTP/1.1 304 No\r\nContent-Length: 3\r\n\r\nabc" ],
        @[
            @"continue-first",
            @"HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\na"
        ],
        @[
            @"early-hints", @"HTTP/1.1 103 Early\r\nLink: </x>\r\n\r\nHTTP/1.1 200 "
                            @"OK\r\nContent-Length: 1\r\n\r\na"
        ],
        @[
            @"early-twice", @"HTTP/1.1 103 Early\r\nLink: </x>\r\n\r\nHTTP/1.1 103 Early\r\nLink: "
                            @"</y>\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\na"
        ],
        @[ @"only-continue", @"HTTP/1.1 100 Continue\r\n\r\n" ],
        @[ @"switching", @"HTTP/1.1 101 Switch\r\nUpgrade: x\r\nConnection: Upgrade\r\n\r\nabc" ],
    ];
    for (NSArray *one in cases)
        play(check, one[0], @[ get(@"/") ], nil, then_close(@[ one[1] ]));
    play(check, @"length-reset", @[ get(@"/") ], nil,
         in_turn(@[ @[ @"HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nabc", @0.2, @-1 ] ]));
    play(check, @"head-with-body", @[ method(@"HEAD", @"/"), get(@"/") ], nil,
         always(@"HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nabc"));
    play(check, @"extra-then-next", @[ get(@"/1"), get(@"/2") ], nil, in_turn(@[
             @[ @"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nokHTTP/1.1 200 "
                @"OK\r\nContent-Length: 4\r\n\r\nevil" ],
             @[ ok(@"good") ]
         ]));
    play(check, @"slow-pieces", @[ get(@"/") ], nil, then_close(@[
             @"HT", @0.05, @"TP/1.1 200 O", @0.05, @"K\r\nContent-Le", @0.05, @"ngth: 3\r\n\r",
             @0.05, @"\nab", @0.05, @"c"
         ]));
    for (NSNumber *size in @[ @8000, @60000, @130000, @260000, @1000000, @5000000 ]) {
        NSString *value = [@"" stringByPaddingToLength:size.unsignedIntegerValue
                                            withString:@"h"
                                       startingAtIndex:0];
        play(check, [NSString stringWithFormat:@"header-size-%@", size], @[ get(@"/") ], nil,
             then_close(@[ reply(@"200 OK", [NSString stringWithFormat:@"X-Big: %@\r\n", value],
                                 @"ok") ]));
    }
    for (NSNumber *count in @[ @100, @1000, @10000 ]) {
        NSMutableString *lines = [NSMutableString string];
        for (int i = 0; i < count.intValue; i++)
            [lines appendFormat:@"X-%d: v\r\n", i];
        play(check, [NSString stringWithFormat:@"header-count-%@", count], @[ get(@"/") ], nil,
             then_close(@[ reply(@"200 OK", lines, @"ok") ]));
    }
    NSString *reason = [@"200 " stringByPaddingToLength:100000 withString:@"r" startingAtIndex:0];
    play(check, @"reason-size-100000", @[ get(@"/") ], nil,
         then_close(@[ reply(reason, @"", @"ok") ]));

    for (NSNumber *answers in @[ @YES, @NO ]) {
        NSMutableURLRequest *request = post(@"/", @"body");
        [request setValue:@"100-continue" forHTTPHeaderField:@"Expect"];
        [here begin:always(ok(@"ok"))];
        here.sendsContinue = answers.boolValue;
        Recorder *recorder = [Recorder new];
        NSURLSession *session = [NSURLSession sessionWithConfiguration:settings()
                                                              delegate:recorder
                                                         delegateQueue:nil];
        [[session dataTaskWithRequest:request] resume];
        long late = until(8, recorder.done);
        NSString *name = answers.boolValue ? @"expect-answered" : @"expect-ignored";
        finish(check, name, 1, recorder, late);
        tell(check, @"case=%@ body-before-continue=%d", name,
             here.exchanges.firstObject.bodyBeforeContinue);
        print_exchanges(check, name, here, @"here");
        [session invalidateAndCancel];
    }
}

static NSData *deflated(NSData *data, int bits)
{
    NSMutableData *out = [NSMutableData dataWithLength:data.length + 1000];
    z_stream stream = {0};
    must(deflateInit2(&stream, 9, Z_DEFLATED, bits, 8, Z_DEFAULT_STRATEGY) == Z_OK, "deflate");
    stream.next_in = (Bytef *)(uintptr_t)data.bytes;
    stream.avail_in = (uInt)data.length;
    stream.next_out = out.mutableBytes;
    stream.avail_out = (uInt)out.length;
    must(deflate(&stream, Z_FINISH) == Z_STREAM_END, "deflate end");
    out.length = stream.total_out;
    deflateEnd(&stream);
    return out;
}

static NSData *compressed(NSData *data, compression_algorithm algorithm)
{
    NSMutableData *out = [NSMutableData dataWithLength:data.length + 1000];
    out.length = compression_encode_buffer(out.mutableBytes, out.length, data.bytes, data.length,
                                           NULL, algorithm);
    must(out.length > 0, "compression");
    return out;
}

static void coded(NSString *name, NSString *coding, NSData *body, NSURLRequest *request)
{
    play("encoding", name, @[ request ], nil, ^(Exchange *exchange, NSUInteger index) {
      (void)exchange;
      (void)index;
      return @[
          [NSString stringWithFormat:@"HTTP/1.1 200 OK\r\nContent-Encoding: %@\r\nContent-Length: "
                                     @"%lu\r\nContent-Type: text/plain\r\n\r\n",
                                     coding, (unsigned long)body.length],
          body, [NSNull null]
      ];
    });
}

static void encodings(void)
{
    NSData *const plain = bytes_of(@"plain text plain text plain text");
    NSData *const gzip = deflated(plain, 31);
    coded(@"gzip", @"gzip", gzip, get(@"/"));
    coded(@"gzip-upper", @"GZIP", gzip, get(@"/"));
    coded(@"x-gzip", @"x-gzip", gzip, get(@"/"));
    coded(@"deflate-zlib", @"deflate", deflated(plain, 15), get(@"/"));
    coded(@"deflate-raw", @"deflate", deflated(plain, -15), get(@"/"));
    coded(@"br", @"br", compressed(plain, COMPRESSION_BROTLI), get(@"/"));
    coded(@"identity", @"identity", plain, get(@"/"));
    coded(@"unknown", @"foo", plain, get(@"/"));
    coded(@"gzip-but-plain", @"gzip", plain, get(@"/"));
    coded(@"gzip-cut", @"gzip", [gzip subdataWithRange:NSMakeRange(0, gzip.length / 2)], get(@"/"));
    NSMutableData *damaged = [gzip mutableCopy];
    ((unsigned char *)damaged.mutableBytes)[gzip.length - 6] ^= 0xff;
    coded(@"gzip-bad-check", @"gzip", damaged, get(@"/"));
    NSMutableData *extra = [gzip mutableCopy];
    [extra appendData:bytes_of(@"trailing")];
    coded(@"gzip-extra", @"gzip", extra, get(@"/"));
    NSMutableData *members = [gzip mutableCopy];
    [members appendData:gzip];
    coded(@"gzip-two-members", @"gzip", members, get(@"/"));
    coded(@"gzip-twice", @"gzip, gzip", deflated(gzip, 31), get(@"/"));
    coded(@"gzip-empty", @"gzip", [NSData data], get(@"/"));
    NSMutableURLRequest *asked = get(@"/");
    [asked setValue:@"gzip" forHTTPHeaderField:@"Accept-Encoding"];
    coded(@"gzip-asked-by-caller", @"gzip", gzip, asked);
    asked = get(@"/");
    [asked setValue:@"identity" forHTTPHeaderField:@"Accept-Encoding"];
    coded(@"gzip-not-asked", @"gzip", gzip, asked);
    coded(@"gzip-20-mb-of-zeros", @"gzip", deflated([NSMutableData dataWithLength:20000000], 31),
          get(@"/"));
    play("encoding", @"gzip-named-file", @[ get(@"/file.gz") ], nil,
         ^(Exchange *exchange, NSUInteger index) {
           (void)exchange;
           (void)index;
           return @[
               [NSString stringWithFormat:@"HTTP/1.1 200 OK\r\nContent-Encoding: "
                                          @"gzip\r\nContent-Type: application/gzip\r\n"
                                          @"Content-Length: %lu\r\n\r\n",
                                          (unsigned long)gzip.length],
               gzip
           ];
         });
}

static NSURLCredential *made_up(NSURLCredentialPersistence persistence)
{
    return [NSURLCredential credentialWithUser:@"probe"
                                      password:@"made-up"
                                   persistence:persistence];
}

static Script guarded(NSString *challenges, NSUInteger refusals)
{
    return ^(Exchange *exchange, NSUInteger index) {
      (void)index;
      static NSUInteger seen;
      if (index == 0)
          seen = 0;
      if (field_of(exchange.head, @"Authorization") != nil && ++seen > refusals)
          return @[ ok(@"in") ];
      return @[ reply(@"401 No", challenges, @"out") ];
    };
}

static void answered(NSString *name, NSString *challenges, NSUInteger refusals,
                     NSURLCredentialPersistence persistence, NSArray *requests)
{
    play(
        "auth", name, requests,
        ^(NSURLSessionConfiguration *configuration, Recorder *recorder) {
          (void)configuration;
          recorder.disposition = NSURLSessionAuthChallengePerformDefaultHandling;
          recorder.credential = ^(NSURLAuthenticationChallenge *challenge) {
            return challenge.previousFailureCount < 3 ? made_up(persistence) : nil;
          };
        },
        guarded(challenges, refusals));
}

static void authentication(void)
{
    NSString *const basic = @"WWW-Authenticate: Basic realm=\"r\"\r\n";
    NSString *const digest =
        @"WWW-Authenticate: Digest realm=\"r\", nonce=\"n\", qop=\"auth\", opaque=\"o\"\r\n";
    NSArray *const one = @[ get(@"/dir/a") ];
    answered(@"basic", basic, 0, NSURLCredentialPersistenceNone, one);
    answered(@"basic-refused-once", basic, 1, NSURLCredentialPersistenceNone, one);
    answered(@"basic-refused-always", basic, 99, NSURLCredentialPersistenceNone, one);
    answered(@"basic-next-none", basic, 0, NSURLCredentialPersistenceNone,
             @[ get(@"/dir/a"), get(@"/dir/b"), get(@"/") ]);
    answered(@"basic-next-session", basic, 0, NSURLCredentialPersistenceForSession,
             @[ get(@"/dir/a"), get(@"/dir/b"), get(@"/") ]);
    answered(@"basic-post", basic, 0, NSURLCredentialPersistenceNone,
             @[ post(@"/dir/a", @"body") ]);
    answered(@"basic-lower-unquoted", @"www-authenticate: basic realm=r\r\n", 0,
             NSURLCredentialPersistenceNone, one);
    answered(@"basic-no-realm", @"WWW-Authenticate: Basic\r\n", 0, NSURLCredentialPersistenceNone,
             one);
    answered(@"digest", digest, 0, NSURLCredentialPersistenceNone, one);
    answered(@"digest-next", digest, 0, NSURLCredentialPersistenceForSession,
             @[ get(@"/dir/a"), get(@"/dir/b?q=1") ]);
    answered(@"digest-no-qop", @"WWW-Authenticate: Digest realm=\"r\", nonce=\"n\"\r\n", 0,
             NSURLCredentialPersistenceNone, one);
    answered(@"digest-sess",
             @"WWW-Authenticate: Digest realm=\"r\", nonce=\"n\", qop=\"auth\", "
             @"algorithm=MD5-sess\r\n",
             0, NSURLCredentialPersistenceNone, one);
    answered(@"digest-sha-256",
             @"WWW-Authenticate: Digest realm=\"r\", nonce=\"n\", qop=\"auth\", "
             @"algorithm=SHA-256\r\n",
             0, NSURLCredentialPersistenceNone, one);
    answered(@"digest-auth-int",
             @"WWW-Authenticate: Digest realm=\"r\", nonce=\"n\", qop=\"auth-int\"\r\n", 0,
             NSURLCredentialPersistenceNone, one);
    answered(@"digest-stale",
             @"WWW-Authenticate: Digest realm=\"r\", nonce=\"n\", qop=\"auth\", stale=true\r\n", 1,
             NSURLCredentialPersistenceNone, one);
    answered(@"basic-then-digest", [basic stringByAppendingString:digest], 0,
             NSURLCredentialPersistenceNone, one);
    answered(@"digest-then-basic", [digest stringByAppendingString:basic], 0,
             NSURLCredentialPersistenceNone, one);
    answered(@"bearer", @"WWW-Authenticate: Bearer realm=\"r\"\r\n", 0,
             NSURLCredentialPersistenceNone, one);
    answered(@"no-header", @"", 0, NSURLCredentialPersistenceNone, one);
    NSMutableURLRequest *own = get(@"/dir/a");
    [own setValue:@"Basic bWFkZTp1cA==" forHTTPHeaderField:@"Authorization"];
    answered(@"own-header-refused", basic, 1, NSURLCredentialPersistenceNone, @[ own ]);
    for (NSNumber *disposition in @[ @1, @2, @3 ])
        play(
            "auth", [NSString stringWithFormat:@"disposition-%@", disposition], one,
            ^(NSURLSessionConfiguration *configuration, Recorder *recorder) {
              (void)configuration;
              recorder.disposition = disposition.integerValue;
            },
            guarded(basic, 0));
    play(
        "auth", @"stored", one,
        ^(NSURLSessionConfiguration *configuration, Recorder *recorder) {
          (void)recorder;
          NSURLProtectionSpace *space =
              [[NSURLProtectionSpace alloc] initWithHost:@"127.0.0.1"
                                                    port:here.port
                                                protocol:NSURLProtectionSpaceHTTP
                                                   realm:@"r"
                                    authenticationMethod:NSURLAuthenticationMethodHTTPBasic];
          [configuration.URLCredentialStorage
              setDefaultCredential:made_up(NSURLCredentialPersistenceForSession)
                forProtectionSpace:space];
        },
        guarded(basic, 0));
    play("auth", @"proxy-status-from-origin", one, nil,
         always(reply(@"407 No", @"Proxy-Authenticate: Basic realm=\"r\"\r\n", @"out")));
}

static void stream_authentication(NSString *name, NSString *challenge)
{
    @autoreleasepool {
        [here begin:always(reply(@"401 No", [challenge stringByAppendingString:@"\r\n"], @"out"))];
        CFHTTPMessageRef request = CFHTTPMessageCreateRequest(
            NULL, CFSTR("GET"), (__bridge CFURLRef)at(@"/dir/index.html"), kCFHTTPVersion1_1);
        CFReadStreamRef stream = CFReadStreamCreateForHTTPRequest(NULL, request);
        CFReadStreamOpen(stream);
        UInt8 bytes[256];
        while (CFReadStreamRead(stream, bytes, sizeof(bytes)) > 0)
            continue;
        CFHTTPMessageRef response =
            (CFHTTPMessageRef)CFReadStreamCopyProperty(stream, kCFStreamPropertyHTTPResponseHeader);
        if ([name isEqualToString:@"none"])
            print_exchanges("stream-request", @"cfstream", here, @"here");
        CFHTTPAuthenticationRef authentication =
            response ? CFHTTPAuthenticationCreateFromResponse(NULL, response) : NULL;
        if (authentication == NULL) {
            say("stream-auth", @"case=%@ response=%d authentication=nil", name, response != NULL);
        }
        else {
            CFStreamError error = {0, 0};
            Boolean valid = CFHTTPAuthenticationIsValid(authentication, &error);
            say("stream-auth",
                @"case=%@ valid=%d error=%ld/%d method=%@ realm=%@ domains=%@ needs-user=%d "
                @"needs-domain=%d ordered=%d applies=%d",
                name, valid, (long)error.domain, (int)error.error,
                show(CFBridgingRelease(CFHTTPAuthenticationCopyMethod(authentication))),
                valid ? show(CFBridgingRelease(CFHTTPAuthenticationCopyRealm(authentication)))
                      : @"-",
                valid ? clean(show(
                            CFBridgingRelease(CFHTTPAuthenticationCopyDomains(authentication))))
                      : @"-",
                CFHTTPAuthenticationRequiresUserNameAndPassword(authentication),
                CFHTTPAuthenticationRequiresAccountDomain(authentication),
                CFHTTPAuthenticationRequiresOrderedRequests(authentication),
                CFHTTPAuthenticationAppliesToRequest(authentication, request));
            if (valid) {
                Boolean applied = CFHTTPMessageApplyCredentials(
                    request, authentication, CFSTR("Mufasa"), CFSTR("Circle Of Life"), &error);
                NSString *value = CFBridgingRelease(
                    CFHTTPMessageCopyHeaderFieldValue(request, CFSTR("Authorization")));
                say("stream-auth-apply", @"case=%@ applied=%d error=%ld/%d authorization=%@", name,
                    applied, (long)error.domain, (int)error.error,
                    value ? show(clean(value)) : @"nil");
            }
            CFRelease(authentication);
        }
        if (response != NULL)
            CFRelease(response);
        CFReadStreamClose(stream);
        CFRelease(stream);
        CFRelease(request);
    }
}

static void stream_authentications(void)
{
    stream_authentication(@"none", @"X-None: 1");
    stream_authentication(@"basic", @"WWW-Authenticate: Basic realm=\"r\"");
    stream_authentication(@"basic-no-realm", @"WWW-Authenticate: Basic");
    stream_authentication(@"digest", @"WWW-Authenticate: Digest realm=\"testrealm@host.com\", "
                                     @"qop=\"auth,auth-int\", nonce=\"n\", opaque=\"o\"");
    stream_authentication(@"digest-no-qop", @"WWW-Authenticate: Digest realm=\"r\", nonce=\"n\", "
                                            @"domain=\"/dir /other\"");
    stream_authentication(@"digest-sess", @"WWW-Authenticate: Digest realm=\"r\", nonce=\"n\", "
                                          @"algorithm=MD5-sess, qop=\"auth\"");
    stream_authentication(@"digest-sha-256", @"WWW-Authenticate: Digest realm=\"r\", nonce=\"n\", "
                                             @"algorithm=SHA-256, qop=\"auth\"");
    stream_authentication(@"digest-no-nonce", @"WWW-Authenticate: Digest realm=\"r\"");
    stream_authentication(@"bearer", @"WWW-Authenticate: Bearer realm=\"r\"");
    stream_authentication(@"basic-then-digest",
                          @"WWW-Authenticate: Basic realm=\"b\"\r\nWWW-Authenticate: Digest "
                          @"realm=\"d\", nonce=\"n\"");
}

static void times_and_errors(void)
{
    const char *const check = "error";
    NSMutableURLRequest *quick = get(@"/");
    quick.timeoutInterval = 0.6;
    play(check, @"timeout-no-answer", @[ quick ], nil, then_close(@[ @1.5, ok(@"ok") ]));
    NSString *const start = @"HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\n";
    play(check, @"timeout-dribble", @[ quick ], nil,
         then_close(@[ start, @0.4, @"a", @0.4, @"b", @0.4, @"c", @0.4, @"d" ]));
    play(check, @"timeout-stall", @[ quick ], nil, then_close(@[ start, @"a", @1.5, @"bcd" ]));
    play(
        check, @"timeout-resource", @[ get(@"/") ],
        ^(NSURLSessionConfiguration *configuration, Recorder *recorder) {
          (void)recorder;
          configuration.timeoutIntervalForResource = 1;
        },
        then_close(@[ start, @0.3, @"a", @0.3, @"b", @4, @"cd" ]));
    NSURLRequest *plain = [NSURLRequest requestWithURL:at(@"/")];
    play(
        check, @"timeout-from-configuration", @[ plain ],
        ^(NSURLSessionConfiguration *configuration, Recorder *recorder) {
          (void)recorder;
          configuration.timeoutIntervalForRequest = 0.6;
        },
        then_close(@[ @1.5, ok(@"ok") ]));

    int silent = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in place = {0};
    socklen_t length = sizeof(place);
    place.sin_len = sizeof(place);
    place.sin_family = AF_INET;
    place.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    must(bind(silent, (struct sockaddr *)&place, sizeof(place)) == 0, "bind");
    getsockname(silent, (struct sockaddr *)&place, &length);
    NSString *const shut =
        [NSString stringWithFormat:@"http://127.0.0.1:%d/", ntohs(place.sin_port)];
    NSDictionary *const addresses = @{
        @"silent" : shut,
        @"foreign-scheme" : @"probe://thing/",
        @"no-scheme" : @"thing",
        @"no-host" : @"http:///path",
        @"empty-host" : @"http://",
        @"file" : @"file:///nonexistent-probe-file",
        @"data" : @"data:text/plain;charset=utf-8,hello%20there",
        @"data-base64" : @"data:text/html;base64,aGk=",
        @"data-bad" : @"data:nothing",
        @"about" : @"about:blank",
        @"mailto" : @"mailto:probe@probe.example",
    };
    shut_port = [NSString stringWithFormat:@"%d", ntohs(place.sin_port)];
    for (NSString *name in [addresses.allKeys sortedArrayUsingSelector:@selector(compare:)])
        play(check, [@"address-" stringByAppendingString:name],
             @[ [NSURLRequest requestWithURL:[NSURL URLWithString:addresses[name]]
                                 cachePolicy:0
                             timeoutInterval:5] ],
             nil, always(ok(@"ok")));
    close(silent);
    play(check, @"address-refused", @[ [NSURLRequest requestWithURL:[NSURL URLWithString:shut]
                                                        cachePolicy:0
                                                    timeoutInterval:5] ],
         nil, always(ok(@"ok")));
    play(check, @"address-no-url", @[ [NSURLRequest new] ], nil, always(ok(@"ok")));

    if (only_case != nil)
        return;
    for (NSString *when in
         @[ @"before-resume", @"waiting", @"receiving", @"invalidate", @"after" ]) {
        [here
            begin:then_close([when isEqualToString:@"after"] ? @[ ok(@"ok") ]
                                                             : ([when isEqualToString:@"receiving"]
                                                                    ? @[ start, @"ab", @1.5, @"cd" ]
                                                                    : @[ @1.5, ok(@"ok") ]))];
        Recorder *recorder = [Recorder new];
        NSURLSession *session = [NSURLSession sessionWithConfiguration:settings()
                                                              delegate:recorder
                                                         delegateQueue:nil];
        NSURLSessionTask *task = [session dataTaskWithRequest:get(@"/")];
        if (![when isEqualToString:@"before-resume"]) {
            [task resume];
            usleep(400000);
        }
        if ([when isEqualToString:@"invalidate"])
            [session invalidateAndCancel];
        else
            [task cancel];
        NSInteger const state = task.state;
        long late = until(3, recorder.done);
        usleep(50000);
        tell(check, @"case=cancel-%@ state-after-cancel-is-suspended=%d", when,
             state == NSURLSessionTaskStateSuspended);
        finish(check, [@"cancel-" stringByAppendingString:when], 1, recorder, late);
        tell(check, @"case=cancel-%@ final-state=%ld", when, (long)task.state);
        [session invalidateAndCancel];
    }
}

static void resuming(void)
{
    NSString *const head = @"HTTP/1.1 200 OK\r\nContent-Length: 600000\r\nAccept-Ranges: "
                           @"bytes\r\nETag: \"e\"\r\nLast-Modified: Sat, 01 Jan 2000 00:00:00 "
                           @"GMT\r\n\r\n";
    NSString *const part = [@"" stringByPaddingToLength:300000 withString:@"p" startingAtIndex:0];
    [here begin:^(Exchange *exchange, NSUInteger index) {
      (void)index;
      NSString *range = field_of(exchange.head, @"Range");
      if (range == nil)
          return @[ head, part, @1.5, [NSNull null] ];
      NSInteger from = [range substringFromIndex:6].integerValue;
      return @[
          [NSString stringWithFormat:@"HTTP/1.1 206 Partial\r\nContent-Length: %ld\r\nETag: "
                                     @"\"e\"\r\nContent-Range: bytes %ld-599999/600000\r\n\r\n",
                                     600000 - (long)from, (long)from],
          [@"" stringByPaddingToLength:(NSUInteger)(600000 - from)
                            withString:@"q"
                       startingAtIndex:0]
      ];
    }];
    Recorder *recorder = [Recorder new];
    NSURLSession *session = [NSURLSession sessionWithConfiguration:settings()
                                                          delegate:recorder
                                                     delegateQueue:nil];
    NSURLSessionDownloadTask *task = [session downloadTaskWithRequest:get(@"/big")];
    [task resume];
    usleep(500000);
    dispatch_semaphore_t got = dispatch_semaphore_create(0);
    __block NSData *resume = nil;
    [task cancelByProducingResumeData:^(NSData *data) {
      resume = data;
      dispatch_semaphore_signal(got);
    }];
    until(3, got);
    until(3, recorder.done);
    NSDictionary *plist = resume ? [NSPropertyListSerialization propertyListWithData:resume
                                                                             options:0
                                                                              format:NULL
                                                                               error:NULL]
                                 : nil;
    tell("resume", @"case=cancel has-data=%d plist=%d same-in-error=%d", resume != nil,
         plist != nil,
         [recorder.error.userInfo[NSURLSessionDownloadTaskResumeData] isEqual:resume]);
    if (resume != nil) {
        [recorder reset];
        [[session downloadTaskWithResumeData:resume] resume];
        long late = until(5, recorder.done);
        NSString *sent = field_of(here.exchanges.lastObject.head, @"Range");
        tell("resume",
             @"case=resume%@ requests=%lu range-is-open-ended=%d if-range=%@ total=%lu "
             @"status=%ld error=%@",
             late ? @" hung=1" : @"", (unsigned long)here.exchanges.count,
             [sent hasPrefix:@"bytes="] && [sent hasSuffix:@"-"],
             show(field_of(here.exchanges.lastObject.head, @"If-Range")),
             (unsigned long)recorder.data.length,
             (long)((NSHTTPURLResponse *)recorder.response).statusCode, error_text(recorder.error));
    }
    [session invalidateAndCancel];
}

static NSMutableArray<NSString *> *protocol_calls;

@interface FirstProtocol : NSURLProtocol
@end

@interface SecondProtocol : FirstProtocol
@end

@implementation FirstProtocol

+ (void)note:(NSString *)event
{
    @synchronized(protocol_calls) {
        NSString *line = [NSString stringWithFormat:@"%s:%@", class_getName(self), event];
        if (![protocol_calls.lastObject isEqualToString:line])
            [protocol_calls addObject:line];
    }
}

+ (NSString *)accepted
{
    return @"/first";
}

+ (BOOL)canInitWithRequest:(NSURLRequest *)request
{
    [self note:[@"can-init-request " stringByAppendingString:request.URL.path]];
    return [request.URL.path isEqualToString:[self accepted]];
}

+ (BOOL)canInitWithTask:(NSURLSessionTask *)task
{
    [self note:[@"can-init-task " stringByAppendingString:task.currentRequest.URL.path]];
    return [task.currentRequest.URL.path isEqualToString:[self accepted]];
}

+ (NSURLRequest *)canonicalRequestForRequest:(NSURLRequest *)request
{
    [self note:@"canonical"];
    return request;
}

- (void)startLoading
{
    [[self class] note:[NSString stringWithFormat:@"start task=%d cached=%d", self.task != nil,
                                                  self.cachedResponse != nil]];
    NSHTTPURLResponse *response =
        [[NSHTTPURLResponse alloc] initWithURL:self.request.URL
                                    statusCode:299
                                   HTTPVersion:@"HTTP/1.1"
                                  headerFields:@{@"Set-Cookie" : @"p=1", @"X-By" : @"protocol"}];
    [self.client URLProtocol:self
          didReceiveResponse:response
          cacheStoragePolicy:NSURLCacheStorageAllowed];
    [self.client URLProtocol:self didLoadData:bytes_of(@"custom")];
    [self.client URLProtocolDidFinishLoading:self];
}

- (void)stopLoading
{
    [[self class] note:@"stop"];
}

@end

@implementation SecondProtocol

+ (NSString *)accepted
{
    return @"/second";
}

@end

static void protocols(void)
{
    const char *const check = "protocol";
    NSArray *const requests = @[ get(@"/first"), get(@"/second"), get(@"/third") ];
    protocol_calls = [NSMutableArray array];
    play(
        check, @"configuration", requests,
        ^(NSURLSessionConfiguration *configuration, Recorder *recorder) {
          (void)recorder;
          configuration.protocolClasses = [@[ [FirstProtocol class], [SecondProtocol class] ]
              arrayByAddingObjectsFromArray:configuration.protocolClasses];
        },
        always(ok(@"network")));
    tell("protocol-calls", @"case=configuration calls=%@", show(protocol_calls));
    protocol_calls = [NSMutableArray array];
    play(
        check, @"only-custom", @[ get(@"/third") ],
        ^(NSURLSessionConfiguration *configuration, Recorder *recorder) {
          (void)recorder;
          configuration.protocolClasses = @[ [FirstProtocol class] ];
        },
        always(ok(@"network")));
    tell("protocol-calls", @"case=only-custom calls=%@", show(protocol_calls));
    protocol_calls = [NSMutableArray array];
    BOOL first = [NSURLProtocol registerClass:[FirstProtocol class]];
    BOOL second = [NSURLProtocol registerClass:[SecondProtocol class]];
    BOOL wrong = [NSURLProtocol registerClass:[NSObject class]];
    NSURLSessionConfiguration *configuration = settings();
    tell(check, @"case=register results=%d,%d wrong-class=%d in-configuration=%d,%d", first, second,
         wrong, [configuration.protocolClasses containsObject:[FirstProtocol class]],
         [configuration.protocolClasses containsObject:[SecondProtocol class]]);
    play(check, @"registered", @[ get(@"/first") ], nil, always(ok(@"network")));
    tell("protocol-calls", @"case=registered calls=%@", show(protocol_calls));
    [NSURLProtocol unregisterClass:[FirstProtocol class]];
    [NSURLProtocol unregisterClass:[SecondProtocol class]];
    NSMutableURLRequest *tagged = get(@"/");
    [NSURLProtocol setProperty:@"v" forKey:@"probe" inRequest:tagged];
    tell(check, @"case=property value=%@ copy=%@ absent=%@",
         show([NSURLProtocol propertyForKey:@"probe" inRequest:tagged]),
         show([NSURLProtocol propertyForKey:@"probe" inRequest:[tagged copy]]),
         show([NSURLProtocol propertyForKey:@"none" inRequest:tagged]));
}

static NSString *accept_for(NSString *head)
{
    NSString *text = [field_of(head, @"Sec-WebSocket-Key")
        stringByAppendingString:@"258EAFA5-E914-47DA-95CA-C5AB0DC85B11"];
    unsigned char digest[CC_SHA1_DIGEST_LENGTH];
    NSData *data = bytes_of(text);
    CC_SHA1(data.bytes, (CC_LONG)data.length, digest);
    return [[NSData dataWithBytes:digest length:sizeof(digest)] base64EncodedStringWithOptions:0];
}

static NSString *switching(NSString *accept, NSString *more)
{
    return [NSString stringWithFormat:@"HTTP/1.1 101 Switching Protocols\r\nUpgrade: "
                                      @"websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: "
                                      @"%@\r\n%@\r\n",
                                      accept, more];
}

static NSString *next_frame(int client, NSMutableData *buffer)
{
    for (;;) {
        const unsigned char *raw = buffer.bytes;
        if (buffer.length >= 2) {
            NSUInteger size = raw[1] & 0x7f;
            NSUInteger start = 2;
            if (size == 126 && buffer.length >= 4) {
                size = (NSUInteger)raw[2] << 8 | raw[3];
                start = 4;
            }
            BOOL const masked = (raw[1] & 0x80) != 0;
            NSUInteger const need = start + (masked ? 4 : 0) + size;
            if (size != 126 || start == 4) {
                if (buffer.length >= need) {
                    NSMutableData *payload = [NSMutableData dataWithLength:size];
                    unsigned char *out = payload.mutableBytes;
                    for (NSUInteger i = 0; i < size; i++)
                        out[i] = raw[need - size + i] ^ (masked ? raw[start + i % 4] : 0);
                    NSString *text = [NSString
                        stringWithFormat:@"fin=%d rsv=%d opcode=%d masked=%d size=%lu payload=%@",
                                         raw[0] >> 7, (raw[0] >> 4) & 7, raw[0] & 15, masked,
                                         (unsigned long)size, size > 60 ? @"long" : show(payload)];
                    [buffer replaceBytesInRange:NSMakeRange(0, need) withBytes:NULL length:0];
                    return text;
                }
            }
        }
        struct pollfd wait = {client, POLLIN, 0};
        if (poll(&wait, 1, 1500) <= 0)
            return @"silence";
        if (!read_more(client, buffer))
            return @"end";
    }
}

static NSData *frame(unsigned first, unsigned second, NSString *payload)
{
    NSMutableData *data = [NSMutableData data];
    unsigned char head[2] = {(unsigned char)first, (unsigned char)second};
    [data appendBytes:head length:2];
    [data appendData:bytes_of(payload)];
    return data;
}

static void socket_case(NSString *name, NSArray *protocols, NSString *more, NSArray *frames,
                        NSString *instead)
{
    @autoreleasepool {
        NSMutableArray *received = [NSMutableArray array];
        dispatch_semaphore_t served = dispatch_semaphore_create(0);
        [here begin:^(Exchange *exchange, NSUInteger index) {
          (void)index;
          if (instead != nil) {
              write_all(exchange.socket, bytes_of(instead));
              dispatch_semaphore_signal(served);
              return @[ @0.2, [NSNull null] ];
          }
          write_all(exchange.socket, bytes_of(switching(accept_for(exchange.head), more)));
          NSMutableData *buffer = [NSMutableData data];
          [received addObject:next_frame(exchange.socket, buffer)];
          for (NSData *one in frames)
              write_all(exchange.socket, one);
          for (int i = 0; i < 4; i++) {
              NSString *text = next_frame(exchange.socket, buffer);
              [received addObject:text];
              if ([text containsString:@"opcode=8"])
                  write_all(exchange.socket, frame(0x88, 2, @"\x03\u00e8"));
              if ([text isEqualToString:@"silence"] || [text isEqualToString:@"end"])
                  break;
          }
          dispatch_semaphore_signal(served);
          return @[ [NSNull null] ];
        }];
        Recorder *recorder = [Recorder new];
        NSURLSession *session = [NSURLSession sessionWithConfiguration:settings()
                                                              delegate:recorder
                                                         delegateQueue:nil];
        NSURL *url = [NSURL
            URLWithString:[NSString stringWithFormat:@"ws://127.0.0.1:%d/chat?x=1", here.port]];
        NSURLSessionWebSocketTask *task = protocols ? [session webSocketTaskWithURL:url
                                                                          protocols:protocols]
                                                    : [session webSocketTaskWithURL:url];
        NSInteger const limit = task.maximumMessageSize;
        [task resume];
        dispatch_semaphore_t step = dispatch_semaphore_create(0);
        __block NSString *sent = @"none";
        __block NSString *message = @"none";
        [task sendMessage:[[NSURLSessionWebSocketMessage alloc] initWithString:@"hello"]
            completionHandler:^(NSError *error) {
              sent = error_text(error);
              dispatch_semaphore_signal(step);
            }];
        until(3, step);
        if (instead == nil && frames.count > 0) {
            [task receiveMessageWithCompletionHandler:^(NSURLSessionWebSocketMessage *got,
                                                        NSError *error) {
              message =
                  got ? [NSString stringWithFormat:@"type=%ld %@", (long)got.type,
                                                   got.string ? show(got.string) : show(got.data)]
                      : error_text(error);
              dispatch_semaphore_signal(step);
            }];
            until(3, step);
        }
        [task cancelWithCloseCode:NSURLSessionWebSocketCloseCodeNormalClosure
                           reason:bytes_of(@"bye")];
        long late = until(3, recorder.done);
        until(4, served);
        tell("websocket",
             @"case=%@%@ limit=%ld send=%@ receive=%@ status=%ld close-code=%ld "
             @"close-reason=%@ error=%@ events=%@",
             name, late ? @" hung=1" : @"", (long)limit, sent, message,
             (long)((NSHTTPURLResponse *)task.response).statusCode, (long)task.closeCode,
             show(task.closeReason), error_text(recorder.error), [recorder text]);
        for (NSString *one in received)
            tell("websocket-frame", @"case=%@ %@", name, one);
        if (received.count == 0 || [name hasPrefix:@"text"])
            print_exchanges("websocket", name, here, @"here");
        [session invalidateAndCancel];
    }
}

static void sockets(void)
{
    NSString *const none = @"";
    socket_case(@"text", nil, none, @[ frame(0x81, 2, @"hi") ], nil);
    socket_case(@"text-protocols", @[ @"one", @"two" ], @"Sec-WebSocket-Protocol: two\r\n",
                @[ frame(0x81, 2, @"hi") ], nil);
    socket_case(@"protocol-not-asked", nil, @"Sec-WebSocket-Protocol: other\r\n",
                @[ frame(0x81, 2, @"hi") ], nil);
    socket_case(@"extension-not-asked", nil, @"Sec-WebSocket-Extensions: permessage-deflate\r\n",
                @[ frame(0x81, 2, @"hi") ], nil);
    socket_case(@"ping", nil, none, @[ frame(0x89, 3, @"abc"), frame(0x81, 2, @"hi") ], nil);
    socket_case(@"fragments", nil, none, @[ frame(0x01, 2, @"he"), frame(0x80, 3, @"llo") ], nil);
    socket_case(@"binary", nil, none, @[ frame(0x82, 2, @"hi") ], nil);
    socket_case(@"masked-from-server", nil, none, @[ frame(0x81, 0x82, @"\x01\x01\x01\x01ih") ],
                nil);
    socket_case(@"bad-opcode", nil, none, @[ frame(0x83, 2, @"hi") ], nil);
    socket_case(@"bad-reserved", nil, none, @[ frame(0xc1, 2, @"hi") ], nil);
    socket_case(@"bad-utf8", nil, none, @[ frame(0x81, 2, @"\u00ff\u00fe") ], nil);
    NSMutableData *big = [NSMutableData data];
    unsigned char head[10] = {0x82, 127, 0, 0, 0, 0, 0, 0x20, 0, 0};
    [big appendBytes:head length:sizeof(head)];
    [big appendData:[NSMutableData dataWithLength:0x200000]];
    socket_case(@"over-limit", nil, none, @[ big ], nil);
    socket_case(@"server-closes", nil, none, @[ frame(0x88, 5, @"\x0f\u00a0bye") ], nil);
    socket_case(@"bad-accept", nil, none, @[], switching(@"AAAAAAAAAAAAAAAAAAAAAAAAAAA=", none));
    socket_case(@"no-accept", nil, none, @[],
                @"HTTP/1.1 101 S\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\r\n");
    socket_case(@"status-200", nil, none, @[], ok(@"ok"));
    socket_case(@"status-403", nil, none, @[], reply(@"403 No", none, @"no"));
}

static NSString *hexes(const unsigned char *at, NSUInteger bytes)
{
    NSMutableArray *parts = [NSMutableArray array];
    for (NSUInteger i = 0; i + 1 < bytes; i += 2) {
        unsigned value = (unsigned)at[i] << 8 | at[i + 1];
        [parts addObject:(value & 0x0f0f) == 0x0a0a && at[i] == at[i + 1]
                             ? @"GREASE"
                             : [NSString stringWithFormat:@"%04x", value]];
    }
    return [parts componentsJoinedByString:@","];
}

static void client_hello(NSString *name, NSData *data)
{
    const unsigned char *raw = data.bytes;
    NSUInteger const size = data.length;
    NSUInteger at = 5 + 4 + 2 + 32;
    if (size < at + 1)
        return;
    NSString *version = hexes(raw + 9, 2);
    NSUInteger const session = raw[at];
    at += 1 + session;
    NSUInteger const suites = (NSUInteger)raw[at] << 8 | raw[at + 1];
    tell("tls-hello", @"case=%@ record=%@ legacy=%@ session-id=%lu ciphers=%@", name,
         hexes(raw + 1, 2), version, (unsigned long)session, hexes(raw + at + 2, suites));
    at += 2 + suites;
    at += 1 + raw[at];
    NSUInteger const end = MIN(size, at + 2 + ((NSUInteger)raw[at] << 8 | raw[at + 1]));
    at += 2;
    while (at + 4 <= end) {
        unsigned const type = (unsigned)raw[at] << 8 | raw[at + 1];
        NSUInteger const length = (NSUInteger)raw[at + 2] << 8 | raw[at + 3];
        const unsigned char *body = raw + at + 4;
        NSString *kind = hexes(raw + at, 2);
        at += 4 + length;
        if (at > end)
            break;
        if (type == 10 || type == 13)
            tell("tls-extension", @"case=%@ type=%u list=%@", name, type,
                 hexes(body + 2, length - 2));
        else if (type == 43)
            tell("tls-extension", @"case=%@ type=%u versions=%@", name, type,
                 hexes(body + 1, length - 1));
        else if (type == 16)
            tell("tls-extension", @"case=%@ type=%u alpn=%@", name, type,
                 show([NSData dataWithBytes:body + 2 length:length - 2]));
        else if (type == 51)
            tell("tls-extension", @"case=%@ type=%u shares-bytes=%lu", name, type,
                 (unsigned long)length);
        else
            tell("tls-extension", @"case=%@ type=%@ length=%@", name, kind,
                 [kind isEqualToString:@"GREASE"] || type == 21
                     ? @"any"
                     : [NSString stringWithFormat:@"%lu", (unsigned long)length]);
    }
}

static void secure(void)
{
    for (NSString *name in @[ @"closed", @"alert", @"plain-answer", @"named-host" ]) {
        NSData *alert = [NSData dataWithBytes:"\x15\x03\x03\x00\x02\x02\x28" length:7];
        [here begin:^(Exchange *exchange, NSUInteger index) {
          (void)exchange;
          (void)index;
          if ([name isEqualToString:@"alert"])
              return @[ alert, [NSNull null] ];
          if ([name isEqualToString:@"plain-answer"])
              return @[ ok(@"plain"), [NSNull null] ];
          return @[ [NSNull null] ];
        }];
        Recorder *recorder = [Recorder new];
        NSURLSession *session = [NSURLSession sessionWithConfiguration:settings()
                                                              delegate:recorder
                                                         delegateQueue:nil];
        NSString *text = [NSString
            stringWithFormat:@"https://%@:%d/",
                             [name isEqualToString:@"named-host"] ? @"localhost" : @"127.0.0.1",
                             here.port];
        [[session dataTaskWithRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:text]
                                                       cachePolicy:0
                                                   timeoutInterval:4]] resume];
        long late = until(8, recorder.done);
        tell("tls", @"case=%@%@ hellos=%lu connections=%d error=%@ events=%@", name,
             late ? @" hung=1" : @"", (unsigned long)here.exchanges.count, here.connections,
             error_text(recorder.error), [recorder text]);
        if (([name isEqualToString:@"closed"] || [name isEqualToString:@"named-host"]) &&
            here.exchanges.count > 0)
            client_hello(name, here.exchanges.firstObject.body);
        [session invalidateAndCancel];
    }
}

static void delegates(void)
{
    [here begin:always(ok(@"ok"))];
    Recorder *recorder = [Recorder new];
    NSURLSession *session = [NSURLSession sessionWithConfiguration:settings()
                                                          delegate:recorder
                                                     delegateQueue:nil];
    tell("delegate-queue", @"given=nil has-queue=%d concurrent=%ld is-main=%d keeps-delegate=%d",
         session.delegateQueue != nil, (long)session.delegateQueue.maxConcurrentOperationCount,
         session.delegateQueue == NSOperationQueue.mainQueue, session.delegate == recorder);
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    __block BOOL on_queue = NO;
    __block BOOL on_main = NO;
    NSURLSessionDataTask *task =
        [session dataTaskWithRequest:get(@"/")
                   completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
                     (void)data;
                     (void)response;
                     (void)error;
                     on_queue = NSOperationQueue.currentQueue == session.delegateQueue;
                     on_main = NSThread.isMainThread;
                     dispatch_semaphore_signal(done);
                   }];
    tell("task", @"identifier=%lu state=%ld priority=%.1f original-equals-current=%d",
         (unsigned long)task.taskIdentifier, (long)task.state, task.priority,
         [task.originalRequest isEqual:task.currentRequest]);
    [task resume];
    until(5, done);
    usleep(100000);
    tell("delegate-completion", @"on-delegate-queue=%d on-main=%d events=%@", on_queue, on_main,
         [recorder text]);
    [recorder reset];
    [[session dataTaskWithRequest:get(@"/")] resume];
    [session finishTasksAndInvalidate];
    until(5, recorder.done);
    until(5, recorder.invalid);
    tell("delegate-order", @"events=%@ delegate-after-invalid=%d",
         [[recorder text] stringByReplacingOccurrencesOfString:@":reused" withString:@""],
         session.delegate != nil);
    attempt("after-invalid", mode(), ^{
      return [session dataTaskWithRequest:get(@"/")] ? @"task" : @"nil";
    });
    play(
        "disposition", @"cancel", @[ get(@"/") ],
        ^(NSURLSessionConfiguration *configuration, Recorder *one) {
          (void)configuration;
          one.onResponse = NSURLSessionResponseCancel;
        },
        always(ok(@"ok")));
    play(
        "disposition", @"become-download", @[ get(@"/") ],
        ^(NSURLSessionConfiguration *configuration, Recorder *one) {
          (void)configuration;
          one.onResponse = NSURLSessionResponseBecomeDownload;
        },
        always(ok(@"ok")));
}

static void languages(char *self)
{
    [here begin:always(ok(@"ok"))];
    char port[16];
    snprintf(port, sizeof(port), "%d", here.port);
    const char *const lists[] = {"(en)",
                                 "(\"en-US\")",
                                 "(de, \"en-GB\", ja)",
                                 "(\"zh-Hant-TW\")",
                                 "(en, en)",
                                 "(a1, b1, c1, d1, e1, f1, g1, h1, i1, j1, k1, l1)"};
    for (size_t i = 0; i < sizeof(lists) / sizeof(lists[0]); i++) {
        char *arguments[] = {self, port, "-AppleLanguages", (char *)(uintptr_t)lists[i], NULL};
        pid_t child;
        int status = 0;
        must(posix_spawn(&child, self, NULL, NULL, arguments, environ) == 0, "posix_spawn");
        must(waitpid(child, &status, 0) == child, "waitpid");
        say("language", @"list=%s child-status=%d accept-language=%@", lists[i], status,
            show(field_of(here.exchanges.lastObject.head, @"Accept-Language")));
    }
}

static int language_child(int port)
{
    alarm(10);
    classic = YES;
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    __block BOOL good = NO;
    NSURL *url = [NSURL URLWithString:[NSString stringWithFormat:@"http://127.0.0.1:%d/", port]];
    NSURLSession *session = [NSURLSession sessionWithConfiguration:settings()];
    [[session dataTaskWithURL:url
            completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
              (void)data;
              (void)response;
              good = error == nil;
              dispatch_semaphore_signal(done);
            }] resume];
    until(5, done);
    return good ? 0 : 1;
}

static const struct {
    const char *name;
    void (*run)(void);
} groups[] = {
    {"head", heads},         {"connection", connections}, {"redirect", redirects},
    {"cookie", cookies},     {"cache", caching},          {"framing", framing},
    {"encoding", encodings}, {"auth", authentication},    {"error", times_and_errors},
    {"resume", resuming},    {"protocol", protocols},     {"websocket", sockets},
    {"tls", secure},         {"disposition", delegates},
};

int main(int argc, char **argv)
{
    if (argc == 4)
        return language_child(atoi(argv[1]));
    program = argv[0];
    probe_enter(argc == 5 ? 2 : argc, argv);
    alarm(argc == 5 ? 20 : 120);
    @autoreleasepool {
        here = [Server new];
        there = [Server new];
        size_t const count = sizeof(groups) / sizeof(groups[0]);
        if (argc == 5) {
            quiet_signals();
            classic = strcmp(argv[2], "classic") == 0;
            only_case = @(argv[4]);
            for (size_t i = 0; i < count; i++) {
                if (strcmp(groups[i].name, argv[3]) == 0)
                    groups[i].run();
            }
            return 0;
        }
        classic_lines = [NSMutableSet set];
        say("program", @"bundle-identifier=%@ transport-security-key=%d",
            show(NSBundle.mainBundle.bundleIdentifier),
            [NSBundle.mainBundle objectForInfoDictionaryKey:@"NSAppTransportSecurity"] != nil);
        languages(argv[0]);
        stream_authentications();
        for (int pass = 0; pass < 2; pass++) {
            classic = pass == 0;
            for (size_t i = 0; i < count; i++)
                groups[i].run();
        }
        say("modern-same", @"lines=%u", same_lines);
    }
    return 0;
}
