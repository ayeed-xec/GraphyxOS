/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the files of the foundation program share. Each file checks one part of Foundation and
 * gives its count back; foundation.m adds them up.
 *
 * Where an expected value comes from is written beside it:
 *   measured    a line of Tests/probes/results: macOS 26.3, build 25D125, arm64
 *   documented  Apple's public documentation, or the published CoreFoundation source
 *   assumed     neither; Tests/probes/foundation/f1a asks a Mac for it
 * A check without such a word is of something documented, or of a rule of this project, such as
 * the class and the ownership of an object.
 */

#ifndef FOUNDATION_TEST_H
#define FOUNDATION_TEST_H

#include <CoreFoundation/CoreFoundation.h>
#include <Foundation/Foundation.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "check.h"

struct tally {
    int checks;
    int failures;
};

/* The case that runs now, for the line a crash prints; NULL between cases. */
extern const char *foundation_case;

struct tally string_checks(void);
struct tally string_bridge_checks(void);
struct tally number_checks(void);
struct tally value_checks(void);
struct tally error_checks(void);
struct tally uuid_checks(void);
struct tally decimal_checks(void);
struct tally transform_checks(void);
struct tally f1d_checks(void);
struct tally invocation_checks(void);
struct tally signature_checks(void);
struct tally undo_checks(void);
struct tally notification_checks(void);
struct tally kvc_checks(void);
struct tally kvc_arc_checks(void);
void hot_path_times(void);

/* A string class of a program's own, with the two methods that NSString asks for. */
@interface ProbeString : NSString {
    unichar *_characters;
    NSUInteger _length;
}
- (instancetype)initWithCharacters:(const unichar *)characters length:(NSUInteger)length;
@end

/* The same for NSMutableString, which asks for one more. */
@interface ProbeText : NSMutableString {
    unichar *_characters;
    NSUInteger _length;
}
- (instancetype)initWithText:(NSString *)text;
@end

enum { CHILD_DONE = 40, CHILD_RAISED, CHILD_RAISED_OTHER };

/* What becomes of a child process that runs the block: an exit code of the enum, or 128 and the
   signal that ended it. A crash and an exception both stay in the child. */
static inline int child(NSString *name, void (^body)(void))
{
    int status = 0;
    pid_t process;

    fflush(stdout);
    process = fork();
    if (process == 0) {
        int code = CHILD_DONE;

        @try {
            body();
        }
        @catch (NSException *exception) {
            code = [[exception name] isEqualToString:name] ? CHILD_RAISED : CHILD_RAISED_OTHER;
            if (code == CHILD_RAISED_OTHER)
                printf("raised %s: %s\n", [[exception name] UTF8String],
                       [[exception reason] UTF8String]);
        }
        fflush(stdout);
        _exit(code);
    }
    if (process < 0 || waitpid(process, &status, 0) != process)
        return -1;
    return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
}

static inline BOOL raises(NSString *name, void (^body)(void))
{
    int const end = child(name, body);

    if (end != CHILD_RAISED)
        printf("the child ended with %d\n", end);
    return end == CHILD_RAISED;
}

static inline BOOL survives(void (^body)(void))
{
    return child(@"", body) == CHILD_DONE;
}

#endif
