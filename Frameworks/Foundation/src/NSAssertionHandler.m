/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"
#include <pthread.h>
#include <stdarg.h>

static pthread_key_t handlerKey;
static pthread_once_t handlerOnce = PTHREAD_ONCE_INIT;

static void ReleaseHandler(void *handler)
{
    [(NSAssertionHandler *)handler release];
}

static void MakeHandlerKey(void)
{
    pthread_key_create(&handlerKey, ReleaseHandler);
}

@implementation NSAssertionHandler

+ (NSAssertionHandler *)currentHandler
{
    pthread_once(&handlerOnce, MakeHandlerKey);
    NSAssertionHandler *handler = (NSAssertionHandler *)pthread_getspecific(handlerKey);
    if (handler == nil) {
        handler = [[self alloc] init];
        pthread_setspecific(handlerKey, handler);
    }
    return handler;
}

- (void)handleFailureInMethod:(SEL)selector
                       object:(id)object
                         file:(NSString *)fileName
                   lineNumber:(NSInteger)line
                  description:(NSString *)format, ...
{
    va_list arguments;
    va_start(arguments, format);
    NSString *description = [[NSString alloc] initWithFormat:format arguments:arguments];
    va_end(arguments);
    [NSException raise:NSInternalInconsistencyException
                format:@"*** -[%s %s]: %s:%ld: %@", object_getClassName(object),
                       sel_getName(selector), [fileName UTF8String], (long)line, description];
    [description release];
}

- (void)handleFailureInFunction:(NSString *)functionName
                           file:(NSString *)fileName
                     lineNumber:(NSInteger)line
                    description:(NSString *)format, ...
{
    va_list arguments;
    va_start(arguments, format);
    NSString *description = [[NSString alloc] initWithFormat:format arguments:arguments];
    va_end(arguments);
    [NSException raise:NSInternalInconsistencyException
                format:@"*** %s: %s:%ld: %@", [functionName UTF8String], [fileName UTF8String],
                       (long)line, description];
    [description release];
}

@end
