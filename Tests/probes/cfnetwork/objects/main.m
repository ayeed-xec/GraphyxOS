// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// probe-sdk: 26.0 (NSURLSessionConfiguration.enablesEarlyData is declared from there)

#include "../cfnetwork.h"

#pragma clang diagnostic ignored "-Wdeprecated-declarations"

static NSURL *url(NSString *text)
{
    return [NSURL URLWithString:text];
}

static void request_line(NSString *name, NSURLRequest *request)
{
    say("request",
        @"case=%@ method=%@ url=%@ headers=%@ body=%@ stream=%s policy=%lu timeout=%g cookies=%d "
        @"pipelining=%d main=%@ network-service=%lu cellular=%d expensive=%d constrained=%d "
        @"http3=%d attribution=%lu dnssec=%d",
        name, show(request.HTTPMethod), show(request.URL), show(request.allHTTPHeaderFields),
        show(request.HTTPBody), request.HTTPBodyStream ? "yes" : "no",
        (unsigned long)request.cachePolicy, request.timeoutInterval,
        request.HTTPShouldHandleCookies, request.HTTPShouldUsePipelining,
        show(request.mainDocumentURL), (unsigned long)request.networkServiceType,
        request.allowsCellularAccess, request.allowsExpensiveNetworkAccess,
        request.allowsConstrainedNetworkAccess, request.assumesHTTP3Capable,
        (unsigned long)request.attribution, request.requiresDNSSECValidation);
}

static void header(NSString *name, NSString *field, NSString *value)
{
    attempt("header-set", name, ^{
      NSMutableURLRequest *request =
          [NSMutableURLRequest requestWithURL:url(@"http://probe.example/")];
      [request setValue:value forHTTPHeaderField:field];
      return [NSString stringWithFormat:@"all=%@ lookup=%@", show(request.allHTTPHeaderFields),
                                        show([request valueForHTTPHeaderField:field])];
    });
}

static void requests(void)
{
    NSURL *const address = url(@"http://probe.example/a?b=c#d");
    request_line(@"immutable", [NSURLRequest requestWithURL:address]);
    request_line(@"mutable", [NSMutableURLRequest requestWithURL:address]);
    request_line(@"policy-timeout", [NSURLRequest requestWithURL:address
                                                     cachePolicy:NSURLRequestReturnCacheDataDontLoad
                                                 timeoutInterval:7.5]);
    request_line(@"zero-timeout", [NSURLRequest requestWithURL:address
                                                   cachePolicy:0
                                               timeoutInterval:0]);
    request_line(@"negative-timeout", [NSURLRequest requestWithURL:address
                                                       cachePolicy:0
                                                   timeoutInterval:-3]);
    request_line(@"init", [NSURLRequest new]);

    NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:address];
    for (NSString *method in
         @[ @"post", @"Get", @"PATCH", @"", @"BAD METHOD", @"A\r\nB", @"caf\u00e9", @"options" ]) {
        attempt("method", show(method), ^{
          request.HTTPMethod = method;
          return show(request.HTTPMethod);
        });
    }
    attempt("method", @"nil", ^{
      NSString *nothing = nil;
      request.HTTPMethod = nothing;
      return show(request.HTTPMethod);
    });

    request = [NSMutableURLRequest requestWithURL:address];
    request.HTTPBody = [NSData dataWithBytes:"abc" length:3];
    request_line(@"body", request);
    request.HTTPBodyStream = [NSInputStream inputStreamWithData:[NSData dataWithBytes:"xyz"
                                                                               length:3]];
    request_line(@"stream-after-body", request);
    request.HTTPBody = [NSData dataWithBytes:"abc" length:3];
    request_line(@"body-after-stream", request);
    request.HTTPBody = nil;
    request_line(@"body-nil", request);

    header(@"plain", @"X-One", @"1");
    header(@"lower", @"content-type", @"text/plain");
    header(@"upper", @"ACCEPT-LANGUAGE", @"en");
    header(@"mixed", @"x-mIxEd", @"1");
    header(@"etag", @"etag", @"1");
    header(@"www", @"www-authenticate", @"1");
    header(@"host", @"Host", @"other.example");
    header(@"content-length", @"Content-Length", @"99");
    header(@"connection", @"Connection", @"close");
    header(@"authorization", @"Authorization", @"Basic made-up");
    header(@"proxy-authorization", @"Proxy-Authorization", @"Basic made-up");
    header(@"transfer-encoding", @"Transfer-Encoding", @"chunked");
    header(@"empty-value", @"X-Empty", @"");
    header(@"empty-name", @"", @"value");
    header(@"space-name", @"X Space", @"value");
    header(@"colon-name", @"X:Colon", @"value");
    header(@"newline-name", @"X-A\r\nX-B", @"value");
    header(@"newline-value", @"X-A", @"one\r\nX-B: two");
    header(@"lf-value", @"X-A", @"one\ntwo");
    header(@"fold-value", @"X-A", @"one\r\n two");
    header(@"nul-value", @"X-A", [NSString stringWithFormat:@"a%Cb", (unichar)0]);
    header(@"tab-value", @"X-A", @"\ta\t");
    header(@"space-value", @"X-A", @"  a  ");
    header(@"latin-value", @"X-A", @"caf\u00e9");
    header(@"wide-value", @"X-A", @"\u65e5");
    header(@"wide-name", @"X-\u65e5", @"a");

    request = [NSMutableURLRequest requestWithURL:address];
    [request addValue:@"1" forHTTPHeaderField:@"X-List"];
    [request addValue:@"2" forHTTPHeaderField:@"x-list"];
    [request addValue:@"3" forHTTPHeaderField:@"X-LIST"];
    say("header-add", @"all=%@", show(request.allHTTPHeaderFields));
    [request setValue:@"4" forHTTPHeaderField:@"x-lisT"];
    say("header-replace", @"all=%@", show(request.allHTTPHeaderFields));
    [request setValue:nil forHTTPHeaderField:@"X-LiSt"];
    say("header-remove", @"all=%@", show(request.allHTTPHeaderFields));
    [request addValue:@"a" forHTTPHeaderField:@"Cookie"];
    [request addValue:@"b" forHTTPHeaderField:@"Cookie"];
    say("header-add-cookie", @"all=%@", show(request.allHTTPHeaderFields));
    request.allHTTPHeaderFields = @{@"X-New" : @"1"};
    say("header-all-set", @"all=%@", show(request.allHTTPHeaderFields));
    request.allHTTPHeaderFields = nil;
    say("header-all-nil", @"all=%@", show(request.allHTTPHeaderFields));
    request.allHTTPHeaderFields = @{};
    say("header-all-empty", @"all=%@", show(request.allHTTPHeaderFields));
    attempt("header-all-number", @"number-value", ^{
      request.allHTTPHeaderFields = (NSDictionary *)@{@"X-Number" : @1, @"X-Text" : @"t"};
      return show(request.allHTTPHeaderFields);
    });
}

static NSHTTPURLResponse *response(NSString *address, NSDictionary *fields)
{
    return [[NSHTTPURLResponse alloc] initWithURL:url(address)
                                       statusCode:200
                                      HTTPVersion:@"HTTP/1.1"
                                     headerFields:fields];
}

static void responses(void)
{
    NSHTTPURLResponse *some = response(
        @"http://probe.example/f",
        @{@"content-type" : @"text/plain", @"X-UP" : @"1", @"x-up" : @"2", @"etag" : @"\"e\""});
    say("response-lookup", @"Content-Type=%@ CONTENT-TYPE=%@ ETag=%@ absent=%@ count=%lu",
        show([some valueForHTTPHeaderField:@"Content-Type"]),
        show([some valueForHTTPHeaderField:@"CONTENT-TYPE"]),
        show([some valueForHTTPHeaderField:@"ETag"]),
        show([some valueForHTTPHeaderField:@"absent"]), (unsigned long)some.allHeaderFields.count);
    some = response(@"http://probe.example/f",
                    @{@"content-type" : @"text/plain", @"x-up" : @"2", @"etag" : @"\"e\""});
    say("response-keys", @"all=%@ dictionary-lookup=%@ fields-class-is-dictionary=%d",
        show(some.allHeaderFields), show(some.allHeaderFields[@"CONTENT-TYPE"]),
        [some.allHeaderFields isKindOfClass:[NSDictionary class]]);

    NSArray *types = @[
        @"text/html", @"text/html; charset=utf-8", @"text/html;charset=\"UTF-8\"",
        @"TEXT/HTML; CHARSET=ISO-8859-1", @"text/html; charset='utf-8'",
        @"text/html; charset=", @"text/html; charset=bogus", @"text/html; foo=bar; charset=utf-16",
        @"  text/html  ", @"text/html, text/plain", @"text", @"", @";charset=utf-8",
        @"multipart/form-data; boundary=x", @"text/html; charset=utf-8; charset=latin1",
        @"text / html", @"text/html charset=utf-8"
    ];
    for (NSString *type in types) {
        NSHTTPURLResponse *one = response(@"http://probe.example/f", @{@"Content-Type" : type});
        say("content-type", @"header=%@ mime=%@ charset=%@", show(type), show(one.MIMEType),
            show(one.textEncodingName));
    }
    NSHTTPURLResponse *none = response(@"http://probe.example/f.png", @{});
    say("content-type", @"header=none mime=%@ charset=%@", show(none.MIMEType),
        show(none.textEncodingName));

    for (NSString *length in @[
             @"12", @"0", @"-1", @"abc", @"12abc", @" 12 ", @"+12", @"99999999999999999999",
             @"9223372036854775807", @"12, 12", @"12, 13", @"0x10", @""
         ])
        say("content-length", @"header=%@ expected=%lld", show(length),
            response(@"http://probe.example/f", @{@"Content-Length" : length})
                .expectedContentLength);
    say("content-length", @"case=chunked expected=%lld",
        response(@"http://probe.example/f",
                 @{@"Content-Length" : @"5", @"Transfer-Encoding" : @"chunked"})
            .expectedContentLength);
    say("content-length", @"case=gzip expected=%lld",
        response(@"http://probe.example/f",
                 @{@"Content-Length" : @"5", @"Content-Encoding" : @"gzip"})
            .expectedContentLength);
    say("content-length", @"case=none expected=%lld", none.expectedContentLength);

    NSDictionary *names = @{
        @"plain" : @"attachment; filename=a.txt",
        @"quoted" : @"attachment; filename=\"a b.txt\"",
        @"inline" : @"inline; filename=\"a.txt\"",
        @"slash" : @"attachment; filename=\"../../x/a.txt\"",
        @"backslash" : @"attachment; filename=\"a\\\\b.txt\"",
        @"escaped-quote" : @"attachment; filename=\"a\\\"b.txt\"",
        @"star" : @"attachment; filename*=UTF-8''caf%C3%A9.txt",
        @"star-and-plain" : @"attachment; filename=\"a.txt\"; filename*=UTF-8''b.txt",
        @"dot" : @"attachment; filename=\".hidden\"",
        @"dots" : @"attachment; filename=\"..\"",
        @"empty" : @"attachment; filename=\"\"",
        @"no-name" : @"attachment",
        @"percent" : @"attachment; filename=\"a%20b.txt\"",
        @"mismatch" : @"attachment; filename=\"a.exe\"",
        @"colon" : @"attachment; filename=\"a:b.txt\"",
    };
    for (NSString *name in [names.allKeys sortedArrayUsingSelector:@selector(compare:)])
        say("filename", @"case=%@ header=%@ name=%@", name, show(names[name]),
            show(response(@"http://probe.example/dir/url.bin",
                          @{@"Content-Disposition" : names[name], @"Content-Type" : @"text/plain"})
                     .suggestedFilename));
    NSArray *addresses = @[
        @"http://probe.example/dir/file.txt", @"http://probe.example/dir/file",
        @"http://probe.example/dir/", @"http://probe.example/", @"http://probe.example",
        @"http://probe.example/a%2Fb.txt", @"http://probe.example/a%20b.txt",
        @"http://probe.example/file.txt?x=y.zip", @"http://probe.example/.hidden",
        @"http://probe.example/..%2F..%2Fx", @"http://probe.example/file.html"
    ];
    for (NSString *address in addresses)
        say("filename-url", @"url=%@ text=%@ html=%@ none=%@", address,
            show(response(address, @{@"Content-Type" : @"text/plain"}).suggestedFilename),
            show(response(address, @{@"Content-Type" : @"text/html"}).suggestedFilename),
            show(response(address, @{}).suggestedFilename));

    NSURLResponse *plain = [[NSURLResponse alloc] initWithURL:url(@"http://probe.example/dir/file")
                                                     MIMEType:@"image/png"
                                        expectedContentLength:-7
                                             textEncodingName:nil];
    say("plain-response", @"mime=%@ length=%lld encoding=%@ name=%@", show(plain.MIMEType),
        plain.expectedContentLength, show(plain.textEncodingName), show(plain.suggestedFilename));

    for (NSNumber *status in
         @[ @0, @-1, @99, @100, @200, @299, @304, @404, @599, @600, @1000, @1023, @1024, @1200 ]) {
        attempt("status-code", status.stringValue, ^{
          NSHTTPURLResponse *made =
              [[NSHTTPURLResponse alloc] initWithURL:url(@"http://probe.example/")
                                          statusCode:status.integerValue
                                         HTTPVersion:nil
                                        headerFields:nil];
          return made ? [NSString stringWithFormat:@"%ld headers=%@", (long)made.statusCode,
                                                   show(made.allHeaderFields)]
                      : @"nil";
        });
    }
    NSInteger first = 0;
    NSString *current = [NSHTTPURLResponse localizedStringForStatusCode:0];
    for (NSInteger code = 1; code <= 1001; code++) {
        NSString *text = [NSHTTPURLResponse localizedStringForStatusCode:code];
        if (code <= 1000 && [text isEqualToString:current])
            continue;
        say("status-text", @"codes=%ld-%ld text=%@", (long)first, (long)(code - 1), show(current));
        first = code;
        current = text;
    }
}

static NSString *cookie_text(NSHTTPCookie *cookie)
{
    NSString *expires = @"nil";
    if (cookie.expiresDate != nil) {
        NSTimeInterval const ahead = cookie.expiresDate.timeIntervalSinceNow;
        if (ahead > 0 && ahead < 500 * 86400.0)
            expires = [NSString stringWithFormat:@"now+%.0f", round(ahead / 10) * 10];
        else if (ahead < 0 && ahead > -500 * 86400.0)
            expires = @"past";
        else
            expires = [NSString stringWithFormat:@"%.0f", cookie.expiresDate.timeIntervalSince1970];
    }
    return [NSString
        stringWithFormat:@"{name=%@ value=%@ domain=%@ path=%@ expires=%@ session=%d secure=%d "
                         @"httponly=%d samesite=%@ version=%lu ports=%@}",
                         show(cookie.name), show(cookie.value), show(cookie.domain),
                         show(cookie.path), expires, cookie.sessionOnly, cookie.secure,
                         cookie.HTTPOnly, show(cookie.sameSitePolicy),
                         (unsigned long)cookie.version, show(cookie.portList)];
}

static NSString *cookies_text(NSArray<NSHTTPCookie *> *cookies)
{
    NSMutableArray *parts = [NSMutableArray array];
    for (NSHTTPCookie *cookie in cookies)
        [parts addObject:cookie_text(cookie)];
    return [NSString stringWithFormat:@"count=%lu %@", (unsigned long)cookies.count,
                                      [parts componentsJoinedByString:@" "]];
}

static void parse(NSString *name, NSString *header, NSString *address)
{
    attempt("cookie-parse", name, ^{
      NSArray *cookies = [NSHTTPCookie cookiesWithResponseHeaderFields:@{@"Set-Cookie" : header}
                                                                forURL:url(address)];
      return
          [NSString stringWithFormat:@"header=%@ url=%@ %@",
                                     header.length > 200 ? @"long" : show(header), address,
                                     header.length > 200
                                         ? [NSString stringWithFormat:@"count=%lu",
                                                                      (unsigned long)cookies.count]
                                         : cookies_text(cookies)];
    });
}

static NSString *repeated(NSUInteger count)
{
    return [@"" stringByPaddingToLength:count withString:@"v" startingAtIndex:0];
}

static void cookie_parsing(void)
{
    NSString *const http = @"http://www.probe.example/dir/page";
    NSString *const https = @"https://www.probe.example/dir/page";
    NSArray *cases = @[
        @[ @"simple", @"a=b" ],
        @[ @"spaces", @"  a  =  b  ; path = /x " ],
        @[ @"no-equals", @"abc" ],
        @[ @"empty-name", @"=b" ],
        @[ @"empty-value", @"a=" ],
        @[ @"empty", @"" ],
        @[ @"two-equals", @"a=b=c" ],
        @[ @"quoted", @"a=\"b c\"" ],
        @[ @"quoted-semicolon", @"a=\"b;c\"; path=/" ],
        @[ @"inner-quote", @"a=b\"c" ],
        @[ @"comma-value", @"a=b,c" ],
        @[ @"two-cookies", @"a=b, c=d" ],
        @[ @"two-cookies-attributes", @"a=b; path=/x, c=d; path=/y" ],
        @[ @"comma-expires", @"a=b; expires=Wed, 09 Jun 2038 10:18:14 GMT, c=d" ],
        @[ @"control", @"a=b\tc" ],
        @[ @"latin", @"a=caf\u00e9" ],
        @[ @"unknown-attribute", @"a=b; foo=bar" ],
        @[ @"duplicate-attribute", @"a=b; path=/x; path=/y" ],
        @[ @"duplicate-name", @"a=1, a=2" ],
        @[ @"path", @"a=b; path=/x" ],
        @[ @"path-relative", @"a=b; path=x" ],
        @[ @"path-empty", @"a=b; path=" ],
        @[ @"path-other", @"a=b; path=/elsewhere" ],
        @[ @"domain-dot", @"a=b; domain=.probe.example" ],
        @[ @"domain-no-dot", @"a=b; domain=probe.example" ],
        @[ @"domain-host", @"a=b; domain=www.probe.example" ],
        @[ @"domain-upper", @"a=b; domain=PROBE.EXAMPLE" ],
        @[ @"domain-other", @"a=b; domain=other.example" ],
        @[ @"domain-sub", @"a=b; domain=x.www.probe.example" ],
        @[ @"domain-tld", @"a=b; domain=.example" ],
        @[ @"domain-empty", @"a=b; domain=" ],
        @[ @"domain-partial", @"a=b; domain=robe.example" ],
        @[ @"expires-1123", @"a=b; expires=Wed, 09 Jun 2038 10:18:14 GMT" ],
        @[ @"expires-netscape", @"a=b; expires=Wed, 09-Jun-2038 10:18:14 GMT" ],
        @[ @"expires-netscape-2", @"a=b; expires=Wed, 09-Jun-38 10:18:14 GMT" ],
        @[ @"expires-850", @"a=b; expires=Wednesday, 09-Jun-38 10:18:14 GMT" ],
        @[ @"expires-asctime", @"a=b; expires=Wed Jun  9 10:18:14 2038" ],
        @[ @"expires-iso", @"a=b; expires=2038-06-09T10:18:14Z" ],
        @[ @"expires-number", @"a=b; expires=2159691494" ],
        @[ @"expires-zone", @"a=b; expires=Wed, 09 Jun 2038 10:18:14 +0200" ],
        @[ @"expires-past", @"a=b; expires=Thu, 01 Jan 1970 00:00:00 GMT" ],
        @[ @"expires-quoted", @"a=b; expires=\"Wed, 09 Jun 2038 10:18:14 GMT\"" ],
        @[ @"expires-bad", @"a=b; expires=never" ],
        @[ @"expires-1969", @"a=b; expires=Wed, 09-Jun-69 10:18:14 GMT" ],
        @[ @"expires-1970", @"a=b; expires=Tue, 09-Jun-70 10:18:14 GMT" ],
        @[ @"expires-bad-weekday", @"a=b; expires=Mon, 09 Jun 2038 10:18:14 GMT" ],
        @[ @"max-age", @"a=b; max-age=1000" ],
        @[ @"max-age-zero", @"a=b; max-age=0" ],
        @[ @"max-age-negative", @"a=b; max-age=-5" ],
        @[ @"max-age-bad", @"a=b; max-age=abc" ],
        @[ @"max-age-huge", @"a=b; max-age=99999999999" ],
        @[ @"max-age-wins", @"a=b; expires=Thu, 01 Jan 1970 00:00:00 GMT; max-age=1000" ],
        @[ @"max-age-first", @"a=b; max-age=1000; expires=Wed, 09 Jun 2038 10:18:14 GMT" ],
        @[ @"secure", @"a=b; secure" ],
        @[ @"secure-value", @"a=b; secure=false" ],
        @[ @"httponly", @"a=b; HttpOnly" ],
        @[ @"samesite-lax", @"a=b; SameSite=Lax" ],
        @[ @"samesite-strict", @"a=b; samesite=STRICT" ],
        @[ @"samesite-none", @"a=b; SameSite=None; Secure" ],
        @[ @"samesite-none-insecure", @"a=b; SameSite=None" ],
        @[ @"samesite-bad", @"a=b; SameSite=Maybe" ],
        @[ @"partitioned", @"a=b; Secure; Partitioned" ],
        @[ @"version-1", @"a=b; version=1; port=\"80,8080\"; comment=c" ],
        @[ @"host-prefix", @"__Host-a=b; Secure; Path=/" ],
        @[ @"host-prefix-insecure", @"__Host-a=b; Path=/" ],
        @[ @"host-prefix-domain", @"__Host-a=b; Secure; Path=/; Domain=probe.example" ],
        @[ @"host-prefix-path", @"__Host-a=b; Secure; Path=/dir" ],
        @[ @"secure-prefix-insecure", @"__Secure-a=b" ],
        @[ @"only-attributes", @"path=/x" ],
        @[ @"trailing-semicolons", @"a=b;;;" ],
    ];
    for (NSArray *one in cases)
        parse(one[0], one[1], http);
    parse(@"https-secure", @"a=b; secure", https);
    parse(@"https-host-prefix", @"__Host-a=b; Secure; Path=/", https);
    parse(@"https-host-prefix-domain", @"__Host-a=b; Secure; Path=/; Domain=probe.example", https);
    parse(@"https-secure-prefix", @"__Secure-a=b; Secure", https);
    parse(@"ip-host", @"a=b", @"http://127.0.0.1/x");
    parse(@"ip-domain", @"a=b; domain=127.0.0.1", @"http://127.0.0.1/x");
    parse(@"ip-domain-part", @"a=b; domain=.0.0.1", @"http://127.0.0.1/x");
    parse(@"localhost", @"a=b; domain=localhost", @"http://localhost/x");
    parse(@"public-suffix", @"a=b; domain=.co.uk", @"http://www.probe.co.uk/");
    parse(@"public-suffix-com", @"a=b; domain=.com", @"http://www.probe.com/");
    parse(@"public-suffix-private", @"a=b; domain=.github.io", @"http://probe.github.io/");
    parse(@"public-suffix-self", @"a=b; domain=github.io", @"http://github.io/");
    parse(@"root-path", @"a=b", @"http://probe.example");
    parse(@"directory-path", @"a=b", @"http://probe.example/one/two/");
    parse(@"port", @"a=b", @"http://probe.example:8080/");
    parse(@"file-url", @"a=b", @"file:///tmp/x");
    for (NSNumber *size in @[ @4000, @4093, @4094, @4095, @4096, @4097, @8190, @70000 ])
        parse([NSString stringWithFormat:@"value-%@", size],
              [@"a=" stringByAppendingString:repeated(size.unsignedIntegerValue)], http);
    for (NSNumber *size in @[ @4086, @4087, @4095 ])
        parse([NSString stringWithFormat:@"name-10-value-%@", size],
              [@"abcdefghij=" stringByAppendingString:repeated(size.unsignedIntegerValue)], http);
    parse(@"path-2000", [@"a=b; path=/" stringByAppendingString:repeated(2000)], http);

    NSMutableArray *many = [NSMutableArray array];
    for (int i = 0; i < 300; i++)
        [many addObject:[NSString stringWithFormat:@"n%d=v", i]];
    parse(@"many-300", [many componentsJoinedByString:@", "], http);

    for (NSString *key in @[ @"Set-Cookie", @"set-cookie", @"SET-COOKIE", @"Set-Cookie2" ])
        say("cookie-header-key", @"key=%@ %@", key,
            cookies_text([NSHTTPCookie cookiesWithResponseHeaderFields:@{key : @"a=b"}
                                                                forURL:url(http)]));
}

static NSHTTPCookie *made(NSString *name, NSString *path, NSString *domain, BOOL secure)
{
    NSMutableDictionary *properties = [@{
        NSHTTPCookieName : name,
        NSHTTPCookieValue : @"v",
        NSHTTPCookieDomain : domain,
        NSHTTPCookiePath : path,
    } mutableCopy];
    if (secure)
        properties[NSHTTPCookieSecure] = @"TRUE";
    return [NSHTTPCookie cookieWithProperties:properties];
}

static NSString *cookie_names(NSArray<NSHTTPCookie *> *cookies)
{
    return show([cookies valueForKey:@"name"]);
}

static void cookie_objects(void)
{
    NSDictionary *cases = @{
        @"no-path" :
            @{NSHTTPCookieName : @"a", NSHTTPCookieValue : @"b", NSHTTPCookieDomain : @"d.example"},
        @"origin" : @{
            NSHTTPCookieName : @"a",
            NSHTTPCookieValue : @"b",
            NSHTTPCookiePath : @"/",
            NSHTTPCookieOriginURL : url(@"http://o.example/x/y")
        },
        @"origin-text" : @{
            NSHTTPCookieName : @"a",
            NSHTTPCookieValue : @"b",
            NSHTTPCookiePath : @"/",
            NSHTTPCookieOriginURL : @"http://o.example/x/y"
        },
        @"no-domain" :
            @{NSHTTPCookieName : @"a", NSHTTPCookieValue : @"b", NSHTTPCookiePath : @"/"},
        @"no-name" :
            @{NSHTTPCookieValue : @"b", NSHTTPCookieDomain : @"d.example", NSHTTPCookiePath : @"/"},
        @"no-value" :
            @{NSHTTPCookieName : @"a", NSHTTPCookieDomain : @"d.example", NSHTTPCookiePath : @"/"},
        @"semicolon-value" : @{
            NSHTTPCookieName : @"a",
            NSHTTPCookieValue : @"b;c",
            NSHTTPCookieDomain : @"d.example",
            NSHTTPCookiePath : @"/"
        },
        @"newline-value" : @{
            NSHTTPCookieName : @"a",
            NSHTTPCookieValue : @"b\r\nX: y",
            NSHTTPCookieDomain : @"d.example",
            NSHTTPCookiePath : @"/"
        },
        @"newline-name" : @{
            NSHTTPCookieName : @"a\r\nX: y",
            NSHTTPCookieValue : @"b",
            NSHTTPCookieDomain : @"d.example",
            NSHTTPCookiePath : @"/"
        },
        @"expires-date" : @{
            NSHTTPCookieName : @"a",
            NSHTTPCookieValue : @"b",
            NSHTTPCookieDomain : @"d.example",
            NSHTTPCookiePath : @"/",
            NSHTTPCookieExpires : [NSDate dateWithTimeIntervalSince1970:2159691494]
        },
        @"max-age-version-0" : @{
            NSHTTPCookieName : @"a",
            NSHTTPCookieValue : @"b",
            NSHTTPCookieDomain : @"d.example",
            NSHTTPCookiePath : @"/",
            NSHTTPCookieMaximumAge : @"1000"
        },
        @"max-age-version-1" : @{
            NSHTTPCookieName : @"a",
            NSHTTPCookieValue : @"b",
            NSHTTPCookieDomain : @"d.example",
            NSHTTPCookiePath : @"/",
            NSHTTPCookieMaximumAge : @"1000",
            NSHTTPCookieVersion : @"1"
        },
        @"secure-false" : @{
            NSHTTPCookieName : @"a",
            NSHTTPCookieValue : @"b",
            NSHTTPCookieDomain : @"d.example",
            NSHTTPCookiePath : @"/",
            NSHTTPCookieSecure : @"FALSE"
        },
        @"secure-zero" : @{
            NSHTTPCookieName : @"a",
            NSHTTPCookieValue : @"b",
            NSHTTPCookieDomain : @"d.example",
            NSHTTPCookiePath : @"/",
            NSHTTPCookieSecure : @0
        },
        @"discard" : @{
            NSHTTPCookieName : @"a",
            NSHTTPCookieValue : @"b",
            NSHTTPCookieDomain : @"d.example",
            NSHTTPCookiePath : @"/",
            NSHTTPCookieDiscard : @"TRUE",
            NSHTTPCookieExpires : [NSDate dateWithTimeIntervalSince1970:2159691494]
        },
        @"samesite" : @{
            NSHTTPCookieName : @"a",
            NSHTTPCookieValue : @"b",
            NSHTTPCookieDomain : @"d.example",
            NSHTTPCookiePath : @"/",
            NSHTTPCookieSameSitePolicy : NSHTTPCookieSameSiteStrict
        },
        @"empty" : @{},
    };
    for (NSString *name in [cases.allKeys sortedArrayUsingSelector:@selector(compare:)])
        attempt("cookie-create", name, ^{
          NSHTTPCookie *cookie = [NSHTTPCookie cookieWithProperties:cases[name]];
          return cookie ? cookie_text(cookie) : @"nil";
        });
    NSHTTPCookie *parsed =
        [NSHTTPCookie cookiesWithResponseHeaderFields:@{
            @"Set-Cookie" : @"a=b; path=/; secure; httponly; samesite=lax; "
                            @"expires=Wed, 09 Jun 2038 10:18:14 GMT"
        }
                                               forURL:url(@"https://probe.example/")]
            .firstObject;
    NSMutableDictionary *properties = [parsed.properties mutableCopy];
    [properties removeObjectsForKeys:@[ @"Created", @"Expires" ]];
    say("cookie-properties", @"keys=%@ has-created=%d value=%@",
        show([parsed.properties.allKeys sortedArrayUsingSelector:@selector(compare:)]),
        parsed.properties[@"Created"] != nil, show(properties));

    NSArray *jar = @[
        made(@"root", @"/", @"probe.example", NO), made(@"deep", @"/a/b", @"probe.example", NO),
        made(@"mid", @"/a", @"probe.example", NO), made(@"dot", @"/", @".probe.example", NO),
        made(@"secure", @"/", @"probe.example", YES), made(@"other", @"/", @"other.example", NO)
    ];
    say("cookie-request", @"headers=%@", show([NSHTTPCookie requestHeaderFieldsWithCookies:jar]));
    say("cookie-request", @"case=none headers=%@",
        show([NSHTTPCookie requestHeaderFieldsWithCookies:@[]]));

    NSURLSessionConfiguration *configuration =
        NSURLSessionConfiguration.ephemeralSessionConfiguration;
    NSHTTPCookieStorage *storage = configuration.HTTPCookieStorage;
    say("storage", @"class=%s policy=%lu cookies=%@ same-object-again=%d other-configuration=%d",
        object_getClassName(storage), (unsigned long)storage.cookieAcceptPolicy,
        show(storage.cookies), configuration.HTTPCookieStorage == storage,
        NSURLSessionConfiguration.ephemeralSessionConfiguration.HTTPCookieStorage == storage);
    for (NSHTTPCookie *cookie in jar)
        [storage setCookie:cookie];
    say("storage-all", @"sorted-names=%@",
        show([[storage.cookies valueForKey:@"name"] sortedArrayUsingSelector:@selector(compare:)]));
    for (NSString *address in @[
             @"http://probe.example/", @"http://probe.example/a/b/c", @"http://probe.example/a/bc",
             @"http://probe.example/ab", @"https://probe.example/", @"http://www.probe.example/",
             @"http://notprobe.example/", @"http://PROBE.example/", @"http://probe.example:81/"
         ])
        say("storage-match", @"url=%@ names=%@ header=%@", address,
            cookie_names([storage cookiesForURL:url(address)]),
            show([NSHTTPCookie
                requestHeaderFieldsWithCookies:[storage cookiesForURL:url(address)]]));
    [storage setCookie:[NSHTTPCookie cookieWithProperties:@{
                 NSHTTPCookieName : @"root",
                 NSHTTPCookieValue : @"new",
                 NSHTTPCookieDomain : @"probe.example",
                 NSHTTPCookiePath : @"/",
             }]];
    say("storage-replace", @"count=%lu names=%@", (unsigned long)storage.cookies.count,
        cookie_names([storage cookiesForURL:url(@"http://probe.example/")]));
    [storage setCookie:[NSHTTPCookie cookieWithProperties:@{
                 NSHTTPCookieName : @"root",
                 NSHTTPCookieValue : @"old",
                 NSHTTPCookieDomain : @"probe.example",
                 NSHTTPCookiePath : @"/",
                 NSHTTPCookieExpires : [NSDate dateWithTimeIntervalSince1970:1000]
             }]];
    say("storage-expire", @"count=%lu names=%@", (unsigned long)storage.cookies.count,
        cookie_names([storage cookiesForURL:url(@"http://probe.example/")]));

    NSArray *incoming = @[ made(@"in", @"/", @"probe.example", NO) ];
    for (NSNumber *policy in @[ @0, @1, @2, @3 ]) {
        NSHTTPCookieStorage *fresh =
            NSURLSessionConfiguration.ephemeralSessionConfiguration.HTTPCookieStorage;
        fresh.cookieAcceptPolicy = policy.unsignedIntegerValue;
        [fresh setCookies:incoming
                     forURL:url(@"http://probe.example/")
            mainDocumentURL:url(@"http://probe.example/")];
        NSUInteger const own = fresh.cookies.count;
        [fresh setCookies:@[ made(@"third", @"/", @"probe.example", NO) ]
                     forURL:url(@"http://probe.example/")
            mainDocumentURL:url(@"http://main.example/")];
        NSUInteger const foreign = fresh.cookies.count;
        [fresh setCookies:@[ made(@"none", @"/", @"probe.example", NO) ]
                     forURL:url(@"http://probe.example/")
            mainDocumentURL:nil];
        NSUInteger const without = fresh.cookies.count;
        [fresh setCookies:@[ made(@"wrong", @"/", @"else.example", NO) ]
                     forURL:url(@"http://probe.example/")
            mainDocumentURL:nil];
        say("storage-policy",
            @"policy=%@ kept=%lu first-party=%lu third-party=%lu no-main=%lu wrong-domain=%lu",
            policy, (unsigned long)fresh.cookieAcceptPolicy, (unsigned long)own,
            (unsigned long)(foreign - own), (unsigned long)(without - foreign),
            (unsigned long)(fresh.cookies.count - without));
    }
    [storage deleteCookie:made(@"deep", @"/a/b", @"probe.example", NO)];
    say("storage-delete", @"count=%lu", (unsigned long)storage.cookies.count);
    [storage removeCookiesSinceDate:[NSDate dateWithTimeIntervalSince1970:0]];
    say("storage-remove-since", @"count=%lu", (unsigned long)storage.cookies.count);
}

static NSCachedURLResponse *cached(NSString *address, NSUInteger size,
                                   NSURLCacheStoragePolicy policy)
{
    return [[NSCachedURLResponse alloc]
        initWithResponse:response(address, @{@"Cache-Control" : @"max-age=1000"})
                    data:[NSMutableData dataWithLength:size]
                userInfo:@{@"probe" : @"info"}
           storagePolicy:policy];
}

static void caches(void)
{
    NSURLCache *cache = [[NSURLCache alloc] initWithMemoryCapacity:1000000
                                                      diskCapacity:0
                                                      directoryURL:nil];
    say("cache", @"memory-capacity=%lu disk-capacity=%lu memory-usage=%lu disk-usage=%lu",
        (unsigned long)cache.memoryCapacity, (unsigned long)cache.diskCapacity,
        (unsigned long)cache.currentMemoryUsage, (unsigned long)cache.currentDiskUsage);
    NSString *const address = @"http://probe.example/item";
    NSURLRequest *request = [NSURLRequest requestWithURL:url(address)];
    [cache storeCachedResponse:cached(address, 100, NSURLCacheStorageAllowed) forRequest:request];
    NSCachedURLResponse *back = [cache cachedResponseForRequest:request];
    say("cache-store", @"found=%d bytes=%lu policy=%lu info=%@ usage-nonzero=%d", back != nil,
        (unsigned long)back.data.length, (unsigned long)back.storagePolicy, show(back.userInfo),
        cache.currentMemoryUsage > 0);
    NSMutableURLRequest *variant = [request mutableCopy];
    [variant setValue:@"x" forHTTPHeaderField:@"X-Any"];
    say("cache-match", @"case=header found=%d", [cache cachedResponseForRequest:variant] != nil);
    variant = [request mutableCopy];
    variant.HTTPMethod = @"POST";
    say("cache-match", @"case=post found=%d", [cache cachedResponseForRequest:variant] != nil);
    variant.HTTPMethod = @"HEAD";
    say("cache-match", @"case=head found=%d", [cache cachedResponseForRequest:variant] != nil);
    for (NSString *other in @[
             @"http://probe.example/item#fragment", @"http://probe.example/item?",
             @"http://PROBE.example/item", @"http://probe.example:80/item",
             @"http://probe.example/Item", @"https://probe.example/item"
         ])
        say("cache-match", @"url=%@ found=%d", other,
            [cache cachedResponseForRequest:[NSURLRequest requestWithURL:url(other)]] != nil);
    NSString *const second = @"http://probe.example/not-allowed";
    [cache storeCachedResponse:cached(second, 10, NSURLCacheStorageNotAllowed)
                    forRequest:[NSURLRequest requestWithURL:url(second)]];
    say("cache-policy", @"not-allowed-found=%d",
        [cache cachedResponseForRequest:[NSURLRequest requestWithURL:url(second)]] != nil);
    for (NSNumber *size in @[ @40000, @49000, @51000, @99000, @101000, @500000, @1100000 ]) {
        NSString *const big =
            [@"http://probe.example/big" stringByAppendingString:size.stringValue];
        [cache storeCachedResponse:cached(big, size.unsignedIntegerValue, NSURLCacheStorageAllowed)
                        forRequest:[NSURLRequest requestWithURL:url(big)]];
        say("cache-size", @"bytes=%@ of-capacity=1000000 found=%d", size,
            [cache cachedResponseForRequest:[NSURLRequest requestWithURL:url(big)]] != nil);
    }
    [cache removeCachedResponseForRequest:request];
    say("cache-remove", @"case=one found=%d", [cache cachedResponseForRequest:request] != nil);
    [cache storeCachedResponse:cached(address, 100, NSURLCacheStorageAllowed) forRequest:request];
    [cache removeAllCachedResponses];
    say("cache-remove", @"case=all found=%d", [cache cachedResponseForRequest:request] != nil);
    cache.memoryCapacity = 0;
    [cache storeCachedResponse:cached(address, 100, NSURLCacheStorageAllowed) forRequest:request];
    say("cache-zero", @"found=%d", [cache cachedResponseForRequest:request] != nil);
}

static void configuration(NSString *name, NSURLSessionConfiguration *of, BOOL stores)
{
    // Each of the two is printed as its number where the system has it, as before.
    id classic_mode = @"unavailable";
    id early_data = @"unavailable";
    if (@available(macOS 15.4, *))
        classic_mode = @(of.usesClassicLoadingMode);
    if (@available(macOS 26.0, *))
        early_data = @(of.enablesEarlyData);
    NSDictionary *values = @{
        @"identifier" : show(of.identifier),
        @"requestCachePolicy" : @(of.requestCachePolicy),
        @"timeoutIntervalForRequest" : @(of.timeoutIntervalForRequest),
        @"timeoutIntervalForResource" : @(of.timeoutIntervalForResource),
        @"networkServiceType" : @(of.networkServiceType),
        @"allowsCellularAccess" : @(of.allowsCellularAccess),
        @"allowsExpensiveNetworkAccess" : @(of.allowsExpensiveNetworkAccess),
        @"allowsConstrainedNetworkAccess" : @(of.allowsConstrainedNetworkAccess),
        @"requiresDNSSECValidation" : @(of.requiresDNSSECValidation),
        @"waitsForConnectivity" : @(of.waitsForConnectivity),
        @"discretionary" : @(of.discretionary),
        @"sharedContainerIdentifier" : show(of.sharedContainerIdentifier),
        @"sessionSendsLaunchEvents" : @(of.sessionSendsLaunchEvents),
        @"proxyDictionaryIsNil" : @(of.connectionProxyDictionary == nil),
        @"TLSMinimumSupportedProtocol" : @(of.TLSMinimumSupportedProtocol),
        @"TLSMaximumSupportedProtocol" : @(of.TLSMaximumSupportedProtocol),
        @"TLSMinimumSupportedProtocolVersion" : @(of.TLSMinimumSupportedProtocolVersion),
        @"TLSMaximumSupportedProtocolVersion" : @(of.TLSMaximumSupportedProtocolVersion),
        @"HTTPShouldUsePipelining" : @(of.HTTPShouldUsePipelining),
        @"HTTPShouldSetCookies" : @(of.HTTPShouldSetCookies),
        @"HTTPCookieAcceptPolicy" : @(of.HTTPCookieAcceptPolicy),
        @"HTTPAdditionalHeaders" : show(of.HTTPAdditionalHeaders),
        @"HTTPMaximumConnectionsPerHost" : @(of.HTTPMaximumConnectionsPerHost),
        @"shouldUseExtendedBackgroundIdleMode" : @(of.shouldUseExtendedBackgroundIdleMode),
        @"protocolClasses" : show([of.protocolClasses valueForKey:@"description"]),
        @"usesClassicLoadingMode" : classic_mode,
        @"enablesEarlyData" : early_data,
    };
    for (NSString *key in [values.allKeys sortedArrayUsingSelector:@selector(compare:)])
        say("configuration", @"of=%@ %@=%@", name, key, values[key]);
    if (stores)
        say("configuration-stores",
            @"of=%@ cookies=%s credentials=%s cache=%s cache-memory=%lu cache-disk=%lu", name,
            object_getClassName(of.HTTPCookieStorage), object_getClassName(of.URLCredentialStorage),
            object_getClassName(of.URLCache), (unsigned long)of.URLCache.memoryCapacity,
            (unsigned long)of.URLCache.diskCapacity);
}

static NSString *text_of(CFStringRef text)
{
    return show(CFBridgingRelease(text));
}

static void message_parse(NSString *name, BOOL is_request, NSArray<NSString *> *parts)
{
    CFHTTPMessageRef message = CFHTTPMessageCreateEmpty(NULL, is_request);
    NSMutableArray *steps = [NSMutableArray array];
    for (NSString *part in parts) {
        NSData *data = [part dataUsingEncoding:NSISOLatin1StringEncoding];
        Boolean ok = CFHTTPMessageAppendBytes(message, data.bytes, (CFIndex)data.length);
        [steps addObject:[NSString stringWithFormat:@"%d/%d", ok,
                                                    CFHTTPMessageIsHeaderComplete(message)]];
    }
    say("message-parse", @"case=%@ input=%@ append/complete=%@ is-request=%d", name,
        show([parts componentsJoinedByString:@"|"]), [steps componentsJoinedByString:@","],
        CFHTTPMessageIsRequest(message));
    NSString *start =
        is_request
            ? [NSString
                  stringWithFormat:@"method=%@ url=%@",
                                   text_of(CFHTTPMessageCopyRequestMethod(message)),
                                   show(CFBridgingRelease(CFHTTPMessageCopyRequestURL(message)))]
            : [NSString stringWithFormat:@"status=%ld line=%@",
                                         (long)CFHTTPMessageGetResponseStatusCode(message),
                                         text_of(CFHTTPMessageCopyResponseStatusLine(message))];
    say("message-value", @"case=%@ %@ version=%@ headers=%@ body=%@", name, start,
        text_of(CFHTTPMessageCopyVersion(message)),
        show(CFBridgingRelease(CFHTTPMessageCopyAllHeaderFields(message))),
        show(CFBridgingRelease(CFHTTPMessageCopyBody(message))));
    say("message-serialized", @"case=%@ bytes=%@", name,
        show(CFBridgingRelease(CFHTTPMessageCopySerializedMessage(message))));
    CFRelease(message);
}

static void messages(void)
{
    message_parse(@"response", NO, @[ @"HTTP/1.1 200 OK\r\nA: 1\r\nB: 2\r\n\r\nbody" ]);
    message_parse(@"split", NO,
                  @[ @"HTT", @"P/1.1 2", @"00 OK\r", @"\nA: 1\r\n\r", @"\nbo", @"dy" ]);
    message_parse(@"incomplete", NO, @[ @"HTTP/1.1 200 OK\r\nA: 1\r\n" ]);
    message_parse(@"lf-only", NO, @[ @"HTTP/1.1 200 OK\nA: 1\n\nbody" ]);
    message_parse(@"fold", NO, @[ @"HTTP/1.1 200 OK\r\nA: 1\r\n 2\r\n\t3\r\n\r\n" ]);
    message_parse(@"duplicate", NO, @[ @"HTTP/1.1 200 OK\r\nA: 1\r\na: 2\r\n\r\n" ]);
    message_parse(@"duplicate-cookie", NO,
                  @[ @"HTTP/1.1 200 OK\r\nSet-Cookie: a=1\r\nSet-Cookie: b=2\r\n\r\n" ]);
    message_parse(@"space-colon", NO, @[ @"HTTP/1.1 200 OK\r\nA : 1\r\n\r\n" ]);
    message_parse(@"no-colon", NO, @[ @"HTTP/1.1 200 OK\r\nbroken\r\nA: 1\r\n\r\n" ]);
    message_parse(@"empty-name", NO, @[ @"HTTP/1.1 200 OK\r\n: 1\r\nA: 1\r\n\r\n" ]);
    message_parse(@"empty-value", NO, @[ @"HTTP/1.1 200 OK\r\nA:\r\nB:   \r\n\r\n" ]);
    message_parse(@"no-reason", NO, @[ @"HTTP/1.1 200\r\n\r\n" ]);
    message_parse(@"bad-status", NO, @[ @"HTTP/1.1 abc OK\r\n\r\n" ]);
    message_parse(@"long-status", NO, @[ @"HTTP/1.1 2000 OK\r\n\r\n" ]);
    message_parse(@"bad-version", NO, @[ @"HTTP/9.9 200 OK\r\n\r\n" ]);
    message_parse(@"icy", NO, @[ @"ICY 200 OK\r\n\r\n" ]);
    message_parse(@"garbage", NO, @[ @"garbage\r\n\r\n" ]);
    message_parse(@"empty-line-first", NO, @[ @"\r\nHTTP/1.1 200 OK\r\n\r\n" ]);
    message_parse(@"nul", NO, @[ [NSString stringWithFormat:@"HTTP/1.1 200 OK\r\nA: 1%C2\r\n\r\n",
                                                            (unichar)0] ]);
    message_parse(@"latin", NO, @[ @"HTTP/1.1 200 OK\r\nA: caf\u00e9\r\n\r\n" ]);
    message_parse(
        @"chunked", NO,
        @[ @"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n0\r\n\r\n" ]);
    message_parse(@"length-short", NO, @[ @"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nabcdef" ]);
    message_parse(@"continue", NO, @[ @"HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\n\r\n" ]);
    message_parse(@"request", YES, @[ @"GET /a?b HTTP/1.1\r\nHost: h.example\r\n\r\n" ]);
    message_parse(@"request-no-host", YES, @[ @"GET /a HTTP/1.1\r\n\r\n" ]);
    message_parse(@"request-absolute", YES, @[ @"GET http://h.example/a HTTP/1.1\r\n\r\n" ]);
    message_parse(@"request-star", YES, @[ @"OPTIONS * HTTP/1.1\r\nHost: h.example\r\n\r\n" ]);
    message_parse(@"request-no-version", YES, @[ @"GET /a\r\n\r\n" ]);
    message_parse(@"request-spaces", YES, @[ @"GET  /a b  HTTP/1.1\r\nHost: h.example\r\n\r\n" ]);
    message_parse(@"request-lower", YES, @[ @"get /a HTTP/1.1\r\nHost: h.example\r\n\r\n" ]);
    message_parse(@"response-as-request", YES, @[ @"HTTP/1.1 200 OK\r\n\r\n" ]);

    CFHTTPMessageRef request =
        CFHTTPMessageCreateRequest(NULL, CFSTR("post"),
                                   (__bridge CFURLRef)url(@"http://probe.example:81/a b?c#d")
                                       ?: (__bridge CFURLRef)url(@"http://probe.example:81/a?c#d"),
                                   kCFHTTPVersion1_1);
    CFHTTPMessageSetHeaderFieldValue(request, CFSTR("x-lower"), CFSTR("1"));
    CFHTTPMessageSetHeaderFieldValue(request, CFSTR("X-LOWER"), CFSTR("2"));
    CFHTTPMessageSetHeaderFieldValue(request, CFSTR("content-type"), CFSTR("text/plain"));
    CFHTTPMessageSetBody(request, (__bridge CFDataRef)[NSData dataWithBytes:"body" length:4]);
    say("message-build", @"case=request bytes=%@ lookup=%@",
        show(CFBridgingRelease(CFHTTPMessageCopySerializedMessage(request))),
        text_of(CFHTTPMessageCopyHeaderFieldValue(request, CFSTR("X-Lower"))));
    CFHTTPMessageSetHeaderFieldValue(request, CFSTR("x-Lower"), NULL);
    CFHTTPMessageSetHeaderFieldValue(request, CFSTR("X-Break"), CFSTR("a\r\nX-In: b"));
    say("message-build", @"case=request-changed bytes=%@",
        show(CFBridgingRelease(CFHTTPMessageCopySerializedMessage(request))));
    CFRelease(request);
    for (NSNumber *status in @[ @200, @404, @418, @999 ]) {
        CFHTTPMessageRef response =
            CFHTTPMessageCreateResponse(NULL, status.integerValue, NULL, kCFHTTPVersion1_1);
        say("message-build", @"case=response-%@ bytes=%@", status,
            show(CFBridgingRelease(CFHTTPMessageCopySerializedMessage(response))));
        CFRelease(response);
    }
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    @autoreleasepool {
        requests();
        responses();
        cookie_parsing();
        cookie_objects();
        caches();
        configuration(@"ephemeral", NSURLSessionConfiguration.ephemeralSessionConfiguration, YES);
        configuration(@"default", NSURLSessionConfiguration.defaultSessionConfiguration, NO);
        messages();
    }
    return 0;
}
