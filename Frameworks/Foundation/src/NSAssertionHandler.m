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

/* The place goes to the log, and what the program says of it is the reason. */
- (void)handleFailureInMethod:(SEL)selector
                       object:(id)object
                         file:(NSString *)fileName
                   lineNumber:(NSInteger)line
                  description:(NSString *)format, ...
{
    va_list arguments;

    NSLog(@"*** Assertion failure in %c[%s %s], %@:%ld", object_isClass(object) ? '+' : '-',
          object_getClassName(object), sel_getName(selector), fileName, (long)line);
    va_start(arguments, format);
    [NSException raise:NSInternalInconsistencyException format:format arguments:arguments];
    va_end(arguments);
}

- (void)handleFailureInFunction:(NSString *)functionName
                           file:(NSString *)fileName
                     lineNumber:(NSInteger)line
                    description:(NSString *)format, ...
{
    va_list arguments;

    NSLog(@"*** Assertion failure in %@, %@:%ld", functionName, fileName, (long)line);
    va_start(arguments, format);
    [NSException raise:NSInternalInconsistencyException format:format arguments:arguments];
    va_end(arguments);
}

@end
