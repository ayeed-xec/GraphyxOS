// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// R249: what NSInvocation does when the type string puts a structure where the receiver or
// the selector is, how a struct written without its name is passed when it has floating
// members, and whether key-value coding still answers for a class that was disposed of.

#import <Foundation/Foundation.h>
#import <objc/runtime.h>

#include "../../probe.h"

typedef struct {
    double a, b;
} Reals;

typedef struct {
    int i;
    float f;
} IntFloat;

@interface Target : NSObject
- (void)reals:(Reals)reals next:(long)next;
- (void)mixed:(IntFloat)value next:(long)next;
@end

@implementation Target
- (void)reals:(Reals)reals next:(long)next
{
    probe_note("nameless-float", "step=received a=%g b=%g next=%ld", reals.a, reals.b, next);
}
- (void)mixed:(IntFloat)value next:(long)next
{
    probe_note("nameless-float", "step=received i=%d f=%g next=%ld", value.i, (double)value.f,
               next);
}
@end

static const char *text_of(NSString *string)
{
    const char *const text = string != nil ? [string UTF8String] : NULL;

    return text != NULL ? text : "(null)";
}

// Each case runs in its own process: a crash or a hang in Foundation is a result and
// the others still print.
static void child(const char *check, const char *name, void (^body)(void))
{
    int status = 0;

    fflush(stdout);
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
            probe_note(check, "case=%s raised=%s reason=<%s>", name, text_of([exception name]),
                       text_of([exception reason]));
        }
        fflush(stdout);
        _exit(0);
    }
    must(waitpid(process, &status, 0) == process, "waitpid");
    if (WIFSIGNALED(status))
        probe_note(check, "case=%s signal=%d", name, WTERMSIG(status));
}

static id first_thing(id self, SEL _cmd)
{
    (void)self;
    (void)_cmd;
    return @"first";
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    // A structure of 32 bytes as argument 0, and as argument 1.
    static const char *const odd[] = {"v{S=qqqq}", "v@{S=qqqq}", "v{S=qq}:", "vd:", "v@d"};
    for (size_t i = 0; i < sizeof(odd) / sizeof(odd[0]); i++) {
        const char *const types = odd[i];

        child("word-slots", types, ^{
          NSInvocation *const invocation = [NSInvocation
              invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:types]];
          long guard_before[4] = {1, 2, 3, 4};
          __unsafe_unretained id target = nil;
          long guard_after[4] = {5, 6, 7, 8};
          SEL selector = NULL;

          probe_note("word-slots", "case=%s step=made", types);
          target = [invocation target];
          probe_note("word-slots", "case=%s step=target nil=%d guards=%d", types, target == nil,
                     guard_before[3] == 4 && guard_after[0] == 5);
          selector = [invocation selector];
          probe_note("word-slots", "case=%s step=selector null=%d", types, selector == NULL);
          [invocation setTarget:[NSObject class]];
          probe_note("word-slots", "case=%s step=setTarget", types);
          [invocation setSelector:@selector(self)];
          probe_note("word-slots", "case=%s step=setSelector", types);
          [invocation invoke];
          probe_note("word-slots", "case=%s step=invoked", types);
        });
    }

    // A struct without its name, with floating members: which registers it is passed in.
    child("nameless-float", "reals", ^{
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"v@:{dd}q"]];
      Target *const target = [[Target alloc] init];
      Reals reals = {1.5, 2.5};
      long next = 77;

      probe_note("nameless-float", "case=reals description=<%s>",
                 text_of([[invocation methodSignature] debugDescription]));
      [invocation setSelector:@selector(reals:next:)];
      [invocation setArgument:&reals atIndex:2];
      [invocation setArgument:&next atIndex:3];
      [invocation invokeWithTarget:target];
    });
    child("nameless-float", "mixed", ^{
      NSInvocation *const invocation = [NSInvocation
          invocationWithMethodSignature:[NSMethodSignature signatureWithObjCTypes:"v@:{if}q"]];
      Target *const target = [[Target alloc] init];
      IntFloat value = {3, 4.5f};
      long next = 78;

      [invocation setSelector:@selector(mixed:next:)];
      [invocation setArgument:&value atIndex:2];
      [invocation setArgument:&next atIndex:3];
      [invocation invokeWithTarget:target];
    });

    // A class is disposed of and another made; when the allocator gives the same address,
    // does key-value coding answer with what it found for the first?
    child("class-disposed", "reuse", ^{
      uintptr_t first = 0;
      int reused = 0, wrong = 0;

      for (int round = 0; round < 64; round++) {
          Class const made = objc_allocateClassPair([NSObject class], "ProbeDisposable", 0);
          const BOOL method = round % 2 == 0;
          id object;

          if (method)
              class_addMethod(made, sel_registerName("thing"), (IMP)first_thing, "@@:");
          else {
              class_addIvar(made, "padding", 8 * (size_t)(1 + round % 5), 3, "[8c]");
              class_addIvar(made, "thing", sizeof(id), 3, "@");
          }
          objc_registerClassPair(made);
          if (round == 0)
              first = (uintptr_t)made;
          else
              reused += (uintptr_t)made == first;
          object = [[made alloc] init];
          if (method)
              wrong += ![[object valueForKey:@"thing"] isEqual:@"first"];
          else {
              NSString *const value = [NSString stringWithFormat:@"round %d", round];

              [object setValue:value forKey:@"thing"];
              wrong += object_getIvar(object, class_getInstanceVariable(made, "thing")) != value;
              [object setValue:nil forKey:@"thing"];
          }
          object = nil;
          objc_disposeClassPair(made);
      }
      probe_note("class-disposed", "case=reuse address-reused=%d wrong=%d", reused, wrong);
    });
    return 0;
}
