/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#import <Foundation/Foundation.h>

#include <pthread.h>
#include <stdio.h>

enum { THREADS = 8, STEPS = 3000 };

static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
static NSUUID *sharedUUID;
static NSDecimalNumber *sharedNumber;
static NSAffineTransform *sharedTransform;

static NSDecimalNumberHandler *handler(short scale)
{
    return [NSDecimalNumberHandler decimalNumberHandlerWithRoundingMode:NSRoundDown
                                                                  scale:scale
                                                       raiseOnExactness:NO
                                                        raiseOnOverflow:NO
                                                       raiseOnUnderflow:NO
                                                    raiseOnDivideByZero:NO];
}

static void *work(void *argument)
{
    long const which = (long)argument;
    long right = 0;

    pthread_mutex_lock(&gate);
    pthread_mutex_unlock(&gate);
    for (int i = 0; i < STEPS; i++) {
        NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
        NSDecimalNumber *const third =
            [[NSDecimalNumber one] decimalNumberByDividingBy:sharedNumber];
        NSUUID *const uuid = [NSUUID UUID];
        NSAffineTransform *const transform =
            [[[NSAffineTransform alloc] initWithTransform:sharedTransform] autorelease];

        [transform invert];
        [NSDecimalNumber setDefaultBehavior:handler((short)which)];
        right += [[third description] length] == (i == 0       ? 40
                                                  : which == 0 ? 1
                                                               : (NSUInteger)which + 2);
        right += [[[[NSUUID alloc] initWithUUIDString:[uuid UUIDString]] autorelease] isEqual:uuid];
        right += [[sharedUUID UUIDString] length] == 36 && [sharedUUID hash] != 0;
        right += [transform transformPoint:NSMakePoint(2, 0)].x == 1;
        right +=
            [[NSDecimalNumber decimalNumberWithString:@"x"] isEqual:[NSDecimalNumber notANumber]];
        right += [[[sharedNumber copy] autorelease] isEqual:@3];
        [pool drain];
    }
    return (void *)right;
}

int main(void)
{
    NSAutoreleasePool *const pool = [[NSAutoreleasePool alloc] init];
    pthread_t threads[THREADS];

    pthread_mutex_lock(&gate);
    for (long i = 0; i < THREADS; i++)
        pthread_create(&threads[i], NULL, work, (void *)i);
    sharedUUID = [[NSUUID alloc] init];
    sharedNumber = [[NSDecimalNumber alloc] initWithInt:3];
    sharedTransform = [[NSAffineTransform alloc] init];
    [sharedTransform scaleBy:2];
    pthread_mutex_unlock(&gate);
    for (long i = 0; i < THREADS; i++) {
        void *right = NULL;

        pthread_join(threads[i], &right);
        printf("thread %ld right %ld\n", i, (long)right);
    }
    [pool drain];
    return 0;
}
