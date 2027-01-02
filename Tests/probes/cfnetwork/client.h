// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef CFNETWORK_PROBE_CLIENT_H
#define CFNETWORK_PROBE_CLIENT_H

#include <limits.h>
#include <spawn.h>
#include <sys/wait.h>

#include "server.h"

extern char **environ;
static char *program;
static NSString *only_case;
static NSString *shut_port;

static Server *here;
static Server *there;
static BOOL classic;

static inline NSString *mode(void)
{
    return classic ? @"classic" : @"modern";
}

static NSMutableSet<NSString *> *classic_lines;
static unsigned same_lines;

static inline void tell(const char *check, NSString *format, ...) NS_FORMAT_FUNCTION(2, 3);
static inline void tell(const char *check, NSString *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    NSString *text = [[NSString alloc] initWithFormat:format arguments:arguments];
    va_end(arguments);
    NSString *line = [NSString stringWithFormat:@"%s %@", check, text];
    if (classic) {
        [classic_lines addObject:line];
    }
    else if ([classic_lines containsObject:line]) {
        same_lines++;
        return;
    }
    say(check, @"mode=%@ %@", mode(), text);
}

static inline NSString *clean(NSString *text)
{
    text = [text stringByReplacingOccurrencesOfString:[NSString stringWithFormat:@"%d", here.port]
                                           withString:@"PORT"];
    text = [text stringByReplacingOccurrencesOfString:[NSString stringWithFormat:@"%d", there.port]
                                           withString:@"OTHER"];
    if (shut_port != nil)
        text = [text stringByReplacingOccurrencesOfString:shut_port withString:@"SHUT"];
    text = [text stringByReplacingOccurrencesOfString:NSProcessInfo.processInfo.processName
                                           withString:@"PROCESS"];
    text = replaced(text, @"CFNetwork/[0-9.]+", @"CFNetwork/N");
    text = replaced(text, @"Darwin/[0-9.]+", @"Darwin/N");
    text = replaced(text, @"Accept-Language: (?!xx)[^\r\n]*", @"Accept-Language: LANGUAGES");
    text =
        replaced(text, @"\"Accept-Language\": \"(?!xx)[^\"]*\"", @"\"Accept-Language\": LANGUAGES");
    text = replaced(text, @"\"Date\": \"[0-9]+ [^\"]*\"", @"\"Date\": NOW");
    text = replaced(text, @"cfnetwork-[a-z]* Network/[0-9.]+ macOS/[0-9.]+",
                    @"PROCESS15 Network/N macOS/N");
    text = replaced(text, @"Sec-WebSocket-Key: [A-Za-z0-9+/=]*", @"Sec-WebSocket-Key: KEY");
    text = replaced(text, @"cnonce=\"[^\"]*\"", @"cnonce=\"RANDOM\"");
    if ([text containsString:@"cnonce"])
        text = replaced(text, @"response=\"[^\"]*\"", @"response=\"RANDOM\"");
    text =
        replaced(text, @"[A-Z][a-z]{2}, [0-9]{2} [A-Z][a-z]{2} 20[23][0-9] [0-9:]{8} GMT", @"DATE");
    text = replaced(text, @"CFNetworkDownload_[A-Za-z0-9]+", @"CFNetworkDownload_X");
    text = replaced(text, @"URLSessionDownload_[A-Za-z0-9]+", @"URLSessionDownload_X");
    return scrubbed(text);
}

static inline NSURL *address(NSString *host, Server *server, NSString *path)
{
    return [NSURL
        URLWithString:[NSString stringWithFormat:@"http://%@:%d%@", host, server.port, path]];
}

static inline NSURL *at(NSString *path)
{
    return address(@"127.0.0.1", here, path);
}

static inline NSMutableURLRequest *get(NSString *path)
{
    NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:at(path)];
    request.timeoutInterval = 6;
    return request;
}

static inline NSMutableURLRequest *method(NSString *name, NSString *path)
{
    NSMutableURLRequest *request = get(path);
    request.HTTPMethod = name;
    return request;
}

static inline NSMutableURLRequest *post(NSString *path, NSString *body)
{
    NSMutableURLRequest *request = method(@"POST", path);
    request.HTTPBody = bytes_of(body);
    return request;
}

static inline NSString *today(void)
{
    char text[64];
    time_t now = time(NULL);
    struct tm parts;
    gmtime_r(&now, &parts);
    strftime(text, sizeof(text), "%a, %d %b %Y %H:%M:%S GMT", &parts);
    return @(text);
}

static inline NSString *reply(NSString *status, NSString *headers, NSString *body)
{
    return [NSString stringWithFormat:@"HTTP/1.1 %@\r\nContent-Length: %lu\r\n%@\r\n%@", status,
                                      (unsigned long)body.length, headers, body];
}

static inline NSString *ok(NSString *body)
{
    return reply(@"200 OK", @"Content-Type: text/plain\r\n", body);
}

static inline NSString *error_text(NSError *error)
{
    if (error == nil)
        return @"nil";
    NSMutableArray *keys = [NSMutableArray array];
    for (NSString *key in [error.userInfo.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        id value = error.userInfo[key];
        if ([key isEqualToString:@"_NSURLErrorNWPathKey"])
            continue;
        if ([key hasSuffix:@"HandshakeFailureReasonKey"])
            value = @([value intValue]);
        if ([value isKindOfClass:[NSError class]])
            [keys addObject:[NSString stringWithFormat:@"%@=%@", key, error_text(value)]];
        else if ([value isKindOfClass:[NSString class]] || [value isKindOfClass:[NSNumber class]] ||
                 [value isKindOfClass:[NSURL class]])
            [keys addObject:[NSString stringWithFormat:@"%@=%@", key, clean(show(value))]];
        else
            [keys addObject:[NSString stringWithFormat:@"%@=<%@>", key,
                                                       [value isKindOfClass:[NSArray class]]
                                                           ? @"array"
                                                           : @"other"]];
    }
    return [NSString stringWithFormat:@"(%@ %ld %@)", error.domain, (long)error.code,
                                      [keys componentsJoinedByString:@" "]];
}

static inline NSString *response_text(NSURLResponse *response)
{
    if (response == nil)
        return @"nil";
    if (![response isKindOfClass:[NSHTTPURLResponse class]])
        return
            [NSString stringWithFormat:@"%s mime=%@ length=%lld url=%@",
                                       object_getClassName(response), show(response.MIMEType),
                                       response.expectedContentLength, clean(show(response.URL))];
    NSHTTPURLResponse *http = (NSHTTPURLResponse *)response;
    NSString *headers = show(http.allHeaderFields);
    return [NSString stringWithFormat:@"%ld url=%@ expected=%lld headers=%@", (long)http.statusCode,
                                      clean(show(http.URL)), http.expectedContentLength,
                                      headers.length > 600 ? @"long" : clean(headers)];
}

@interface Recorder : NSObject <NSURLSessionDataDelegate, NSURLSessionDownloadDelegate,
                                NSURLSessionWebSocketDelegate>
@property NSMutableArray<NSString *> *events;
@property NSMutableData *data;
@property NSURLResponse *response;
@property NSError *error;
@property dispatch_semaphore_t done;
@property dispatch_semaphore_t invalid;
@property(copy) NSURLRequest * (^redirect)(NSHTTPURLResponse *, NSURLRequest *);
@property(copy) NSURLCredential * (^credential)(NSURLAuthenticationChallenge *);
@property NSURLSessionAuthChallengeDisposition disposition;
@property NSURLSessionResponseDisposition onResponse;
@property(copy) NSInputStream * (^stream)(void);
@property BOOL refusesCaching;
@end

@implementation Recorder

- (instancetype)init
{
    self = [super init];
    _invalid = dispatch_semaphore_create(0);
    _onResponse = NSURLSessionResponseAllow;
    [self reset];
    return self;
}

- (void)reset
{
    _events = [NSMutableArray array];
    _data = [NSMutableData data];
    _response = nil;
    _error = nil;
    _done = dispatch_semaphore_create(0);
}

- (void)add:(NSString *)event
{
    @synchronized(self) {
        NSString *name = [event componentsSeparatedByString:@"("].firstObject;
        if (([name isEqualToString:@"data"] || [name isEqualToString:@"sent"] ||
             [name isEqualToString:@"wrote"]) &&
            [self.events.lastObject hasPrefix:[name stringByAppendingString:@"("]])
            [self.events removeLastObject];
        [self.events addObject:event];
    }
}

- (NSString *)text
{
    @synchronized(self) {
        return clean([self.events componentsJoinedByString:@" "]);
    }
}

- (void)URLSession:(NSURLSession *)session didCreateTask:(NSURLSessionTask *)task
{
    (void)session;
    (void)task;
    [self add:@"created"];
}

- (void)URLSession:(NSURLSession *)session
                          task:(NSURLSessionTask *)task
    willPerformHTTPRedirection:(NSHTTPURLResponse *)response
                    newRequest:(NSURLRequest *)request
             completionHandler:(void (^)(NSURLRequest *))handler
{
    (void)session;
    (void)task;
    NSUInteger redirects = 0;
    for (NSString *event in self.events)
        redirects += [event hasPrefix:@"redirect("];
    if (redirects < 2)
        [self
            add:[NSString stringWithFormat:@"redirect(%ld %@ %@ fields=%@ body=%d stream=%d)",
                                           (long)response.statusCode, request.HTTPMethod,
                                           request.URL.absoluteString,
                                           show(request.allHTTPHeaderFields),
                                           request.HTTPBody != nil, request.HTTPBodyStream != nil]];
    handler(self.redirect ? self.redirect(response, request) : request);
}

- (void)challenge:(NSURLAuthenticationChallenge *)challenge
            level:(NSString *)level
          handler:(void (^)(NSURLSessionAuthChallengeDisposition, NSURLCredential *))handler
{
    NSURLProtectionSpace *space = challenge.protectionSpace;
    [self
        add:[NSString
                stringWithFormat:@"challenge(%@ method=%@ realm=%@ host=%@ port=%ld protocol=%@ "
                                 @"proxy=%d secure=%d failures=%ld proposed=%@ response=%ld "
                                 @"error=%d)",
                                 level, space.authenticationMethod, show(space.realm), space.host,
                                 (long)space.port, space.protocol, space.isProxy,
                                 space.receivesCredentialSecurely,
                                 (long)challenge.previousFailureCount,
                                 challenge.proposedCredential.user,
                                 (long)((NSHTTPURLResponse *)challenge.failureResponse).statusCode,
                                 challenge.error != nil]];
    NSURLCredential *credential = self.credential ? self.credential(challenge) : nil;
    handler(credential ? NSURLSessionAuthChallengeUseCredential : self.disposition, credential);
}

- (void)URLSession:(NSURLSession *)session
                   task:(NSURLSessionTask *)task
    didReceiveChallenge:(NSURLAuthenticationChallenge *)challenge
      completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition, NSURLCredential *))handler
{
    (void)session;
    (void)task;
    [self challenge:challenge level:@"task" handler:handler];
}

- (void)URLSession:(NSURLSession *)session
    didReceiveChallenge:(NSURLAuthenticationChallenge *)challenge
      completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition, NSURLCredential *))handler
{
    (void)session;
    [self challenge:challenge level:@"session" handler:handler];
}

- (void)URLSession:(NSURLSession *)session
                 task:(NSURLSessionTask *)task
    needNewBodyStream:(void (^)(NSInputStream *))handler
{
    (void)session;
    (void)task;
    [self add:@"need-stream"];
    handler(self.stream ? self.stream() : nil);
}

- (void)URLSession:(NSURLSession *)session
                        task:(NSURLSessionTask *)task
             didSendBodyData:(int64_t)bytes
              totalBytesSent:(int64_t)total
    totalBytesExpectedToSend:(int64_t)expected
{
    (void)session;
    (void)task;
    (void)bytes;
    [self add:[NSString stringWithFormat:@"sent(%lld/%lld)", total, expected]];
}

- (void)URLSession:(NSURLSession *)session
                               task:(NSURLSessionTask *)task
    didReceiveInformationalResponse:(NSHTTPURLResponse *)response
{
    (void)session;
    (void)task;
    [self add:[NSString stringWithFormat:@"informational(%ld)", (long)response.statusCode]];
}

- (void)URLSession:(NSURLSession *)session
                          task:(NSURLSessionTask *)task
    didFinishCollectingMetrics:(NSURLSessionTaskMetrics *)metrics
{
    (void)session;
    (void)task;
    NSMutableArray *parts = [NSMutableArray array];
    NSUInteger const count = MIN(metrics.transactionMetrics.count, 4u);
    for (NSURLSessionTaskTransactionMetrics *one in
         [metrics.transactionMetrics subarrayWithRange:NSMakeRange(0, count)])
        [parts
            addObject:[NSString stringWithFormat:@"%@:%@%@",
                                                 @[ @"unknown", @"network", @"push",
                                                    @"cache" ][(NSUInteger)one.resourceFetchType],
                                                 one.networkProtocolName ?: @"-",
                                                 one.reusedConnection ? @":reused" : @""]];
    [self add:[NSString stringWithFormat:@"metrics(redirects=%lu %lu: %@)",
                                         (unsigned long)metrics.redirectCount,
                                         (unsigned long)metrics.transactionMetrics.count,
                                         [parts componentsJoinedByString:@","]]];
}

- (void)URLSession:(NSURLSession *)session
                    task:(NSURLSessionTask *)task
    didCompleteWithError:(NSError *)error
{
    (void)session;
    [self add:@"complete"];
    self.error = error;
    if (self.response == nil)
        self.response = task.response;
    dispatch_semaphore_signal(self.done);
}

- (void)URLSession:(NSURLSession *)session didBecomeInvalidWithError:(NSError *)error
{
    (void)session;
    [self add:[NSString stringWithFormat:@"invalid(error=%d)", error != nil]];
    dispatch_semaphore_signal(self.invalid);
}

- (void)URLSession:(NSURLSession *)session
              dataTask:(NSURLSessionDataTask *)task
    didReceiveResponse:(NSURLResponse *)response
     completionHandler:(void (^)(NSURLSessionResponseDisposition))handler
{
    (void)session;
    (void)task;
    NSInteger status = [response isKindOfClass:[NSHTTPURLResponse class]]
                           ? ((NSHTTPURLResponse *)response).statusCode
                           : -1;
    [self add:[NSString stringWithFormat:@"response(%ld)", (long)status]];
    self.response = response;
    handler(self.onResponse);
}

- (void)URLSession:(NSURLSession *)session
                 dataTask:(NSURLSessionDataTask *)task
    didBecomeDownloadTask:(NSURLSessionDownloadTask *)download
{
    (void)session;
    (void)task;
    (void)download;
    [self add:@"became-download"];
}

- (void)URLSession:(NSURLSession *)session
               dataTask:(NSURLSessionDataTask *)task
    didBecomeStreamTask:(NSURLSessionStreamTask *)stream
{
    (void)session;
    (void)task;
    (void)stream;
    [self add:@"became-stream"];
}

- (void)URLSession:(NSURLSession *)session
          dataTask:(NSURLSessionDataTask *)task
    didReceiveData:(NSData *)data
{
    (void)session;
    (void)task;
    [self.data appendData:data];
    [self add:[NSString stringWithFormat:@"data(%lu)", (unsigned long)self.data.length]];
}

- (void)URLSession:(NSURLSession *)session
             dataTask:(NSURLSessionDataTask *)task
    willCacheResponse:(NSCachedURLResponse *)response
    completionHandler:(void (^)(NSCachedURLResponse *))handler
{
    (void)session;
    (void)task;
    [self add:[NSString stringWithFormat:@"will-cache(policy=%lu bytes=%lu)",
                                         (unsigned long)response.storagePolicy,
                                         (unsigned long)response.data.length]];
    handler(self.refusesCaching ? nil : response);
}

- (void)URLSession:(NSURLSession *)session
                 downloadTask:(NSURLSessionDownloadTask *)task
    didFinishDownloadingToURL:(NSURL *)location
{
    (void)session;
    self.data = [NSMutableData dataWithContentsOfURL:location];
    must([NSFileManager.defaultManager removeItemAtURL:location error:NULL], "remove download");
    self.response = task.response;
    [self
        add:[NSString stringWithFormat:@"downloaded(%lu name=%@)", (unsigned long)self.data.length,
                                       location.lastPathComponent]];
}

- (void)URLSession:(NSURLSession *)session
                 downloadTask:(NSURLSessionDownloadTask *)task
                 didWriteData:(int64_t)bytes
            totalBytesWritten:(int64_t)total
    totalBytesExpectedToWrite:(int64_t)expected
{
    (void)session;
    (void)task;
    (void)bytes;
    [self add:[NSString stringWithFormat:@"wrote(%lld/%lld)", total, expected]];
}

- (void)URLSession:(NSURLSession *)session
          downloadTask:(NSURLSessionDownloadTask *)task
     didResumeAtOffset:(int64_t)offset
    expectedTotalBytes:(int64_t)expected
{
    (void)session;
    (void)task;
    [self add:[NSString stringWithFormat:@"resumed(%lld/%lld)", offset, expected]];
}

- (void)URLSession:(NSURLSession *)session
          webSocketTask:(NSURLSessionWebSocketTask *)task
    didOpenWithProtocol:(NSString *)protocol
{
    (void)session;
    (void)task;
    [self add:[NSString stringWithFormat:@"open(%@)", show(protocol)]];
}

- (void)URLSession:(NSURLSession *)session
       webSocketTask:(NSURLSessionWebSocketTask *)task
    didCloseWithCode:(NSURLSessionWebSocketCloseCode)code
              reason:(NSData *)reason
{
    (void)session;
    (void)task;
    [self add:[NSString stringWithFormat:@"closed(%ld %@)", (long)code, show(reason)]];
}

@end

static inline NSURLSessionConfiguration *settings(void)
{
    NSURLSessionConfiguration *result = NSURLSessionConfiguration.ephemeralSessionConfiguration;
    result.connectionProxyDictionary = @{};
    // The setting is of macOS 15.4; before it there is only the one loader.
    if (@available(macOS 15.4, *))
        result.usesClassicLoadingMode = classic;
    return result;
}

static inline long until(double seconds, dispatch_semaphore_t semaphore)
{
    return dispatch_semaphore_wait(semaphore,
                                   dispatch_time(DISPATCH_TIME_NOW, (int64_t)(seconds * 1e9)));
}

static inline NSString *unusual(NSString *head)
{
    NSArray *const usual = @[
        [NSString stringWithFormat:@"Host: 127.0.0.1:%d\r\n", here.port], @"Accept: */*\r\n",
        @"Accept-Language: LANGUAGES\r\n", @"Accept-Encoding: gzip, deflate\r\n",
        @"Connection: keep-alive\r\n",
        @"User-Agent: PROCESS (unknown version) CFNetwork/N Darwin/N\r\n",
        @"User-Agent: PROCESS15 Network/N macOS/N\r\n", @"Priority: u=3, i\r\n"
    ];
    head = [head stringByReplacingOccurrencesOfString:usual[0] withString:@""];
    head = clean(head);
    for (NSString *line in usual)
        head = [head stringByReplacingOccurrencesOfString:line withString:@""];
    return head;
}

static inline BOOL reuse_races(const char *check)
{
    return strcmp(check, "redirect") == 0 || strcmp(check, "cookie") == 0 ||
           strcmp(check, "cache") == 0;
}

static inline void print_exchanges(const char *check, NSString *name, Server *server,
                                   NSString *label)
{
    BOOL const whole = strcmp(check, "head") == 0;
    NSUInteger number = 0;
    for (Exchange *one in server.exchanges) {
        if (++number > 6)
            break;
        NSString *head = !one.head ? @"tls-client-hello"
                         : whole   ? show(clean(one.head))
                                   : show(unusual(one.head));
        tell(check, @"case=%@ server=%@ request=%lu%@ %@=%@%@", name, label, (unsigned long)number,
             reuse_races(check) ? @""
                                : [NSString stringWithFormat:@" connection=%d", one.connection],
             whole ? @"head" : @"unusual", head,
             one.head && one.body.length ? [@" body=" stringByAppendingString:show(one.body)]
                                         : @"");
    }
    if (server == here || server.exchanges.count > 0)
        tell(check, @"case=%@ server=%@ requests=%lu%@", name, label,
             (unsigned long)server.exchanges.count,
             reuse_races(check)
                 ? @""
                 : [NSString stringWithFormat:@" connections=%d", server.connections]);
}

static inline void finish(const char *check, NSString *name, NSUInteger number, Recorder *recorder,
                          long late)
{
    NSString *body =
        recorder.data.length > 200
            ? [NSString stringWithFormat:@"%lu-bytes", (unsigned long)recorder.data.length]
            : show(recorder.data);
    tell(check, @"case=%@ result=%lu%@ response=%@ body=%@ error=%@", name, (unsigned long)number,
         late ? @" hung=1" : @"", response_text(recorder.response), body,
         error_text(recorder.error));
    NSString *events = [recorder text];
    if (reuse_races(check))
        events = [events stringByReplacingOccurrencesOfString:@":reused" withString:@""];
    if ([name isEqualToString:@"upload-file"])
        events = [events stringByReplacingOccurrencesOfString:@"sent(9/9) " withString:@""];
    tell(check, @"case=%@ events=%lu %@", name, (unsigned long)number, events);
}

typedef void (^Tune)(NSURLSessionConfiguration *configuration, Recorder *recorder);
typedef NSURLSessionTask * (^Maker)(NSURLSession *session, NSUInteger index);

static inline BOOL dangerous(NSString *name)
{
    return [name hasPrefix:@"field-"] || [name hasPrefix:@"method-"] ||
           [name hasPrefix:@"address-"] ||
           [@[ @"get-with-body", @"head-with-body" ] containsObject:name];
}

static inline void in_child(const char *check, NSString *name)
{
    char folder[PATH_MAX];
    must(getcwd(folder, sizeof(folder)) != NULL, "getcwd");
    char *arguments[] = {program,
                         folder,
                         classic ? "classic" : "modern",
                         (char *)(uintptr_t)check,
                         (char *)(uintptr_t)name.UTF8String,
                         NULL};
    posix_spawn_file_actions_t actions;
    pid_t child;
    int status = 0, ends[2];
    fflush(stdout);
    must(pipe(ends) == 0, "pipe");
    must(posix_spawn_file_actions_init(&actions) == 0, "file actions");
    must(posix_spawn_file_actions_adddup2(&actions, ends[1], STDERR_FILENO) == 0, "dup2");
    must(posix_spawn_file_actions_addclose(&actions, ends[0]) == 0, "close");
    must(posix_spawn_file_actions_addclose(&actions, ends[1]) == 0, "close");
    must(posix_spawn(&child, program, &actions, NULL, arguments, environ) == 0, "posix_spawn");
    posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    NSFileHandle *reader = [[NSFileHandle alloc] initWithFileDescriptor:ends[0] closeOnDealloc:YES];
    NSData *logged = [reader readDataToEndOfFile];
    must(waitpid(child, &status, 0) == child, "waitpid");
    if (logged.length > 0)
        say(check, @"mode=%@ case=%@ logged=%@", mode(), name, show(logged));
    say(check, @"mode=%@ case=%@ child-signal=%d", mode(), name, signal_of(status));
}

static inline void play_tasks(const char *check, NSString *name, NSUInteger count, Tune tune,
                              Script script, Maker maker)
{
    if (only_case != nil && ![name isEqualToString:only_case])
        return;
    if (only_case == nil && dangerous(name)) {
        in_child(check, name);
        return;
    }
    @autoreleasepool {
        [here begin:script];
        [there begin:script];
        NSURLSessionConfiguration *configuration = settings();
        Recorder *recorder = [Recorder new];
        recorder.disposition = NSURLSessionAuthChallengePerformDefaultHandling;
        if (tune)
            tune(configuration, recorder);
        NSURLSession *session = [NSURLSession sessionWithConfiguration:configuration
                                                              delegate:recorder
                                                         delegateQueue:nil];
        for (NSUInteger i = 0; i < count; i++) {
            @try {
                if (i > 0)
                    usleep(100000);
                [recorder reset];
                NSURLSessionTask *task = maker(session, i);
                [task resume];
                long late = until(8, recorder.done);
                finish(check, name, i + 1, recorder, late);
                if (late)
                    [task cancel];
            }
            @catch (NSException *exception) {
                tell(check, @"case=%@ raised=%@ reason=%@", name, exception.name,
                     clean(show(exception.reason)));
            }
        }
        [session invalidateAndCancel];
        print_exchanges(check, name, here, @"here");
        print_exchanges(check, name, there, @"there");
    }
}

static inline void play(const char *check, NSString *name, NSArray<NSURLRequest *> *requests,
                        Tune tune, Script script)
{
    play_tasks(check, name, requests.count, tune, script,
               ^(NSURLSession *session, NSUInteger index) {
                 return (NSURLSessionTask *)[session dataTaskWithRequest:requests[index]];
               });
}

static inline Script always(NSString *text)
{
    return ^(Exchange *exchange, NSUInteger index) {
      (void)exchange;
      (void)index;
      return @[ text ];
    };
}

static inline Script then_close(NSArray *steps)
{
    return ^(Exchange *exchange, NSUInteger index) {
      (void)exchange;
      (void)index;
      return [steps arrayByAddingObject:[NSNull null]];
    };
}

static inline Script in_turn(NSArray<NSArray *> *turns)
{
    return ^(Exchange *exchange, NSUInteger index) {
      (void)exchange;
      return turns[MIN(index, turns.count - 1)];
    };
}

#endif
