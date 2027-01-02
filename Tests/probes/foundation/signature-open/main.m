// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R246: what NSMethodSignature does with type strings at the edge: deep nesting, sizes
// that do not fit, a member name at the end, many qualifiers, bytes that are not UTF-8,
// a bit-field struct before another argument, and the length of a long description.

#import <Foundation/Foundation.h>

#include "../../probe.h"

typedef struct {
    unsigned a : 3;
    unsigned b : 5;
} Bits;

@interface Target : NSObject
- (void)bits:(Bits)bits next:(long)next;
@end

@implementation Target
- (void)bits:(Bits)bits next:(long)next
{
    probe_note("bitfield-invoke", "step=received next=%ld a=%u b=%u", next, (unsigned)bits.a,
               (unsigned)bits.b);
}
@end

static const char *text_of(NSString *string)
{
    const char *const text = string != nil ? [string UTF8String] : NULL;

    return text != NULL ? text : "(null)";
}

static char *repeated(const char *head, const char *piece, size_t count, const char *tail)
{
    size_t const head_length = strlen(head);
    size_t const piece_length = strlen(piece);
    char *const text = malloc(head_length + piece_length * count + strlen(tail) + 1);

    must(text != NULL, "malloc");
    memcpy(text, head, head_length);
    for (size_t i = 0; i < count; i++)
        memcpy(text + head_length + i * piece_length, piece, piece_length);
    strcpy(text + head_length + piece_length * count, tail);
    return text;
}

// Each case runs in its own process: a crash or a hang in Foundation is a result and
// the others still print.
static void child(const char *check, const char *name, void (^body)(void))
{
    int status = 0;

    fflush(stdout);
    alarm(30);
    pid_t const process = fork();
    must(process >= 0, "fork");
    if (process == 0) {
        quiet_signals();
        alarm(10);
        @try {
            @autoreleasepool {
                body();
            }
        }
        @catch (NSException *exception) {
            NSString *reason = [exception reason];
            if ([reason length] > 300)
                reason = [[reason substringToIndex:300] stringByAppendingString:@"..."];
            probe_note(check, "case=%s raised=%s reason=<%s>", name, text_of([exception name]),
                       text_of(reason));
        }
        fflush(stdout);
        _exit(0);
    }
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (signal_of(status) != 0)
        probe_note(check, "case=%s signal=%d", name, signal_of(status));
}

static void show(const char *check, const char *name, const char *types)
{
    child(check, name, ^{
      NSMethodSignature *const signature = [NSMethodSignature signatureWithObjCTypes:types];
      if (signature == nil) {
          probe_note(check, "case=%s nil", name);
          return;
      }
      NSMutableString *const arguments = [NSMutableString string];
      for (NSUInteger i = 2; i < [signature numberOfArguments] && i < 6; i++)
          [arguments appendFormat:@" arg%lu=[%.60s]", (unsigned long)i,
                                  [signature getArgumentTypeAtIndex:i]];
      probe_note(check, "case=%s count=%lu ret=[%.60s] retlen=%lu oneway=%d frame=%lu%s", name,
                 (unsigned long)[signature numberOfArguments], [signature methodReturnType],
                 (unsigned long)[signature methodReturnLength], (int)[signature isOneway],
                 (unsigned long)[signature frameLength], text_of(arguments));
    });
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    static const size_t depths[] = {255, 256, 257, 1000, 100000};
    static const char *const pieces[] = {"^", "{a=", "[2"};
    static const char *const closers[] = {"", "}", "]"};
    static const char *const piece_names[] = {"pointer", "struct", "array"};
    for (size_t p = 0; p < 3; p++) {
        for (size_t d = 0; d < 5; d++) {
            char name[64];

            snprintf(name, sizeof name, "%s-%zu", piece_names[p], depths[d]);
            char *const tail = repeated("i", closers[p], depths[d], "");
            char *const types = repeated("v@:", pieces[p], depths[d], tail);
            show("depth", name, types);
            free(types);
            free(tail);
        }
    }

    show("struct-size", "sum-wraps", "v@:{a=[9223372036854775807c][9223372036854775807c][2c]}");
    show("struct-size", "sum-wraps-as-result",
         "{a=[9223372036854775807c][9223372036854775807c][2c]}@:");
    show("struct-size", "too-large", "v@:{a=[9223372036854775807c]q}");

    show("array-size", "product-overflows", "v@:^[9223372036854775807q]");
    child("array-size", "description", ^{
      NSMethodSignature *const signature =
          [NSMethodSignature signatureWithObjCTypes:"v@:^[9223372036854775807q]"];
      probe_note("array-size", "case=description text=<%s>", text_of([signature debugDescription]));
    });

    show("name-at-end", "name-only", "v@:{a=\"x\"");
    show("name-at-end", "after-a-member", "v@:{a=i\"x\"");

    show("qualifiers", "nine-oneway", "rrrrrrrrVv@:");
    show("qualifiers", "nine-struct", "rrrrrrrrr{P=ii}@:");
    child("qualifiers", "nine-equal", ^{
      probe_note(
          "qualifiers", "case=nine-equal equal=%d",
          (int)[[NSMethodSignature signatureWithObjCTypes:"rrrrrrrrr@@:"]
              isEqual:[NSMethodSignature signatureWithObjCTypes:"rrrrrrrrr@\"NSString\"@:"]]);
    });

    child("not-utf8", "same-object", ^{
      probe_note("not-utf8", "case=same-object same=%d",
                 (int)([NSMethodSignature signatureWithObjCTypes:"v@:{\xff\xfe=i}"] ==
                       [NSMethodSignature signatureWithObjCTypes:"v@:{\xff\xfe=i}"]));
    });

    child("bitfield-invoke", "invoke", ^{
      Target *const target = [Target new];
      NSMethodSignature *const signature = [target methodSignatureForSelector:@selector(bits:
                                                                                        next:)];
      long next = 0x1122334455667788;
      probe_note("bitfield-invoke", "step=signature count=%lu arg2=[%s] sent-next=%ld",
                 (unsigned long)[signature numberOfArguments], [signature getArgumentTypeAtIndex:2],
                 next);
      NSInvocation *const invocation = [NSInvocation invocationWithMethodSignature:signature];
      [invocation setTarget:target];
      [invocation setSelector:@selector(bits:next:)];
      [invocation setArgument:&next atIndex:3];
      [invocation invoke];
      probe_note("bitfield-invoke", "step=returned");
    });

    child("description-size", "pointer-to-300x300", ^{
      NSString *const text =
          [[NSMethodSignature signatureWithObjCTypes:"v@:^[300[300c]]"] debugDescription];
      NSUInteger const lines = [[text componentsSeparatedByString:@"\n"] count];
      probe_note("description-size", "case=pointer-to-300x300 length=%lu lines=%lu",
                 (unsigned long)[text length], (unsigned long)lines);
    });
    return 0;
}
