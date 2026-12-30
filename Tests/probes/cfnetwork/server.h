// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef CFNETWORK_PROBE_SERVER_H
#define CFNETWORK_PROBE_SERVER_H

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>

#include "cfnetwork.h"

@interface Exchange : NSObject
@property int connection;
@property NSString *head;
@property NSMutableData *body;
@property int socket;
@property BOOL bodyBeforeContinue;
@end

@implementation Exchange
@end

typedef NSArray * (^Script)(Exchange *exchange, NSUInteger index);

@interface Server : NSObject
@property(readonly) int port;
@property(copy) Script script;
@property BOOL sendsContinue;
@property(readonly) NSArray<Exchange *> *exchanges;
@property(readonly) int connections;
@property(readonly) int mostOpen;
- (void)begin:(Script)script;
@end

static inline NSData *bytes_of(NSString *text)
{
    return [text dataUsingEncoding:NSISOLatin1StringEncoding];
}

static inline BOOL read_more(int socket, NSMutableData *buffer)
{
    char chunk[65536];
    ssize_t got = read(socket, chunk, sizeof(chunk));
    if (got <= 0)
        return NO;
    [buffer appendBytes:chunk length:(NSUInteger)got];
    return YES;
}

static inline BOOL write_all(int socket, NSData *data)
{
    const char *at = data.bytes;
    size_t left = data.length;
    while (left > 0) {
        ssize_t put = write(socket, at, left);
        if (put <= 0)
            return NO;
        at += put;
        left -= (size_t)put;
    }
    return YES;
}

static inline NSString *field_of(NSString *head, NSString *name)
{
    for (NSString *line in [head componentsSeparatedByString:@"\r\n"]) {
        NSRange colon = [line rangeOfString:@":"];
        if (colon.length != 0 &&
            [[line substringToIndex:colon.location] caseInsensitiveCompare:name] == NSOrderedSame)
            return [[line substringFromIndex:colon.location + 1]
                stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
    }
    return nil;
}

@implementation Server {
    int _listener;
    int _generation;
    int _open;
    NSMutableArray<Exchange *> *_exchanges;
}

- (instancetype)init
{
    self = [super init];
    struct sockaddr_in address = {0};
    socklen_t length = sizeof(address);
    address.sin_len = sizeof(address);
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    _listener = socket(AF_INET, SOCK_STREAM, 0);
    must(_listener >= 0, "socket");
    must(bind(_listener, (struct sockaddr *)&address, sizeof(address)) == 0, "bind");
    must(listen(_listener, 64) == 0, "listen");
    must(getsockname(_listener, (struct sockaddr *)&address, &length) == 0, "getsockname");
    _port = ntohs(address.sin_port);
    _exchanges = [NSMutableArray array];
    [NSThread detachNewThreadWithBlock:^{
      for (;;) {
          int client = accept(self->_listener, NULL, NULL);
          if (client < 0)
              continue;
          int on = 1;
          setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
          int generation;
          int number;
          @synchronized(self) {
              generation = self->_generation;
              number = ++self->_connections;
              self->_mostOpen = MAX(self->_mostOpen, ++self->_open);
          }
          [NSThread detachNewThreadWithBlock:^{
            [self serve:client number:number generation:generation];
            @synchronized(self) {
                if (generation == self->_generation)
                    self->_open--;
            }
          }];
      }
    }];
    return self;
}

- (void)begin:(Script)script
{
    @synchronized(self) {
        _generation++;
        _connections = 0;
        _open = 0;
        _mostOpen = 0;
        _exchanges = [NSMutableArray array];
        _sendsContinue = NO;
        self.script = script;
    }
}

- (NSArray<Exchange *> *)exchanges
{
    @synchronized(self) {
        return [_exchanges copy];
    }
}

- (void)serve:(int)client number:(int)number generation:(int)generation
{
    NSMutableData *buffer = [NSMutableData data];
    BOOL open = YES;
    while (open) {
        @autoreleasepool {
            Exchange *exchange = [Exchange new];
            exchange.connection = number;
            exchange.socket = client;
            exchange.body = [NSMutableData data];
            NSRange end;
            BOOL tls = NO;
            for (;;) {
                const unsigned char *raw = buffer.bytes;
                tls = buffer.length > 5 && raw[0] == 0x16;
                if (tls && buffer.length >= 5u + ((unsigned)raw[3] << 8 | raw[4]))
                    break;
                end = [buffer rangeOfData:bytes_of(@"\r\n\r\n")
                                  options:0
                                    range:NSMakeRange(0, buffer.length)];
                if (!tls && end.length != 0)
                    break;
                if (!read_more(client, buffer)) {
                    close(client);
                    return;
                }
            }
            if (tls) {
                exchange.body = [buffer mutableCopy];
                [buffer setLength:0];
            }
            else {
                exchange.head = [[NSString alloc]
                    initWithData:[buffer subdataWithRange:NSMakeRange(0, NSMaxRange(end))]
                        encoding:NSISOLatin1StringEncoding];
            }
            Script script;
            NSUInteger index;
            @synchronized(self) {
                if (generation != _generation) {
                    close(client);
                    return;
                }
                index = _exchanges.count;
                [_exchanges addObject:exchange];
                script = self.script;
            }
            if (!tls) {
                [buffer replaceBytesInRange:NSMakeRange(0, NSMaxRange(end))
                                  withBytes:NULL
                                     length:0];
                if (field_of(exchange.head, @"Expect") != nil && self.sendsContinue) {
                    struct pollfd wait = {client, POLLIN, 0};
                    exchange.bodyBeforeContinue = buffer.length > 0 || poll(&wait, 1, 300) > 0;
                    write_all(client, bytes_of(@"HTTP/1.1 100 Continue\r\n\r\n"));
                }
                NSString *length = field_of(exchange.head, @"Content-Length");
                NSString *coding = field_of(exchange.head, @"Transfer-Encoding");
                if ([coding isEqualToString:@"chunked"]) {
                    NSData *last = bytes_of(@"0\r\n\r\n");
                    NSRange stop;
                    while ((stop = [buffer rangeOfData:last
                                               options:0
                                                 range:NSMakeRange(0, buffer.length)])
                                   .length == 0 &&
                           read_more(client, buffer))
                        continue;
                    if (stop.length != 0) {
                        [exchange.body
                            appendData:[buffer subdataWithRange:NSMakeRange(0, NSMaxRange(stop))]];
                        [buffer replaceBytesInRange:NSMakeRange(0, NSMaxRange(stop))
                                          withBytes:NULL
                                             length:0];
                    }
                }
                else if (length.integerValue > 0) {
                    NSUInteger const want = (NSUInteger)length.integerValue;
                    while (buffer.length < want && read_more(client, buffer))
                        continue;
                    NSRange const taken = NSMakeRange(0, MIN(want, buffer.length));
                    [exchange.body appendData:[buffer subdataWithRange:taken]];
                    [buffer replaceBytesInRange:taken withBytes:NULL length:0];
                }
            }
            for (id step in script(exchange, index)) {
                if ([step isKindOfClass:[NSString class]]) {
                    open = open && write_all(client, bytes_of(step));
                }
                else if ([step isKindOfClass:[NSData class]]) {
                    open = open && write_all(client, step);
                }
                else if ([step isKindOfClass:[NSNumber class]]) {
                    if ([step doubleValue] < 0) {
                        struct linger now = {1, 0};
                        setsockopt(client, SOL_SOCKET, SO_LINGER, &now, sizeof(now));
                        open = NO;
                    }
                    else {
                        usleep((useconds_t)([step doubleValue] * 1000000));
                    }
                }
                else {
                    open = NO;
                }
                if (!open)
                    break;
            }
        }
    }
    close(client);
}

@end

#endif
