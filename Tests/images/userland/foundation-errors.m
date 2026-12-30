/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* NSError, NSLog and NSAssertionHandler. */

#include "foundation.h"

#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>

@interface ProbeError : NSError
@end
@implementation ProbeError
- (NSString *)domain
{
    return @"probe";
}
- (NSInteger)code
{
    return 3;
}
@end

static NSDictionary *info(NSString *key, id value)
{
    const void *keys[] = {key}, *values[] = {value};

    return (NSDictionary *)CFAutorelease(CFDictionaryCreate(
        NULL, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
}

static void errors(void)
{
    NSError *const error = [NSError errorWithDomain:NSCocoaErrorDomain code:4 userInfo:nil];
    NSError *const same = [NSError errorWithDomain:NSCocoaErrorDomain code:4 userInfo:nil];
    NSError *const described = [NSError errorWithDomain:NSCocoaErrorDomain
                                                   code:4
                                               userInfo:info(NSLocalizedDescriptionKey, @"told")];
    NSError *const outer = [NSError errorWithDomain:@"outer"
                                               code:-1
                                           userInfo:info(NSUnderlyingErrorKey, described)];
    CFDictionaryRef empty = (CFDictionaryRef)[error userInfo];

    /* Documented: never nil. */
    CHECK(empty != NULL && CFGetTypeID(empty) == CFDictionaryGetTypeID());
    CHECK(empty != NULL && CFDictionaryGetCount(empty) == 0);
    CHECK([(ProbeError *)[[[ProbeError alloc] init] autorelease] userInfo] != nil);
    empty = CFErrorCopyUserInfo((CFErrorRef)error);
    CHECK(empty != NULL && CFDictionaryGetCount(empty) == 0);
    CFRelease(empty);

    CHECK([error isEqual:same] && [error hash] == [same hash] && ![error isEqual:described]);
    CHECK(![error isEqual:nil] && ![error isEqual:@"x"]);
    CHECK([error copy] == error);
    [error release];
    CHECK([[described localizedDescription] isEqualToString:@"told"]);
    CHECK([error localizedFailureReason] == nil && [error localizedRecoverySuggestion] == nil);
    CHECK([error localizedRecoveryOptions] == nil && [error recoveryAttempter] == nil);
    CHECK([error helpAnchor] == nil);
    CHECK([[error localizedDescription]
        isEqualToString:
            @"The operation couldn\u2019t be completed. (NSCocoaErrorDomain error 4.)"]);
    CHECK([[[[[ProbeError alloc] init] autorelease] localizedDescription]
        isEqualToString:@"The operation couldn\u2019t be completed. (probe error 3.)"]);

    /* Measured, but for the address. */
    CHECK(
        [[described description] isEqualToString:@"Error Domain=NSCocoaErrorDomain Code=4 \"told\" "
                                                 @"UserInfo={NSLocalizedDescription=told}"]);
    CHECK([[[NSError errorWithDomain:NSPOSIXErrorDomain code:2 userInfo:nil] description]
        isEqualToString:@"Error Domain=NSPOSIXErrorDomain Code=2 \"No such file or directory\""]);
    CHECK([[outer description] hasPrefix:@"Error Domain=outer Code=-1 \"(null)\" "
                                         @"UserInfo={NSUnderlyingError=0x"]);
    CHECK([[outer description] hasSuffix:@" {Error Domain=NSCocoaErrorDomain Code=4 \"told\" "
                                         @"UserInfo={NSLocalizedDescription=told}}}"]);
    /* A key of a program's own is not left out. */
    CHECK([[[NSError errorWithDomain:@"d" code:1 userInfo:info(@"own", @7)] description]
        isEqualToString:@"Error Domain=d Code=1 \"(null)\" UserInfo={own=7}"]);

    /* The two that Apple's NSError does not have. */
    CHECK(![error respondsToSelector:sel_registerName("errorByAddingUserInfo:")]);
    CHECK(![error respondsToSelector:sel_registerName("errorWithUserInfo:")]);
    CHECK(raises(NSInvalidArgumentException, ^{
      (void)[NSError errorWithDomain:(NSString *_Nonnull)nil code:1 userInfo:nil];
    }));

    /* What the caller does to the dictionary afterwards does not matter. */
    CFMutableDictionaryRef const mutable = CFDictionaryCreateMutable(
        NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(mutable, CFSTR("a"), CFSTR("b"));
    NSError *const kept = [NSError errorWithDomain:@"d" code:1 userInfo:(NSDictionary *)mutable];
    CFDictionaryRemoveAllValues(mutable);
    CHECK(CFDictionaryGetCount((CFDictionaryRef)[kept userInfo]) == 1);
    CFRelease(mutable);
}

/* What a block writes to the standard error, up to the size of the pipe. */
static size_t written(char *text, size_t size, void (^body)(void))
{
    int ends[2], saved;
    ssize_t count;
    size_t used = 0;

    fflush(stderr);
    if (pipe(ends) != 0)
        return 0;
    saved = dup(STDERR_FILENO);
    dup2(ends[1], STDERR_FILENO);
    close(ends[1]);
    body();
    fflush(stderr);
    dup2(saved, STDERR_FILENO);
    close(saved);
    while (used < size - 1 && (count = read(ends[0], text + used, size - 1 - used)) > 0)
        used += (size_t)count;
    close(ends[0]);
    text[used] = '\0';
    return used;
}

static void logging(void)
{
    static char text[20000];
    char expected[64];
    uint64_t thread = 0;
    NSMutableString *const large = [NSMutableString string];
    unichar const lone = 0xD800;
    const char *at;

    pthread_threadid_np(NULL, &thread);
    snprintf(expected, sizeof(expected), "[%d:%llu] a 1 b \xe4\xb8\xad 5\n", (int)getpid(),
             (unsigned long long)thread);
    written(text, sizeof(text), ^{
      NSLog(@"a %d %@ %@", 1, @"b \u4e2d", @5);
    });
    at = strchr(text, '[');
    CHECK(at != NULL && strcmp(at, expected) == 0);
    if (at == NULL || strcmp(at, expected) != 0)
        printf("log: %s", text);

    /* Longer than the buffer, with characters of three bytes over its end. */
    for (int i = 0; i < 4000; i++)
        [large appendString:@"\u4e2d"];
    written(text, sizeof(text), ^{
      NSLog(@"%@", large);
    });
    at = strstr(text, "] ");
    CHECK(at != NULL && strlen(at + 2) == 12001 && text[strlen(text) - 1] == '\n');
    for (int i = 0; at != NULL && i < 4000; i++) {
        if (memcmp(at + 2 + 3 * i, "\xe4\xb8\xad", 3) != 0) {
            CHECK(!"the text of a long line is whole");
            break;
        }
    }
    written(text, sizeof(text), ^{
      NSLog(@"<%@>", [NSString stringWithCharacters:&lone length:1]);
    });
    CHECK(strstr(text, "] <?>\n") != NULL);
}

static int released;

@interface ProbeHandler : NSAssertionHandler
@end
@implementation ProbeHandler
- (void)dealloc
{
    released++;
    [super dealloc];
}
@end

static void *use_handler(void *unused)
{
    NSAssertionHandler *const handler = [ProbeHandler currentHandler];

    (void)unused;
    CHECK(object_getClass(handler) == [ProbeHandler class]);
    CHECK([NSAssertionHandler currentHandler] == handler);
    return NULL;
}

/* Assumed: the texts, and that the place is in the log and not in the reason. */
static void failed_assertion(const char *place, void (^fail)(NSAssertionHandler *handler))
{
    static char text[1000];
    NSString *__block name = nil, *__block reason = nil;

    written(text, sizeof(text), ^{
      @try {
          fail([NSAssertionHandler currentHandler]);
      }
      @catch (NSException *exception) {
          name = [exception name];
          reason = [exception reason];
      }
    });
    CHECK([name isEqualToString:NSInternalInconsistencyException]);
    CHECK([reason isEqualToString:@"5 is wrong"]);
    CHECK(strstr(text, place) != NULL);
    if (strstr(text, place) == NULL)
        printf("assertion: %s", text);
}

static void assertions(void)
{
    pthread_t thread;

    CHECK([NSAssertionHandler currentHandler] == [NSAssertionHandler currentHandler]);
    CHECK(pthread_create(&thread, NULL, use_handler, NULL) == 0);
    pthread_join(thread, NULL);
    CHECK(released == 1);
    failed_assertion("] *** Assertion failure in f, file.m:12\n", ^(NSAssertionHandler *handler) {
      [handler handleFailureInFunction:@"f"
                                  file:@"file.m"
                            lineNumber:12
                           description:@"%d is wrong", 5];
    });
    failed_assertion("] *** Assertion failure in -[ProbeHandler dealloc], file.m:12\n",
                     ^(NSAssertionHandler *handler) {
                       [handler handleFailureInMethod:@selector(dealloc)
                                               object:[[[ProbeHandler alloc] init] autorelease]
                                                 file:@"file.m"
                                           lineNumber:12
                                          description:@"%d is wrong", 5];
                     });
    failed_assertion("] *** Assertion failure in +[ProbeHandler alloc], file.m:12\n",
                     ^(NSAssertionHandler *handler) {
                       [handler handleFailureInMethod:@selector(alloc)
                                               object:[ProbeHandler class]
                                                 file:@"file.m"
                                           lineNumber:12
                                          description:@"%d is wrong", 5];
                     });
}

struct tally error_checks(void)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    errors();
    logging();
    assertions();
    [pool drain];
    return (struct tally){checks, failures};
}
